#!/usr/bin/env python3
import argparse
import csv
import glob
import math
from pathlib import Path
from statistics import median


def parse_args():
    p = argparse.ArgumentParser(description="Analyze ABR target and AV1 encoder follow behavior.")
    p.add_argument("--log-dir", required=True)
    p.add_argument("--fps", type=float, required=True)
    p.add_argument("--window-s", type=float, default=1.0)
    p.add_argument("--csv-out", default="")
    return p.parse_args()


def newest(pattern):
    matches = sorted(glob.glob(pattern), key=lambda p: Path(p).stat().st_mtime)
    return matches[-1] if matches else None


def read_rows(path):
    if not path:
        return []
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def as_float(row, key, default=0.0):
    try:
        return float(row.get(key, default) or default)
    except ValueError:
        return default


def window_index(frame_id, fps, window_s):
    return int(math.floor(frame_id / max(1e-9, fps * window_s)))


def summarize_send(rows, fps, window_s):
    windows = {}
    for r in rows:
        fid = as_float(r, "frame_id")
        idx = window_index(fid, fps, window_s)
        w = windows.setdefault(idx, {
            "target": [],
            "applied": [],
            "encoded_bytes": 0.0,
            "sent_packets": 0.0,
            "frames": 0,
        })
        w["target"].append(as_float(r, "target_bitrate_bps"))
        w["applied"].append(as_float(r, "encoder_target_bps_applied", as_float(r, "target_bitrate_bps")))
        w["encoded_bytes"] += as_float(r, "encoded_frame_bytes")
        w["sent_packets"] += as_float(r, "sent_frame_packets")
        w["frames"] += 1
    return windows


def summarize_decode(rows, fps, window_s):
    windows = {}
    decoded_ok = 0
    decoded_total = 0
    for r in rows:
        fid = as_float(r, "frame_id")
        idx = window_index(fid, fps, window_s)
        w = windows.setdefault(idx, {"rx_frame_bytes": 0.0, "decoded_ok": 0, "decoded_total": 0})
        w["rx_frame_bytes"] += as_float(r, "frame_bytes")
        decoded_total += 1
        w["decoded_total"] += 1
        if as_float(r, "decoded") > 0:
            decoded_ok += 1
            w["decoded_ok"] += 1
    return windows, decoded_ok, decoded_total


def summarize_playback(rows, fps, window_s):
    windows = {}
    for i, r in enumerate(rows):
        idx = window_index(i, fps, window_s)
        w = windows.setdefault(idx, {"stall_us": 0.0, "quality": [], "played": 0, "stalled": 0})
        stall = as_float(r, "stall_us")
        w["stall_us"] += stall
        w["quality"].append(as_float(r, "quality"))
        if as_float(r, "chosen_sid", -1.0) < 0:
            w["stalled"] += 1
        else:
            w["played"] += 1
    return windows


def corr(xs, ys):
    if len(xs) < 2 or len(xs) != len(ys):
        return 0.0
    mx = sum(xs) / len(xs)
    my = sum(ys) / len(ys)
    vx = sum((x - mx) ** 2 for x in xs)
    vy = sum((y - my) ** 2 for y in ys)
    if vx <= 0 or vy <= 0:
        return 0.0
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / math.sqrt(vx * vy)


def main():
    args = parse_args()
    log_dir = Path(args.log_dir)
    send_path = newest(str(log_dir / "send_*.csv"))
    decode_path = newest(str(log_dir / "decode_*.csv"))
    playback_path = newest(str(log_dir / "playback_*.csv"))
    send_rows = read_rows(send_path)
    decode_rows = read_rows(decode_path)
    playback_rows = read_rows(playback_path)

    send_w = summarize_send(send_rows, args.fps, args.window_s)
    decode_w, decoded_ok, decoded_total = summarize_decode(decode_rows, args.fps, args.window_s)
    playback_w = summarize_playback(playback_rows, args.fps, args.window_s)

    all_indices = sorted(set(send_w) | set(decode_w) | set(playback_w))
    out_rows = []
    for idx in all_indices:
        sw = send_w.get(idx, {})
        dw = decode_w.get(idx, {})
        pw = playback_w.get(idx, {})
        row = {
            "window": idx,
            "time_start_s": idx * args.window_s,
            "target_bps_avg": sum(sw.get("target", [])) / len(sw.get("target", [])) if sw.get("target") else 0.0,
            "encoder_target_bps_avg": sum(sw.get("applied", [])) / len(sw.get("applied", [])) if sw.get("applied") else 0.0,
            "tx_encoded_bps": 8.0 * sw.get("encoded_bytes", 0.0) / args.window_s,
            "rx_encoded_bps": 8.0 * dw.get("rx_frame_bytes", 0.0) / args.window_s,
            "sent_packets": sw.get("sent_packets", 0.0),
            "frames": sw.get("frames", 0),
            "decoded_ok": dw.get("decoded_ok", 0),
            "decoded_total": dw.get("decoded_total", 0),
            "stall_ms": pw.get("stall_us", 0.0) / 1000.0,
            "quality_avg": sum(pw.get("quality", [])) / len(pw.get("quality", [])) if pw.get("quality") else 0.0,
        }
        out_rows.append(row)

    if args.csv_out:
        with open(args.csv_out, "w", newline="") as f:
            fields = list(out_rows[0].keys()) if out_rows else [
                "window", "time_start_s", "target_bps_avg", "encoder_target_bps_avg",
                "tx_encoded_bps", "rx_encoded_bps", "sent_packets", "frames",
                "decoded_ok", "decoded_total", "stall_ms", "quality_avg",
            ]
            w = csv.DictWriter(f, fieldnames=fields)
            w.writeheader()
            w.writerows(out_rows)

    targets = [r["encoder_target_bps_avg"] for r in out_rows if r["encoder_target_bps_avg"] > 0]
    encoded = [r["tx_encoded_bps"] for r in out_rows if r["encoder_target_bps_avg"] > 0]
    paired = [(r["encoder_target_bps_avg"], r["tx_encoded_bps"]) for r in out_rows if r["encoder_target_bps_avg"] > 0]
    print(f"send_csv={send_path or 'NA'}")
    print(f"decode_csv={decode_path or 'NA'}")
    print(f"playback_csv={playback_path or 'NA'}")
    print(f"windows={len(out_rows)} decoded={decoded_ok}/{decoded_total}")
    if targets and encoded:
        print(f"target_bps_median={median(targets):.0f}")
        print(f"tx_encoded_bps_median={median(encoded):.0f}")
        print(f"target_encoded_corr={corr([p[0] for p in paired], [p[1] for p in paired]):.4f}")


if __name__ == "__main__":
    main()

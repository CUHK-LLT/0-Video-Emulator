#!/usr/bin/env python3
import argparse
import csv
import math
from pathlib import Path

import cv2
import numpy as np


def parse_args():
    p = argparse.ArgumentParser(description="Evaluate decoded I420 YUV against a fixed video source.")
    p.add_argument("--source", required=True, help="Reference video, e.g. video.mp4")
    p.add_argument("--decoded-yuv", default="", help="Receiver single-layer dec_*.yuv output")
    p.add_argument("--played-yuv", default="", help="Receiver --played-yuv final playback I420 stream")
    p.add_argument("--played-index", default="", help="Receiver --played-index CSV for --played-yuv")
    p.add_argument("--layer-yuv", action="append", default=[],
                   help="Layer spec sid:path:WIDTHxHEIGHT, repeatable, e.g. 0:dec_s0.yuv:960x540")
    p.add_argument("--width", type=int, default=0)
    p.add_argument("--height", type=int, default=0)
    p.add_argument("--fps", type=float, required=True)
    p.add_argument("--frames", type=int, default=0, help="Maximum frames to evaluate; 0 means all decoded frames")
    p.add_argument("--decode-csv", default="", help="Optional receiver decode CSV for temporal_unit_id alignment")
    p.add_argument("--csv-out", default="", help="Optional per-frame CSV output")
    return p.parse_args()


def parse_layer_spec(spec):
    try:
        sid_s, path_s, dims_s = spec.split(":", 2)
        width_s, height_s = dims_s.lower().split("x", 1)
        sid = int(sid_s)
        width = int(width_s)
        height = int(height_s)
    except ValueError as exc:
        raise SystemExit(f"invalid --layer-yuv '{spec}', expected sid:path:WIDTHxHEIGHT") from exc
    if sid < 0 or width <= 0 or height <= 0:
        raise SystemExit(f"invalid --layer-yuv '{spec}', sid/width/height must be positive")
    return {"sid": sid, "path": Path(path_s), "width": width, "height": height}


def psnr(a, b):
    mse = np.mean((a.astype(np.float32) - b.astype(np.float32)) ** 2)
    if mse <= 1e-12:
        return 99.0
    return 20.0 * math.log10(255.0 / math.sqrt(mse))


def ssim_gray(a, b):
    a = a.astype(np.float32)
    b = b.astype(np.float32)
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    mu_a = cv2.GaussianBlur(a, (11, 11), 1.5)
    mu_b = cv2.GaussianBlur(b, (11, 11), 1.5)
    sigma_a = cv2.GaussianBlur(a * a, (11, 11), 1.5) - mu_a * mu_a
    sigma_b = cv2.GaussianBlur(b * b, (11, 11), 1.5) - mu_b * mu_b
    sigma_ab = cv2.GaussianBlur(a * b, (11, 11), 1.5) - mu_a * mu_b
    score = ((2 * mu_a * mu_b + c1) * (2 * sigma_ab + c2)) / (
        (mu_a * mu_a + mu_b * mu_b + c1) * (sigma_a + sigma_b + c2)
    )
    return float(np.mean(score))


def read_i420_frame(f, width, height):
    size = width * height * 3 // 2
    raw = f.read(size)
    if len(raw) != size:
        return None
    yuv = np.frombuffer(raw, dtype=np.uint8).reshape((height * 3 // 2, width))
    return cv2.cvtColor(yuv, cv2.COLOR_YUV2BGR_I420)


def read_i420_frame_at(path, byte_offset, width, height):
    with Path(path).open("rb") as f:
        f.seek(byte_offset)
        return read_i420_frame(f, width, height)


def reference_frames(path, width, height, fps, max_emit=0):
    cap = cv2.VideoCapture(str(path))
    if not cap.isOpened():
        raise RuntimeError(f"cannot open source video: {path}")
    src_fps = cap.get(cv2.CAP_PROP_FPS) or fps
    next_emit_s = 0.0
    decoded_idx = 0
    while True:
        ok, frame = cap.read()
        if not ok:
            break
        t = decoded_idx / src_fps
        decoded_idx += 1
        if fps >= src_fps or t + 1e-6 >= next_emit_s:
            yield cv2.resize(frame, (width, height), interpolation=cv2.INTER_LINEAR)
            next_emit_s += 1.0 / fps
            if max_emit > 0 and next_emit_s * fps >= max_emit:
                break
    cap.release()


def load_layer_frame_indices(decode_csv, sid):
    if not decode_csv:
        return None
    col = f"s{sid}_decoded"
    out = []
    with open(decode_csv, newline="") as f:
        reader = csv.DictReader(f)
        if col not in reader.fieldnames or "temporal_unit_id" not in reader.fieldnames:
            return None
        for row in reader:
            if row.get(col) == "1":
                out.append(int(row["temporal_unit_id"]))
    return out


def load_played_index(path):
    rows = []
    with open(path, newline="") as f:
        reader = csv.DictReader(f)
        required = {"played_index", "temporal_unit_id", "chosen_sid", "width", "height", "byte_offset"}
        if not required.issubset(set(reader.fieldnames or [])):
            raise SystemExit(f"played index missing columns: {sorted(required)}")
        for row in reader:
            parsed = {
                "played_index": int(row["played_index"]),
                "temporal_unit_id": int(row["temporal_unit_id"]),
                "chosen_sid": int(row["chosen_sid"]),
                "width": int(row["width"]),
                "height": int(row["height"]),
                "byte_offset": int(row["byte_offset"]),
            }
            if "sample_ts_us" in row:
                parsed["sample_ts_us"] = int(row["sample_ts_us"])
            rows.append(parsed)
    return rows


def evaluate_played(args):
    index_rows = load_played_index(args.played_index)
    if args.frames > 0:
        index_rows = index_rows[:args.frames]
    if not index_rows:
        return []
    max_width = max(r["width"] for r in index_rows)
    max_height = max(r["height"] for r in index_rows)
    for row in index_rows:
        row["source_frame"] = row["played_index"] if "sample_ts_us" in row else row["temporal_unit_id"]
    max_frame = max(r["source_frame"] for r in index_rows)
    refs = list(reference_frames(Path(args.source), max_width, max_height, args.fps, max_frame + 1))
    rows = []
    for row in index_rows:
        frame_no = row["source_frame"]
        if frame_no < 0 or frame_no >= len(refs) or frame_no > max_frame:
            continue
        dec = read_i420_frame_at(args.played_yuv, row["byte_offset"], row["width"], row["height"])
        if dec is None:
            break
        ref = cv2.resize(refs[frame_no], (row["width"], row["height"]), interpolation=cv2.INTER_LINEAR)
        y_ref = cv2.cvtColor(ref, cv2.COLOR_BGR2GRAY)
        y_dec = cv2.cvtColor(dec, cv2.COLOR_BGR2GRAY)
        rows.append({
            "layer": row["chosen_sid"],
            "decoded_index": row["played_index"],
            "frame": frame_no,
            "psnr_y": psnr(y_ref, y_dec),
            "ssim_y": ssim_gray(y_ref, y_dec),
        })
    return rows


def evaluate_layer(args, layer):
    rows = []
    decoded_path = layer["path"]
    width = layer["width"]
    height = layer["height"]
    frame_indices = layer.get("frame_indices")
    refs = None
    ref_iter = None
    if frame_indices is None:
        ref_iter = reference_frames(Path(args.source), width, height, args.fps)
    else:
        refs = list(reference_frames(Path(args.source), width, height, args.fps))
    with decoded_path.open("rb") as f:
        idx = 0
        while args.frames <= 0 or idx < args.frames:
            dec = read_i420_frame(f, width, height)
            if dec is None:
                break
            if frame_indices is None:
                try:
                    ref = next(ref_iter)
                    frame_no = idx
                except StopIteration:
                    break
            else:
                if idx >= len(frame_indices):
                    break
                frame_no = frame_indices[idx]
                if frame_no >= len(refs):
                    break
                ref = refs[frame_no]
            y_ref = cv2.cvtColor(ref, cv2.COLOR_BGR2GRAY)
            y_dec = cv2.cvtColor(dec, cv2.COLOR_BGR2GRAY)
            row = {
                "layer": layer["sid"],
                "decoded_index": idx,
                "frame": frame_no,
                "psnr_y": psnr(y_ref, y_dec),
                "ssim_y": ssim_gray(y_ref, y_dec),
            }
            rows.append(row)
            idx += 1
    return rows


def main():
    args = parse_args()
    if args.played_yuv or args.played_index:
        if not args.played_yuv or not args.played_index:
            raise SystemExit("provide both --played-yuv and --played-index")
        rows = evaluate_played(args)
        if not rows:
            print("played frames=0")
        else:
            psnrs = [r["psnr_y"] for r in rows]
            ssims = [r["ssim_y"] for r in rows]
            print(f"played frames={len(rows)}")
            print(f"played psnr_y_avg={np.mean(psnrs):.4f} psnr_y_p50={np.percentile(psnrs, 50):.4f}")
            print(f"played ssim_y_avg={np.mean(ssims):.6f} ssim_y_p50={np.percentile(ssims, 50):.6f}")
        if args.csv_out:
            with open(args.csv_out, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=["layer", "decoded_index", "frame", "psnr_y", "ssim_y"])
                w.writeheader()
                w.writerows(rows)
        return

    layers = [parse_layer_spec(spec) for spec in args.layer_yuv]
    if not layers:
        if not args.decoded_yuv or args.width <= 0 or args.height <= 0:
            raise SystemExit("provide either --layer-yuv or --decoded-yuv with --width/--height")
        layers = [{"sid": 0, "path": Path(args.decoded_yuv), "width": args.width, "height": args.height}]
    for layer in layers:
        layer["frame_indices"] = load_layer_frame_indices(args.decode_csv, layer["sid"])

    all_rows = []
    for layer in layers:
        rows = evaluate_layer(args, layer)
        all_rows.extend(rows)
        if not rows:
            print(f"layer={layer['sid']} frames=0")
            continue
        psnrs = [r["psnr_y"] for r in rows]
        ssims = [r["ssim_y"] for r in rows]
        print(
            f"layer={layer['sid']} width={layer['width']} height={layer['height']} frames={len(rows)}"
        )
        print(f"layer={layer['sid']} psnr_y_avg={np.mean(psnrs):.4f} psnr_y_p50={np.percentile(psnrs, 50):.4f}")
        print(f"layer={layer['sid']} ssim_y_avg={np.mean(ssims):.6f} ssim_y_p50={np.percentile(ssims, 50):.6f}")

    if args.csv_out:
        with open(args.csv_out, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=["layer", "decoded_index", "frame", "psnr_y", "ssim_y"])
            w.writeheader()
            w.writerows(all_rows)


if __name__ == "__main__":
    main()

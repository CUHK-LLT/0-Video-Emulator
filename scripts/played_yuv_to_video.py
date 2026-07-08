#!/usr/bin/env python3
import argparse
import csv
from pathlib import Path

import cv2
import numpy as np


def parse_args():
    p = argparse.ArgumentParser(description="Convert receiver --played-yuv plus --played-index to MP4.")
    p.add_argument("--played-yuv", required=True)
    p.add_argument("--played-index", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--fps", type=float, required=True)
    p.add_argument("--width", type=int, default=1920)
    p.add_argument("--height", type=int, default=1080)
    p.add_argument("--label", default="")
    p.add_argument("--max-frames", type=int, default=0)
    return p.parse_args()


def read_i420_at(handle, byte_offset, width, height):
    size = width * height * 3 // 2
    handle.seek(byte_offset)
    raw = handle.read(size)
    if len(raw) != size:
        return None
    yuv = np.frombuffer(raw, dtype=np.uint8).reshape((height * 3 // 2, width))
    return cv2.cvtColor(yuv, cv2.COLOR_YUV2BGR_I420)


def draw_label(frame, text):
    if not text:
        return frame
    cv2.rectangle(frame, (10, 10), (10 + 18 * len(text), 48), (0, 0, 0), -1)
    cv2.putText(frame, text, (20, 38), cv2.FONT_HERSHEY_SIMPLEX, 0.8, (255, 255, 255), 2, cv2.LINE_AA)
    return frame


def main():
    args = parse_args()
    rows = []
    with open(args.played_index, newline="") as f:
        reader = csv.DictReader(f)
        for row in reader:
            rows.append(row)
    if args.max_frames > 0:
        rows = rows[:args.max_frames]
    if not rows:
        raise SystemExit("empty played index")

    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    writer = cv2.VideoWriter(str(out_path), cv2.VideoWriter_fourcc(*"mp4v"), args.fps, (args.width, args.height))
    if not writer.isOpened():
        raise SystemExit(f"cannot open writer: {out_path}")

    with open(args.played_yuv, "rb") as yuv:
        count = 0
        for row in rows:
            width = int(row["width"])
            height = int(row["height"])
            frame = read_i420_at(yuv, int(row["byte_offset"]), width, height)
            if frame is None:
                break
            if width != args.width or height != args.height:
                frame = cv2.resize(frame, (args.width, args.height), interpolation=cv2.INTER_LINEAR)
            sid = row.get("chosen_sid", "?")
            tu = row.get("temporal_unit_id", "?")
            label = args.label
            if label:
                label = f"{label} sid={sid} tu={tu}"
            frame = draw_label(frame, label)
            writer.write(frame)
            count += 1
    writer.release()
    print(f"wrote {out_path} frames={count}")


if __name__ == "__main__":
    main()

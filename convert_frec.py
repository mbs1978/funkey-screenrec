#!/usr/bin/env python3
"""Convert FunKey S .frec screen recordings to MP4 or GIF using ffmpeg."""

import argparse
import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

FREC_MAGIC = b"FREC"
FREC_HEADER_FMT = "<4sHHHBBHH"
FREC_FRAME_FMT = "<IHHBBHI"

FLAG_ZLIB = 0x01
FLAG_XOR = 0x02
FLAG_REPEAT = 0x04


def xor_bytes(a: bytes, b: bytes) -> bytes:
    """Fast XOR of two equal-length byte buffers using big-int arithmetic."""
    ia = int.from_bytes(a, "little")
    ib = int.from_bytes(b, "little")
    return (ia ^ ib).to_bytes(len(a), "little")


def iter_frec_frames(path: Path):
    """Yield (header_dict, timestamp_ms, width, height, bpp, raw_frame_bytes)."""
    with path.open("rb") as f:
        hdr_size = struct.calcsize(FREC_HEADER_FMT)
        hdr_raw = f.read(hdr_size)
        if len(hdr_raw) < hdr_size:
            raise ValueError(f"{path}: truncated header")
        magic, version, w, h, bpp, pixfmt, target_fps, _ = struct.unpack(FREC_HEADER_FMT, hdr_raw)
        if magic != FREC_MAGIC or version != 1:
            raise ValueError(f"{path}: invalid FREC header (magic={magic!r}, version={version})")

        header = {
            "width": w,
            "height": h,
            "bpp": bpp,
            "pixfmt": pixfmt,
            "target_fps": target_fps or 20,
        }

        frame_hdr_size = struct.calcsize(FREC_FRAME_FMT)
        prev = None
        while True:
            fh_raw = f.read(frame_hdr_size)
            if not fh_raw:
                break
            if len(fh_raw) < frame_hdr_size:
                break  # Gracefully ignore partial trailing frame on abrupt power loss
            ts_ms, fw, fh, fbpp, flags, _, payload_size = struct.unpack(FREC_FRAME_FMT, fh_raw)
            payload = f.read(payload_size) if payload_size > 0 else b""
            if len(payload) < payload_size:
                break  # Gracefully stop at last complete frame

            expected_len = fw * fh * (fbpp // 8)
            if flags & FLAG_REPEAT:
                if prev is None:
                    continue
                frame = prev
            else:
                data = zlib.decompress(payload) if (flags & FLAG_ZLIB) else payload
                if len(data) != expected_len:
                    raise ValueError(
                        f"{path}: frame size mismatch (got {len(data)}, expected {expected_len})"
                    )
                if flags & FLAG_XOR:
                    if prev is None or len(prev) != len(data):
                        raise ValueError(f"{path}: XOR frame without valid baseline")
                    frame = xor_bytes(data, prev)
                else:
                    frame = data
            prev = frame
            yield header, ts_ms, fw, fh, fbpp, frame


def convert_file(in_path: Path, out_path: Path, fps_override: int | None, scale: int, make_gif: bool):
    frames_iter = iter_frec_frames(in_path)
    try:
        header, ts0, w, h, bpp, frame0 = next(frames_iter)
    except StopIteration:
        print(f"Skipping {in_path}: no frames", file=sys.stderr)
        return

    fps = fps_override or header["target_fps"]
    pix_fmt = "bgr0" if bpp == 32 else "rgb565le"
    out_w = w * scale
    out_h = h * scale

    cmd = [
        "ffmpeg",
        "-y",
        "-f", "rawvideo",
        "-pix_fmt", pix_fmt,
        "-s", f"{w}x{h}",
        "-r", str(fps),
        "-i", "-",
    ]
    if make_gif:
        vf = (
            f"scale={out_w}:{out_h}:flags=neighbor,"
            "split[s0][s1];[s0]palettegen=stats_mode=diff[p];[s1][p]paletteuse=dither=none"
        )
        cmd += ["-vf", vf, str(out_path)]
    else:
        cmd += [
            "-vf", f"scale={out_w}:{out_h}:flags=neighbor",
            "-c:v", "libx264",
            "-pix_fmt", "yuv420p",
            "-crf", "18",
            "-preset", "slow",
            "-movflags", "+faststart",
            str(out_path),
        ]

    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    assert proc.stdin is not None

    # Resample variable timestamps onto constant FPS timeline
    period_ms = 1000.0 / fps
    emitted = 0
    curr_frame = frame0
    curr_ts = ts0
    raw_count = 1

    def write_frame(buf: bytes):
        nonlocal emitted
        proc.stdin.write(buf)
        emitted += 1

    try:
        for _, next_ts, fw, fh, fbpp, next_frame in frames_iter:
            raw_count += 1
            if fw != w or fh != h or fbpp != bpp:
                # Keep original geometry for stream consistency; skip mismatched frames
                continue
            while emitted * period_ms < next_ts:
                write_frame(curr_frame)
            curr_frame = next_frame
            curr_ts = next_ts

        # Emit final frame at least once
        if emitted == 0 or emitted * period_ms <= curr_ts:
            write_frame(curr_frame)
    except BrokenPipeError:
        pass
    finally:
        try:
            proc.stdin.close()
        except OSError:
            pass

    ret = proc.wait()
    if ret != 0:
        raise RuntimeError(f"ffmpeg exited with status {ret} for {in_path}")

    dur_s = emitted / fps
    print(f"Converted {in_path.name} -> {out_path} ({raw_count} captured -> {emitted} CFR frames, {dur_s:.1f}s @ {fps}fps)")


def main():
    parser = argparse.ArgumentParser(description="Convert FunKey S .frec files to MP4 or GIF")
    parser.add_argument("inputs", nargs="+", help=".frec file(s) or directory containing .frec files")
    parser.add_argument("-o", "--outdir", help="Output directory (defaults to alongside input file)")
    parser.add_argument("--fps", type=int, help="Override output FPS (defaults to recording FPS)")
    parser.add_argument("--scale", type=int, default=4, help="Integer nearest-neighbor scale factor (default: 4 -> 960x960)")
    parser.add_argument("--gif", action="store_true", help="Export animated GIF instead of MP4")
    args = parser.parse_args()

    if not shutil.which("ffmpeg"):
        print("Error: ffmpeg not found on PATH (install with: brew install ffmpeg)", file=sys.stderr)
        sys.exit(1)

    files: list[Path] = []
    for raw in args.inputs:
        p = Path(raw).expanduser()
        if p.is_dir():
            files.extend(sorted(p.glob("*.frec")))
        elif p.is_file():
            files.append(p)
        else:
            print(f"Warning: skipping missing path {p}", file=sys.stderr)

    if not files:
        print("No .frec files found.", file=sys.stderr)
        sys.exit(1)

    ext = ".gif" if args.gif else ".mp4"
    outdir = Path(args.outdir).expanduser() if args.outdir else None
    if outdir:
        outdir.mkdir(parents=True, exist_ok=True)

    for f in files:
        dest = (outdir / f.with_suffix(ext).name) if outdir else f.with_suffix(ext)
        convert_file(f, dest, args.fps, args.scale, args.gif)


if __name__ == "__main__":
    main()

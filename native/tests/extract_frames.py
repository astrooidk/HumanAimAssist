"""Extracts evenly spaced JPEG frames from a video for the Windows self-test."""

import os
import sys


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: extract_frames.py <video> <output-directory>")
    try:
        import cv2
    except ImportError as exc:
        raise SystemExit(f"OpenCV is not available: {exc}")
    video_path, output_directory = sys.argv[1], sys.argv[2]
    capture = cv2.VideoCapture(video_path)
    if not capture.isOpened():
        raise SystemExit(f"Could not open video: {video_path}")
    os.makedirs(output_directory, exist_ok=True)
    total = int(capture.get(cv2.CAP_PROP_FRAME_COUNT) or 0)
    wanted = 16
    saved = 0
    if total > 0:
        indices = sorted({int(round(i * (total - 1) / (wanted - 1))) for i in range(wanted)})
        for index in indices:
            capture.set(cv2.CAP_PROP_POS_FRAMES, index)
            ok, frame = capture.read()
            if not ok or frame is None:
                continue
            path = os.path.join(output_directory, f"frame-{index:05d}.jpg")
            if cv2.imwrite(path, frame):
                saved += 1
    else:
        index = 0
        while saved < wanted:
            ok, frame = capture.read()
            if not ok or frame is None:
                break
            if index % 15 == 0:
                path = os.path.join(output_directory, f"frame-{index:05d}.jpg")
                if cv2.imwrite(path, frame):
                    saved += 1
            index += 1
    capture.release()
    if saved == 0:
        raise SystemExit(f"No frames could be extracted from {video_path}")
    print(f"Extracted {saved} test frame(s) into {output_directory}")


if __name__ == "__main__":
    main()

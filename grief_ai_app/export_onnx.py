import argparse
import shutil
from pathlib import Path

from ultralytics import YOLO


def main():
    parser = argparse.ArgumentParser(description="Export griefAI's YOLO weights to a compact ONNX runtime model.")
    parser.add_argument("--source", required=True, help="Path to the source .pt model")
    parser.add_argument("--output", required=True, help="Path for the exported .onnx model")
    parser.add_argument("--imgsz", type=int, default=640)
    args = parser.parse_args()

    source = Path(args.source).resolve()
    output = Path(args.output).resolve()
    if not source.is_file():
        raise FileNotFoundError(f"Source model does not exist: {source}")
    output.parent.mkdir(parents=True, exist_ok=True)

    model = YOLO(str(source), task="detect")
    exported = Path(model.export(
        format="onnx",
        imgsz=args.imgsz,
        device="cpu",
        dynamic=False,
        half=False,
        simplify=False,
        opset=12,
        nms=False,
        verbose=True,
    )).resolve()
    if exported != output:
        shutil.copy2(exported, output)
    print(f"ONNX model ready: {output} ({output.stat().st_size / (1024 * 1024):.1f} MB)")


if __name__ == "__main__":
    main()

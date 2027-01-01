"""Resolve bundled assets and keep mutable runtime state beside the executable."""
from pathlib import Path
import shutil
import sys


def bundle_root() -> Path:
    frozen_root = getattr(sys, "_MEIPASS", None)
    return Path(frozen_root) if frozen_root else Path(__file__).resolve().parents[1]


def resource_path(relative_path) -> Path:
    path = Path(relative_path)
    if path.is_absolute():
        return path

    external = Path.cwd() / path
    if external.exists():
        return external

    return bundle_root() / path


def ensure_runtime_config(filename="config.ini") -> Path:
    destination = Path.cwd() / filename
    if destination.is_file():
        return destination

    bundled = bundle_root() / filename
    if bundled.is_file():
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(bundled, destination)
    return destination

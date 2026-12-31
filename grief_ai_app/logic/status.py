"""Live status shared between the worker process and the launcher.

The worker rewrites status.json a few times a second; the launcher reads it to
show capture FPS, detection count and whether the aim key is held. Anything
that goes wrong here is silent by design: status is cosmetic.
"""
import json
import os
import time
from pathlib import Path

STATUS_PATH = Path("status.json")


def write_status(**fields):
    fields.setdefault("updated", time.time())
    try:
        tmp = STATUS_PATH.with_suffix(".tmp")
        tmp.write_text(json.dumps(fields), encoding="utf-8")
        os.replace(tmp, STATUS_PATH)
    except OSError:
        pass


def read_status(max_age=3.0):
    try:
        data = json.loads(STATUS_PATH.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    if not isinstance(data, dict):
        return None
    try:
        age = time.time() - float(data.get("updated", 0))
    except (TypeError, ValueError):
        return None
    return data if age <= max_age else None

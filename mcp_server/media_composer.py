"""Optional media utilities (MP4 encoding & Before/After sheet comparison) with graceful fallback."""

from __future__ import annotations

import shutil
import time
from pathlib import Path
from typing import Any

from .retention import DEFAULT_CAPTURES_MAX_BYTES, DEFAULT_CAPTURES_MAX_FILES, prune_directory


def encode_frames_to_mp4(
    frames_dir: Path,
    output_mp4: Path,
    fps: float = 12.0,
    cleanup_frames_dir: bool = True,
) -> dict[str, Any]:
    """Encode a directory of sequentially named JPEG frames into an MP4 video using OpenCV if installed."""
    if not frames_dir.is_dir():
        return {"ok": False, "error": f"Frames directory does not exist: {frames_dir}"}

    frame_paths = sorted(frames_dir.glob("frame_*.jpg"))
    if not frame_paths:
        if cleanup_frames_dir:
            shutil.rmtree(frames_dir, ignore_errors=True)
        return {"ok": False, "error": f"No frame_*.jpg files found in {frames_dir}"}

    try:
        import cv2  # type: ignore
    except ImportError:
        return {
            "ok": False,
            "optional_dependency_missing": True,
            "error": "opencv-python (cv2) is not installed; keeping contact sheet only.",
        }

    first = cv2.imread(str(frame_paths[0]))
    if first is None:
        return {"ok": False, "error": f"Failed to read first frame: {frame_paths[0]}"}

    height, width = first.shape[:2]
    output_mp4.parent.mkdir(parents=True, exist_ok=True)
    fourcc = cv2.VideoWriter_fourcc(*"mp4v")
    writer = cv2.VideoWriter(str(output_mp4), fourcc, max(1.0, float(fps)), (width, height))
    if not writer.isOpened():
        return {"ok": False, "error": f"cv2.VideoWriter failed to open: {output_mp4}"}

    written = 0
    try:
        for path in frame_paths:
            img = cv2.imread(str(path))
            if img is None:
                continue
            if img.shape[1] != width or img.shape[0] != height:
                img = cv2.resize(img, (width, height))
            writer.write(img)
            written += 1
    finally:
        writer.release()

    if cleanup_frames_dir:
        shutil.rmtree(frames_dir, ignore_errors=True)

    prune_directory(output_mp4.parent, DEFAULT_CAPTURES_MAX_FILES, DEFAULT_CAPTURES_MAX_BYTES)
    return {
        "ok": written > 0 and output_mp4.is_file(),
        "video_path": str(output_mp4),
        "mime_type": "video/mp4",
        "frames": written,
        "fps": fps,
        "width": width,
        "height": height,
        "size_kb": round(output_mp4.stat().st_size / 1024.0, 1) if output_mp4.is_file() else 0.0,
    }


def compose_before_after_image(
    before_path: Path,
    after_path: Path,
    output_path: Path | None = None,
    before_label: str = "BEFORE",
    after_label: str = "AFTER",
) -> dict[str, Any]:
    """Stack two contact sheets or screenshots vertically for side-by-side Gemini visual diff."""
    if not before_path.is_file() or not after_path.is_file():
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "FILE_NOT_FOUND", "message": "before_path and after_path must both exist."},
        }

    try:
        import cv2  # type: ignore
        import numpy as np  # type: ignore
    except ImportError:
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "OPTIONAL_DEP_MISSING", "message": "opencv-python (cv2) is required to compose comparison images."},
        }

    img_a = cv2.imread(str(before_path))
    img_b = cv2.imread(str(after_path))
    if img_a is None or img_b is None:
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "IMAGE_READ_FAILED", "message": "Failed to decode before/after images."},
        }

    target_w = min(max(img_a.shape[1], img_b.shape[1]), 1920)

    def _fit_and_banner(img: Any, label: str, color: tuple[int, int, int]) -> Any:
        scale = target_w / float(img.shape[1])
        new_h = max(1, int(round(img.shape[0] * scale)))
        resized = cv2.resize(img, (target_w, new_h), interpolation=cv2.INTER_AREA)
        banner = np.full((34, target_w, 3), color, dtype=np.uint8)
        cv2.putText(banner, label, (12, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (255, 255, 255), 2, cv2.LINE_AA)
        return np.vstack([banner, resized])

    top = _fit_and_banner(img_a, before_label, (48, 48, 96))
    bottom = _fit_and_banner(img_b, after_label, (42, 88, 52))
    divider = np.full((4, target_w, 3), (20, 20, 20), dtype=np.uint8)
    combined = np.vstack([top, divider, bottom])

    resolved_out = output_path or (
        after_path.parent / f"compare_{time.strftime('%Y%m%d_%H%M%S')}.jpg"
    )
    resolved_out.parent.mkdir(parents=True, exist_ok=True)
    cv2.imwrite(str(resolved_out), combined, [int(cv2.IMWRITE_JPEG_QUALITY), 88])
    prune_directory(resolved_out.parent, DEFAULT_CAPTURES_MAX_FILES, DEFAULT_CAPTURES_MAX_BYTES)

    return {
        "ok": True,
        "data": {
            "comparison_path": str(resolved_out),
            "mime_type": "image/jpeg",
            "width": int(combined.shape[1]),
            "height": int(combined.shape[0]),
            "size_kb": round(resolved_out.stat().st_size / 1024.0, 1),
        },
        "warnings": [],
        "error": None,
    }

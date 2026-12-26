"""Style-agnostic visual comfort & readability photometric analyzer with 2x2 diagnostic plate output.

Zero mandatory third-party imports at module import time; lazily uses OpenCV (cv2) + NumPy
when analyzing images and degrades gracefully if optional dependencies are missing.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path
from typing import Any

from .retention import DEFAULT_CAPTURES_MAX_BYTES, DEFAULT_CAPTURES_MAX_FILES, prune_directory

# Style-agnostic optical presets organized by lighting/gameplay condition rather than art style.
VISUAL_PRESETS: dict[str, dict[str, Any]] = {
    "balanced_midkey": {
        "description": "General indoor/outdoor gameplay (balanced mid-key lighting & readability).",
        "l_p5_min": 7.0,
        "l_p50_min": 28.0,
        "l_p50_max": 78.0,
        "l_p99_max": 195.0,
        "l_std_min": 18.0,
        "crushed_black_max_pct": 2.5,
        "clipped_white_max_pct": 0.3,
        "bright_200_max_pct": 4.0,
        "sat_p50_max": 0.45,
        "pop_area_max_pct": 3.5,
        "glare_highsat_max_pct": 0.8,
    },
    "dark_interior": {
        "description": "Dark interiors, dungeons, night scenes, moody arenas (readable shadows, no black crush).",
        "l_p5_min": 6.0,
        "l_p50_min": 18.0,
        "l_p50_max": 58.0,
        "l_p99_max": 185.0,
        "l_std_min": 16.0,
        "crushed_black_max_pct": 4.0,
        "clipped_white_max_pct": 0.25,
        "bright_200_max_pct": 2.5,
        "sat_p50_max": 0.42,
        "pop_area_max_pct": 3.0,
        "glare_highsat_max_pct": 0.6,
    },
    "bright_outdoor": {
        "description": "Daylight, snow, sunny vistas, or bright stylized worlds (soft highlight roll-off, no glare).",
        "l_p5_min": 10.0,
        "l_p50_min": 62.0,
        "l_p50_max": 135.0,
        "l_p99_max": 215.0,
        "l_std_min": 20.0,
        "crushed_black_max_pct": 2.0,
        "clipped_white_max_pct": 0.6,
        "bright_200_max_pct": 12.0,
        "sat_p50_max": 0.48,
        "pop_area_max_pct": 4.0,
        "glare_highsat_max_pct": 1.2,
    },
    "combat_vfx": {
        "description": "Active gunfire, explosions, spell bursts, or dense projectile frames (controlled peak energy).",
        "l_p5_min": 6.0,
        "l_p50_min": 24.0,
        "l_p50_max": 100.0,
        "l_p99_max": 235.0,
        "l_std_min": 18.0,
        "crushed_black_max_pct": 3.5,
        "clipped_white_max_pct": 1.5,
        "bright_200_max_pct": 12.0,
        "sat_p50_max": 0.58,
        "pop_area_max_pct": 20.0,
        "glare_highsat_max_pct": 4.5,
    },
    "greybox_blockout": {
        "description": "Early whitebox/greybox prototyping (checks exposure, shadow floor, contrast & value hierarchy).",
        "l_p5_min": 10.0,
        "l_p50_min": 42.0,
        "l_p50_max": 140.0,
        "l_p99_max": 215.0,
        "l_std_min": 18.0,
        "crushed_black_max_pct": 1.5,
        "clipped_white_max_pct": 0.5,
        "bright_200_max_pct": 10.0,
        "sat_p50_max": 0.35,
        "pop_area_max_pct": 5.0,
        "glare_highsat_max_pct": 1.0,
    },
}


def _detect_letterbox_rows(img: Any, np_mod: Any) -> tuple[int, int, bool]:
    """Detect solid near-black top/bottom letterbox bars so cutscenes do not skew shadow metrics."""
    h, _ = img.shape[:2]
    row_means = np_mod.mean(img, axis=(1, 2))
    top = 0
    while top < int(h * 0.22) and row_means[top] < 4.5:
        top += 1
    bottom = h
    while bottom > int(h * 0.78) and row_means[bottom - 1] < 4.5:
        bottom -= 1
    cropped = top >= int(h * 0.04) and (h - bottom) >= int(h * 0.04)
    if not cropped:
        return 0, h, False
    return top, bottom, True


def _eval_upper(metric: str, value: float, limit: float, warn_ratio: float = 0.85, fail_ratio: float = 1.5) -> dict[str, Any]:
    if value > limit * fail_ratio:
        status = "FAIL"
    elif value > limit:
        status = "WARN"
    else:
        status = "PASS"
    return {"metric": metric, "value": round(value, 2), "limit": f"<= {limit}", "status": status}


def _eval_lower(metric: str, value: float, limit: float, fail_ratio: float = 0.5) -> dict[str, Any]:
    if value < limit * fail_ratio:
        status = "FAIL"
    elif value < limit:
        status = "WARN"
    else:
        status = "PASS"
    return {"metric": metric, "value": round(value, 2), "limit": f">= {limit}", "status": status}


def _eval_range(metric: str, value: float, lo: float, hi: float, margin: float = 15.0) -> dict[str, Any]:
    if value < lo - margin or value > hi + margin:
        status = "FAIL"
    elif value < lo or value > hi:
        status = "WARN"
    else:
        status = "PASS"
    return {"metric": metric, "value": round(value, 2), "limit": f"[{lo}, {hi}]", "status": status}


def _render_diagnostic_plate(
    img_bgr: Any,
    metrics: dict[str, Any],
    preset: str,
    verdict: str,
    source_name: str,
    output_path: Path,
    cv2_mod: Any,
    np_mod: Any,
) -> dict[str, Any]:
    """Generate a 2x2 diagnostic plate: Original | Greyscale | 6-Band Value Map | Saturation/Pop Isolation."""
    target_w = 960
    src_h, src_w = img_bgr.shape[:2]
    target_h = max(270, min(600, int(round(src_h * (target_w / float(max(1, src_w)))))))
    orig = cv2_mod.resize(img_bgr, (target_w, target_h), interpolation=cv2_mod.INTER_AREA)

    rgb = cv2_mod.cvtColor(orig, cv2_mod.COLOR_BGR2RGB).astype(np_mod.float32) / 255.0
    luma_f = (0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]) * 255.0
    luma_u8 = np_mod.clip(luma_f, 0, 255).astype(np_mod.uint8)
    grey_bgr = cv2_mod.cvtColor(luma_u8, cv2_mod.COLOR_GRAY2BGR)

    # 6-band perceptual value map (BGR colors)
    zones = np_mod.zeros_like(orig)
    zones[luma_f < 15] = (110, 40, 20)
    zones[(luma_f >= 15) & (luma_f < 55)] = (75, 65, 55)
    zones[(luma_f >= 55) & (luma_f < 120)] = (140, 140, 135)
    zones[(luma_f >= 120) & (luma_f < 185)] = (150, 195, 220)
    zones[(luma_f >= 185) & (luma_f < 230)] = (60, 205, 255)
    zones[luma_f >= 230] = (40, 40, 255)

    # Saturation & emissive pop isolation
    hsv = cv2_mod.cvtColor(orig, cv2_mod.COLOR_BGR2HSV)
    sat = hsv[:, :, 1].astype(np_mod.float32) / 255.0
    val = hsv[:, :, 2].astype(np_mod.float32) / 255.0
    pop_strength = (
        np_mod.clip((sat - 0.42) / 0.35, 0.0, 1.0) * np_mod.clip((val - 0.25) / 0.35, 0.0, 1.0)
    )[:, :, None]
    dim_grey = grey_bgr.astype(np_mod.float32) * 0.25
    pop_vis = np_mod.clip(orig.astype(np_mod.float32) * pop_strength + dim_grey * (1.0 - pop_strength), 0, 255).astype(
        np_mod.uint8
    )

    def _stamp(panel: Any, text: str, bg: tuple[int, int, int] = (18, 18, 18)) -> None:
        cv2_mod.rectangle(panel, (0, 0), (target_w, 28), bg, -1)
        cv2_mod.putText(panel, text, (10, 19), cv2_mod.FONT_HERSHEY_SIMPLEX, 0.56, (240, 240, 240), 1, cv2_mod.LINE_AA)

    lum = metrics["luminance"]
    clip = metrics["clipping"]
    chr_ = metrics["chroma"]
    sp = metrics["spatial"]
    banner_bg = (32, 78, 36) if verdict == "PASS" else ((25, 86, 130) if verdict == "WARN" else (30, 30, 120))

    short_name = source_name if len(source_name) <= 24 else f"{source_name[:11]}..{source_name[-11:]}"
    _stamp(
        orig,
        f"[{verdict}] {preset} | {short_name} | p5:{lum['p5']} p50:{lum['p50']} p95:{lum['p95']} p99:{lum['p99']} cW:{clip['clipped_white_pct']}%",
        bg=banner_bg,
    )
    _stamp(
        grey_bgr,
        f"GREYSCALE (Rec.709) | Mid(35-165):{clip['midtone_pct']}% std:{lum['std']} | Ctr:{sp['center_luma']} vs Bdr:{sp['border_luma']} ({sp['center_minus_border']:+.1f})",
    )
    _stamp(zones, "VALUE BANDS | Navy:<15 Slate:15-55 Grey:55-120 Cream:120-185 Amber:185-230 Red:>230")
    _stamp(
        pop_vis,
        f"SAT/EMISSIVE POP | Sat50:{chr_['sat_p50']} Sat90:{chr_['sat_p90']} Pop:{chr_['pop_area_pct']}% GlareHighSat:{chr_['glare_highsat_pct']}%",
    )

    plate = np_mod.vstack([np_mod.hstack([orig, grey_bgr]), np_mod.hstack([zones, pop_vis])])
    output_path.parent.mkdir(parents=True, exist_ok=True)
    cv2_mod.imwrite(str(output_path), plate, [int(cv2_mod.IMWRITE_JPEG_QUALITY), 88])
    return {
        "plate_path": str(output_path),
        "mime_type": "image/jpeg",
        "width": int(plate.shape[1]),
        "height": int(plate.shape[0]),
        "size_kb": round(output_path.stat().st_size / 1024.0, 1) if output_path.is_file() else 0.0,
    }


def analyze_frame(
    image_path: Path,
    preset: str = "balanced_midkey",
    save_plate: bool = True,
    plate_output_path: Path | None = None,
    thresholds: dict[str, float] | None = None,
    crop_letterbox: bool = True,
    prune_parent_if_captures: bool = True,
) -> dict[str, Any]:
    """Compute photometric comfort & readability metrics on an image and optionally render a 2x2 plate."""
    if not image_path.is_file():
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "FILE_NOT_FOUND", "message": f"Image file does not exist: {image_path}"},
        }

    if preset not in VISUAL_PRESETS:
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {
                "code": "INVALID_PRESET",
                "message": f"Unknown preset '{preset}'. Valid presets: {', '.join(VISUAL_PRESETS.keys())}",
            },
        }

    try:
        import cv2  # type: ignore
        import numpy as np  # type: ignore
    except ImportError:
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {
                "code": "OPTIONAL_DEP_MISSING",
                "message": "opencv-python (cv2) and numpy are required for visual frame analysis.",
            },
        }

    img = cv2.imread(str(image_path))
    if img is None:
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "IMAGE_READ_FAILED", "message": f"Failed to decode image: {image_path}"},
        }

    orig_h, orig_w = img.shape[:2]
    letterbox_cropped = False
    if crop_letterbox:
        top, bottom, letterbox_cropped = _detect_letterbox_rows(img, np)
        if letterbox_cropped:
            img = img[top:bottom, :]

    # Consistent analysis resolution (max width 960) for fast, resolution-independent stats
    h_cur, w_cur = img.shape[:2]
    if w_cur > 960:
        ana_h = max(1, int(round(h_cur * (960.0 / float(w_cur)))))
        ana = cv2.resize(img, (960, ana_h), interpolation=cv2.INTER_AREA)
    else:
        ana = img

    rgb = cv2.cvtColor(ana, cv2.COLOR_BGR2RGB).astype(np.float32) / 255.0
    luma = (0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]) * 255.0

    hsv = cv2.cvtColor(ana, cv2.COLOR_BGR2HSV)
    sat = hsv[:, :, 1].astype(np.float32) / 255.0
    val = hsv[:, :, 2].astype(np.float32) / 255.0

    pcts = [float(x) for x in np.percentile(luma, [1, 5, 10, 25, 50, 75, 90, 95, 99])]
    l_p1, l_p5, l_p10, l_p25, l_p50, l_p75, l_p90, l_p95, l_p99 = pcts
    l_mean = float(np.mean(luma))
    l_std = float(np.std(luma))

    crushed_black_pct = float(np.mean(luma < 8.0) * 100.0)
    deep_shadow_pct = float(np.mean(luma < 25.0) * 100.0)
    midtone_pct = float(np.mean((luma >= 35.0) & (luma <= 165.0)) * 100.0)
    bright_pct = float(np.mean(luma > 200.0) * 100.0)
    clipped_white_pct = float(np.mean(luma > 245.0) * 100.0)

    valid_sat = sat[val > 0.12]
    if valid_sat.size == 0:
        valid_sat = sat.ravel()
    sat_p50 = float(np.percentile(valid_sat, 50))
    sat_p90 = float(np.percentile(valid_sat, 90))
    pop_area_pct = float(np.mean((sat > 0.65) & (val > 0.45)) * 100.0)
    glare_highsat_pct = float(np.mean((luma > 150.0) & (sat > 0.60)) * 100.0)

    H, W = luma.shape
    center_luma = float(np.mean(luma[int(H * 0.35) : int(H * 0.65), int(W * 0.35) : int(W * 0.65)]))
    border_mask = np.ones((H, W), dtype=bool)
    border_mask[int(H * 0.2) : int(H * 0.8), int(W * 0.2) : int(W * 0.8)] = False
    border_luma = float(np.mean(luma[border_mask]))
    top_luma = float(np.mean(luma[: int(H * 0.25), :]))
    bot_left = luma[int(H * 0.65) :, : int(W * 0.35)]
    bot_right = luma[int(H * 0.65) :, int(W * 0.65) :]
    bottom_corners_luma = float(0.5 * (np.mean(bot_left) + np.mean(bot_right)))

    # Color cast check across shadows / midtones / highlights
    def _mean_rgb(mask: Any) -> list[float]:
        if int(np.sum(mask)) < 40:
            return [0.0, 0.0, 0.0]
        m = rgb[mask]
        return [round(float(np.mean(m[:, i])), 3) for i in range(3)]

    metrics: dict[str, Any] = {
        "luminance": {
            "p1": round(l_p1, 2),
            "p5": round(l_p5, 2),
            "p10": round(l_p10, 2),
            "p25": round(l_p25, 2),
            "p50": round(l_p50, 2),
            "p75": round(l_p75, 2),
            "p90": round(l_p90, 2),
            "p95": round(l_p95, 2),
            "p99": round(l_p99, 2),
            "mean": round(l_mean, 2),
            "std": round(l_std, 2),
        },
        "clipping": {
            "crushed_black_pct": round(crushed_black_pct, 2),
            "deep_shadow_pct": round(deep_shadow_pct, 2),
            "midtone_pct": round(midtone_pct, 2),
            "bright_200_pct": round(bright_pct, 2),
            "clipped_white_pct": round(clipped_white_pct, 2),
        },
        "chroma": {
            "sat_p50": round(sat_p50, 3),
            "sat_p90": round(sat_p90, 3),
            "pop_area_pct": round(pop_area_pct, 2),
            "glare_highsat_pct": round(glare_highsat_pct, 2),
        },
        "spatial": {
            "center_luma": round(center_luma, 2),
            "border_luma": round(border_luma, 2),
            "center_minus_border": round(center_luma - border_luma, 2),
            "top_luma": round(top_luma, 2),
            "bottom_corners_luma": round(bottom_corners_luma, 2),
        },
        "color_cast": {
            "shadows_rgb": _mean_rgb((luma >= 15) & (luma < 55)),
            "midtones_rgb": _mean_rgb((luma >= 55) & (luma < 145)),
            "highlights_rgb": _mean_rgb((luma >= 165) & (luma <= 245)),
        },
    }

    rules = dict(VISUAL_PRESETS[preset])
    if thresholds:
        for k, v in thresholds.items():
            if k in rules and isinstance(v, (int, float)):
                rules[k] = float(v)

    checks = [
        _eval_lower("shadow_floor_p5", l_p5, rules["l_p5_min"]),
        _eval_range("median_luma_p50", l_p50, rules["l_p50_min"], rules["l_p50_max"]),
        _eval_upper("highlight_ceiling_p99", l_p99, rules["l_p99_max"], fail_ratio=1.12),
        _eval_lower("contrast_std", l_std, rules["l_std_min"], fail_ratio=0.6),
        _eval_upper("crushed_black_pct", crushed_black_pct, rules["crushed_black_max_pct"], fail_ratio=2.0),
        _eval_upper("clipped_white_pct", clipped_white_pct, rules["clipped_white_max_pct"], fail_ratio=3.0),
        _eval_upper("bright_200_pct", bright_pct, rules["bright_200_max_pct"], fail_ratio=2.0),
        _eval_upper("median_saturation_p50", sat_p50, rules["sat_p50_max"], fail_ratio=1.35),
        _eval_upper("pop_area_pct", pop_area_pct, rules["pop_area_max_pct"], fail_ratio=2.0),
        _eval_upper("glare_highsat_pct", glare_highsat_pct, rules["glare_highsat_max_pct"], fail_ratio=2.5),
    ]

    statuses = {c["status"] for c in checks}
    verdict = "FAIL" if "FAIL" in statuses else ("WARN" if "WARN" in statuses else "PASS")
    issues = [c for c in checks if c["status"] != "PASS"]

    plate_info: dict[str, Any] | None = None
    if save_plate:
        resolved_plate = plate_output_path or (
            image_path.parent / f"audit_{image_path.stem}_{time.strftime('%H%M%S')}.jpg"
        )
        plate_info = _render_diagnostic_plate(
            img_bgr=img,
            metrics=metrics,
            preset=preset,
            verdict=verdict,
            source_name=image_path.name,
            output_path=resolved_plate,
            cv2_mod=cv2,
            np_mod=np,
        )
        if prune_parent_if_captures and resolved_plate.parent.name.lower() == "captures":
            prune_directory(resolved_plate.parent, DEFAULT_CAPTURES_MAX_FILES, DEFAULT_CAPTURES_MAX_BYTES)

    data: dict[str, Any] = {
        "image_path": str(image_path),
        "resolution": f"{orig_w}x{orig_h}",
        "letterbox_cropped": letterbox_cropped,
        "preset": preset,
        "verdict": verdict,
        "issue_count": len(issues),
        "issues": issues,
        "metrics": metrics,
        "checks": checks,
    }
    if plate_info is not None:
        data["diagnostic_plate"] = plate_info

    warnings = [f"{c['metric']}={c['value']} ({c['status']}, target {c['limit']})" for c in issues]
    return {"ok": True, "data": data, "warnings": warnings, "error": None}


def _cli_main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Style-agnostic photometric visual comfort & readability analyzer.")
    parser.add_argument("image_path", help="Path to PNG/JPG screenshot to analyze")
    parser.add_argument("--preset", default="balanced_midkey", choices=list(VISUAL_PRESETS.keys()))
    parser.add_argument("--no-plate", action="store_true", help="Skip generating 2x2 diagnostic plate image")
    parser.add_argument("--plate-out", default=None, help="Explicit output path for 2x2 diagnostic plate")
    parser.add_argument("--no-letterbox-crop", action="store_true", help="Do not auto-crop black letterbox bars")
    args = parser.parse_args(argv)

    res = analyze_frame(
        image_path=Path(args.image_path),
        preset=args.preset,
        save_plate=not args.no_plate,
        plate_output_path=Path(args.plate_out) if args.plate_out else None,
        crop_letterbox=not args.no_letterbox_crop,
    )
    print(json.dumps(res, ensure_ascii=False, indent=2))
    return 0 if res.get("ok") else 1


if __name__ == "__main__":
    raise SystemExit(_cli_main())

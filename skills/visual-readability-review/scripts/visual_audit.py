#!/usr/bin/env python3
"""Standalone style-agnostic visual comfort & readability analyzer for the visual-readability-review skill.

Works independently on any PNG/JPG screenshot or directory of screenshots (any engine or renderer).
Requires opencv-python (cv2) and numpy.
"""

from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path
from typing import Any

VISUAL_PRESETS: dict[str, dict[str, Any]] = {
    "balanced_midkey": {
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


def _detect_letterbox(img: Any, np_mod: Any) -> tuple[int, int, bool]:
    h = img.shape[0]
    row_means = np_mod.mean(img, axis=(1, 2))
    top = 0
    while top < int(h * 0.22) and row_means[top] < 4.5:
        top += 1
    bottom = h
    while bottom > int(h * 0.78) and row_means[bottom - 1] < 4.5:
        bottom -= 1
    cropped = top >= int(h * 0.04) and (h - bottom) >= int(h * 0.04)
    return (top, bottom, True) if cropped else (0, h, False)


def _eval_upper(metric: str, value: float, limit: float, fail_ratio: float = 1.5) -> dict[str, Any]:
    status = "FAIL" if value > limit * fail_ratio else ("WARN" if value > limit else "PASS")
    return {"metric": metric, "value": round(value, 2), "limit": f"<= {limit}", "status": status}


def _eval_lower(metric: str, value: float, limit: float, fail_ratio: float = 0.5) -> dict[str, Any]:
    status = "FAIL" if value < limit * fail_ratio else ("WARN" if value < limit else "PASS")
    return {"metric": metric, "value": round(value, 2), "limit": f">= {limit}", "status": status}


def _eval_range(metric: str, value: float, lo: float, hi: float, margin: float = 15.0) -> dict[str, Any]:
    status = "FAIL" if (value < lo - margin or value > hi + margin) else ("WARN" if (value < lo or value > hi) else "PASS")
    return {"metric": metric, "value": round(value, 2), "limit": f"[{lo}, {hi}]", "status": status}


def analyze_image(
    image_path: Path,
    preset: str = "balanced_midkey",
    save_plate: bool = True,
    plate_out: Path | None = None,
    crop_letterbox: bool = True,
    overrides: dict[str, float] | None = None,
) -> dict[str, Any]:
    try:
        import cv2  # type: ignore
        import numpy as np  # type: ignore
    except ImportError:
        return {"ok": False, "error": "opencv-python (cv2) and numpy are required."}

    img = cv2.imread(str(image_path))
    if img is None:
        return {"ok": False, "error": f"Failed to read image: {image_path}"}

    orig_h, orig_w = img.shape[:2]
    letterbox_cropped = False
    if crop_letterbox:
        top, bottom, letterbox_cropped = _detect_letterbox(img, np)
        if letterbox_cropped:
            img = img[top:bottom, :]

    h_cur, w_cur = img.shape[:2]
    ana = cv2.resize(img, (960, max(1, int(round(h_cur * 960.0 / max(1, w_cur))))), interpolation=cv2.INTER_AREA) if w_cur > 960 else img

    rgb = cv2.cvtColor(ana, cv2.COLOR_BGR2RGB).astype(np.float32) / 255.0
    luma = (0.2126 * rgb[:, :, 0] + 0.7152 * rgb[:, :, 1] + 0.0722 * rgb[:, :, 2]) * 255.0
    hsv = cv2.cvtColor(ana, cv2.COLOR_BGR2HSV)
    sat = hsv[:, :, 1].astype(np.float32) / 255.0
    val = hsv[:, :, 2].astype(np.float32) / 255.0

    p1, p5, p10, p25, p50, p75, p90, p95, p99 = [float(x) for x in np.percentile(luma, [1, 5, 10, 25, 50, 75, 90, 95, 99])]
    l_mean = float(np.mean(luma))
    l_std = float(np.std(luma))

    crushed_black_pct = float(np.mean(luma < 8.0) * 100.0)
    deep_shadow_pct = float(np.mean(luma < 25.0) * 100.0)
    midtone_pct = float(np.mean((luma >= 35.0) & (luma <= 165.0)) * 100.0)
    bright_200_pct = float(np.mean(luma > 200.0) * 100.0)
    clipped_white_pct = float(np.mean(luma > 245.0) * 100.0)

    valid_sat = sat[val > 0.12]
    if valid_sat.size == 0:
        valid_sat = sat.ravel()
    sat_p50 = float(np.percentile(valid_sat, 50))
    sat_p90 = float(np.percentile(valid_sat, 90))
    pop_area_pct = float(np.mean((sat > 0.65) & (val > 0.45)) * 100.0)
    glare_highsat_pct = float(np.mean((luma > 150.0) & (sat > 0.60)) * 100.0)

    H, W = luma.shape
    center_luma = float(np.mean(luma[int(H * 0.35):int(H * 0.65), int(W * 0.35):int(W * 0.65)]))
    border_mask = np.ones((H, W), dtype=bool)
    border_mask[int(H * 0.2):int(H * 0.8), int(W * 0.2):int(W * 0.8)] = False
    border_luma = float(np.mean(luma[border_mask]))
    top_luma = float(np.mean(luma[:int(H * 0.25), :]))
    bottom_corners_luma = float(0.5 * (np.mean(luma[int(H * 0.65):, :int(W * 0.35)]) + np.mean(luma[int(H * 0.65):, int(W * 0.65):])))

    rules = dict(VISUAL_PRESETS[preset])
    if overrides:
        for k, v in overrides.items():
            if k in rules:
                rules[k] = float(v)

    checks = [
        _eval_lower("shadow_floor_p5", p5, rules["l_p5_min"]),
        _eval_range("median_luma_p50", p50, rules["l_p50_min"], rules["l_p50_max"]),
        _eval_upper("highlight_ceiling_p99", p99, rules["l_p99_max"], fail_ratio=1.12),
        _eval_lower("contrast_std", l_std, rules["l_std_min"], fail_ratio=0.6),
        _eval_upper("crushed_black_pct", crushed_black_pct, rules["crushed_black_max_pct"], fail_ratio=2.0),
        _eval_upper("clipped_white_pct", clipped_white_pct, rules["clipped_white_max_pct"], fail_ratio=3.0),
        _eval_upper("bright_200_pct", bright_200_pct, rules["bright_200_max_pct"], fail_ratio=2.0),
        _eval_upper("median_saturation_p50", sat_p50, rules["sat_p50_max"], fail_ratio=1.35),
        _eval_upper("pop_area_pct", pop_area_pct, rules["pop_area_max_pct"], fail_ratio=2.0),
        _eval_upper("glare_highsat_pct", glare_highsat_pct, rules["glare_highsat_max_pct"], fail_ratio=2.5),
    ]
    statuses = {c["status"] for c in checks}
    verdict = "FAIL" if "FAIL" in statuses else ("WARN" if "WARN" in statuses else "PASS")
    issues = [c for c in checks if c["status"] != "PASS"]

    plate_path_str = None
    if save_plate:
        tw = 960
        th = max(270, min(600, int(round(h_cur * (tw / float(max(1, w_cur)))))))
        orig = cv2.resize(img, (tw, th), interpolation=cv2.INTER_AREA)
        org_rgb = cv2.cvtColor(orig, cv2.COLOR_BGR2RGB).astype(np.float32) / 255.0
        org_luma = (0.2126 * org_rgb[:, :, 0] + 0.7152 * org_rgb[:, :, 1] + 0.0722 * org_rgb[:, :, 2]) * 255.0
        grey = cv2.cvtColor(np.clip(org_luma, 0, 255).astype(np.uint8), cv2.COLOR_GRAY2BGR)

        zones = np.zeros_like(orig)
        zones[org_luma < 15] = (110, 40, 20)
        zones[(org_luma >= 15) & (org_luma < 55)] = (75, 65, 55)
        zones[(org_luma >= 55) & (org_luma < 120)] = (140, 140, 135)
        zones[(org_luma >= 120) & (org_luma < 185)] = (150, 195, 220)
        zones[(org_luma >= 185) & (org_luma < 230)] = (60, 205, 255)
        zones[org_luma >= 230] = (40, 40, 255)

        org_hsv = cv2.cvtColor(orig, cv2.COLOR_BGR2HSV)
        s = org_hsv[:, :, 1].astype(np.float32) / 255.0
        v = org_hsv[:, :, 2].astype(np.float32) / 255.0
        pop_w = (np.clip((s - 0.42) / 0.35, 0.0, 1.0) * np.clip((v - 0.25) / 0.35, 0.0, 1.0))[:, :, None]
        pop_vis = np.clip(orig.astype(np.float32) * pop_w + (grey.astype(np.float32) * 0.25) * (1.0 - pop_w), 0, 255).astype(np.uint8)

        def stamp(panel: Any, txt: str, bg: tuple[int, int, int] = (18, 18, 18)) -> None:
            cv2.rectangle(panel, (0, 0), (tw, 28), bg, -1)
            cv2.putText(panel, txt, (10, 19), cv2.FONT_HERSHEY_SIMPLEX, 0.56, (240, 240, 240), 1, cv2.LINE_AA)

        bg = (32, 78, 36) if verdict == "PASS" else ((25, 86, 130) if verdict == "WARN" else (30, 30, 120))
        short_name = image_path.name if len(image_path.name) <= 24 else f"{image_path.name[:11]}..{image_path.name[-11:]}"
        stamp(orig, f"[{verdict}] {preset} | {short_name} | p5:{p5:.1f} p50:{p50:.1f} p95:{p95:.1f} p99:{p99:.1f} cW:{clipped_white_pct:.2f}%", bg)
        stamp(grey, f"GREYSCALE (Rec.709) | Mid:{midtone_pct:.1f}% std:{l_std:.1f} | Ctr:{center_luma:.1f} vs Bdr:{border_luma:.1f} ({center_luma-border_luma:+.1f})")
        stamp(zones, "VALUE BANDS | Navy:<15 Slate:15-55 Grey:55-120 Cream:120-185 Amber:185-230 Red:>230")
        stamp(pop_vis, f"SAT/EMISSIVE POP | Sat50:{sat_p50:.2f} Sat90:{sat_p90:.2f} Pop:{pop_area_pct:.2f}% GlareHighSat:{glare_highsat_pct:.2f}%")

        plate = np.vstack([np.hstack([orig, grey]), np.hstack([zones, pop_vis])])
        out_p = plate_out or (image_path.parent / f"audit_{image_path.stem}_{time.strftime('%H%M%S')}.jpg")
        out_p.parent.mkdir(parents=True, exist_ok=True)
        cv2.imwrite(str(out_p), plate, [int(cv2.IMWRITE_JPEG_QUALITY), 88])
        plate_path_str = str(out_p)

    return {
        "ok": True,
        "image_path": str(image_path),
        "resolution": f"{orig_w}x{orig_h}",
        "letterbox_cropped": letterbox_cropped,
        "preset": preset,
        "verdict": verdict,
        "issue_count": len(issues),
        "issues": issues,
        "plate_path": plate_path_str,
        "metrics": {
            "luminance": {
                "p1": round(p1, 2), "p5": round(p5, 2), "p25": round(p25, 2),
                "p50": round(p50, 2), "p75": round(p75, 2), "p95": round(p95, 2),
                "p99": round(p99, 2), "mean": round(l_mean, 2), "std": round(l_std, 2),
            },
            "clipping": {
                "crushed_black_pct": round(crushed_black_pct, 2),
                "deep_shadow_pct": round(deep_shadow_pct, 2),
                "midtone_pct": round(midtone_pct, 2),
                "bright_200_pct": round(bright_200_pct, 2),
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
        },
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Standalone style-agnostic visual readability & comfort audit.")
    parser.add_argument("target", help="Image file or directory containing JPG/PNG screenshots")
    parser.add_argument("--preset", default="balanced_midkey", choices=list(VISUAL_PRESETS.keys()))
    parser.add_argument("--no-plate", action="store_true", help="Skip 2x2 diagnostic plate rendering")
    parser.add_argument("--plate-out", default=None, help="Output file (single image) or directory (batch)")
    parser.add_argument("--no-letterbox-crop", action="store_true", help="Keep black letterbox bars during analysis")
    parser.add_argument("--override", action="append", default=[], help="Override rule as key=value (repeatable)")
    args = parser.parse_args(argv)

    overrides: dict[str, float] = {}
    for item in args.override:
        if "=" in item:
            k, v = item.split("=", 1)
            overrides[k.strip()] = float(v.strip())

    target = Path(args.target)
    if target.is_file():
        res = analyze_image(
            target,
            preset=args.preset,
            save_plate=not args.no_plate,
            plate_out=Path(args.plate_out) if args.plate_out else None,
            crop_letterbox=not args.no_letterbox_crop,
            overrides=overrides or None,
        )
        print(json.dumps(res, ensure_ascii=False, indent=2))
        return 0 if res.get("ok") else 1

    if target.is_dir():
        imgs = sorted(p for p in target.iterdir() if p.is_file() and p.suffix.lower() in (".jpg", ".jpeg", ".png") and not p.name.startswith("audit_"))
        out_dir = Path(args.plate_out) if args.plate_out else None
        results = []
        for p in imgs:
            p_out = (out_dir / f"audit_{p.stem}.jpg") if out_dir else None
            results.append(
                analyze_image(
                    p,
                    preset=args.preset,
                    save_plate=not args.no_plate,
                    plate_out=p_out,
                    crop_letterbox=not args.no_letterbox_crop,
                    overrides=overrides or None,
                )
            )
        summary = {
            "ok": True,
            "directory": str(target),
            "preset": args.preset,
            "count": len(results),
            "pass": sum(1 for r in results if r.get("verdict") == "PASS"),
            "warn": sum(1 for r in results if r.get("verdict") == "WARN"),
            "fail": sum(1 for r in results if r.get("verdict") == "FAIL"),
            "items": results,
        }
        print(json.dumps(summary, ensure_ascii=False, indent=2))
        return 0

    print(json.dumps({"ok": False, "error": f"Path not found: {target}"}, ensure_ascii=False))
    return 1


if __name__ == "__main__":
    raise SystemExit(main())

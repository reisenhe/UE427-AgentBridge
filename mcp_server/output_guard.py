"""Token-economical output guard for MCP tool responses."""

from __future__ import annotations

import json
import os
import re
import time
from pathlib import Path
from typing import Any

from .retention import DEFAULT_OUTPUTS_MAX_BYTES, DEFAULT_OUTPUTS_MAX_FILES, prune_directory

DEFAULT_MAX_OUTPUT_CHARS = int(os.environ.get("UE427_BRIDGE_MAX_OUTPUT_CHARS", "16000"))


def compact_json(payload: Any) -> str:
    """Serialize payload as compact UTF-8 JSON without redundant whitespace."""
    return json.dumps(payload, ensure_ascii=False, separators=(",", ":"))


def _sanitize_name(name: str) -> str:
    return re.sub(r"[^a-zA-Z0-9_-]+", "_", name).strip("_") or "tool"


def apply_output_guard(
    tool_name: str,
    payload: dict[str, Any],
    project_dir: Path | None = None,
    max_chars: int = DEFAULT_MAX_OUTPUT_CHARS,
) -> str:
    """Return compact JSON, spilling oversized payloads to disk to protect context budget."""
    serialized = compact_json(payload)
    if len(serialized) <= max_chars:
        return serialized

    output_dir = (
        project_dir / "Saved" / "AgentBridge" / "Outputs"
        if project_dir is not None
        else Path.cwd() / "Saved" / "AgentBridge" / "Outputs"
    )
    output_dir.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%d_%H%M%S")
    filename = f"{_sanitize_name(tool_name)}_{stamp}_{int(time.time() * 1000) % 1000:03d}.json"
    out_path = output_dir / filename
    out_path.write_text(json.dumps(payload, ensure_ascii=False, indent=2), encoding="utf-8")
    prune_directory(output_dir, DEFAULT_OUTPUTS_MAX_FILES, DEFAULT_OUTPUTS_MAX_BYTES)

    preview_budget = max(800, min(2400, max_chars // 4))
    summary: dict[str, Any] = {
        "ok": payload.get("ok", True),
        "truncated_by_mcp_guard": True,
        "tool": tool_name,
        "original_chars": len(serialized),
        "max_chars": max_chars,
        "full_output_path": str(out_path),
        "hint": "Full structured JSON saved to full_output_path; refine filters/fields/limit or read that file selectively.",
    }
    if "error" in payload and payload["error"] is not None:
        summary["error"] = payload["error"]
    if "warnings" in payload and payload["warnings"]:
        summary["warnings"] = payload["warnings"][:10]
    summary["preview"] = serialized[:preview_budget] + "..."
    return compact_json(summary)

"""Automatic disk-usage retention policy for Saved/AgentBridge temporary artifacts."""

from __future__ import annotations

import os
import shutil
from pathlib import Path
from typing import Any

# Default quotas per Saved/AgentBridge subdirectory (env-overridable)
DEFAULT_CAPTURES_MAX_FILES = int(os.environ.get("UE427_BRIDGE_CAPTURES_MAX_FILES", "50"))
DEFAULT_CAPTURES_MAX_BYTES = int(os.environ.get("UE427_BRIDGE_CAPTURES_MAX_MB", "100")) * 1024 * 1024
DEFAULT_LOGS_MAX_FILES = int(os.environ.get("UE427_BRIDGE_LOGS_MAX_FILES", "30"))
DEFAULT_LOGS_MAX_BYTES = int(os.environ.get("UE427_BRIDGE_LOGS_MAX_MB", "50")) * 1024 * 1024
DEFAULT_OUTPUTS_MAX_FILES = int(os.environ.get("UE427_BRIDGE_OUTPUTS_MAX_FILES", "30"))
DEFAULT_OUTPUTS_MAX_BYTES = int(os.environ.get("UE427_BRIDGE_OUTPUTS_MAX_MB", "30")) * 1024 * 1024
DEFAULT_SNAPSHOTS_MAX_FILES = int(os.environ.get("UE427_BRIDGE_SNAPSHOTS_MAX_FILES", "20"))
DEFAULT_SNAPSHOTS_MAX_BYTES = int(os.environ.get("UE427_BRIDGE_SNAPSHOTS_MAX_MB", "50")) * 1024 * 1024
DEFAULT_REPORTS_MAX_DIRS = int(os.environ.get("UE427_BRIDGE_REPORTS_MAX_DIRS", "20"))
DEFAULT_REPORTS_MAX_BYTES = int(os.environ.get("UE427_BRIDGE_REPORTS_MAX_MB", "50")) * 1024 * 1024


def _entry_size(path: Path) -> int:
    if path.is_file():
        try:
            return path.stat().st_size
        except OSError:
            return 0
    total = 0
    for child in path.rglob("*"):
        if child.is_file():
            try:
                total += child.stat().st_size
            except OSError:
                pass
    return total


def _entry_mtime(path: Path) -> float:
    try:
        return path.stat().st_mtime
    except OSError:
        return 0.0


def prune_directory(
    directory: Path,
    max_entries: int,
    max_bytes: int,
    directories_only: bool = False,
    dry_run: bool = False,
) -> dict[str, Any]:
    """Prune oldest files (or subdirs) in directory until within max_entries and max_bytes."""
    if not directory.is_dir():
        return {"directory": str(directory), "removed_count": 0, "freed_bytes": 0, "remaining_count": 0, "remaining_bytes": 0}

    entries = [p for p in directory.iterdir() if (p.is_dir() if directories_only else p.is_file())]
    # Sort newest first so we keep the most recent items and drop the tail
    entries.sort(key=_entry_mtime, reverse=True)

    kept_count = 0
    kept_bytes = 0
    removed_count = 0
    freed_bytes = 0

    for idx, entry in enumerate(entries):
        size = _entry_size(entry)
        # Always keep the single newest entry when quota > 0 so a brand-new artifact isn't immediately deleted
        must_keep_newest = idx == 0 and max_entries > 0
        within_limits = (kept_count + 1 <= max_entries) and (kept_bytes + size <= max_bytes)
        if must_keep_newest or within_limits:
            kept_count += 1
            kept_bytes += size
            continue

        if not dry_run:
            try:
                if entry.is_dir():
                    shutil.rmtree(entry, ignore_errors=True)
                else:
                    entry.unlink(missing_ok=True)
            except OSError:
                kept_count += 1
                kept_bytes += size
                continue
        removed_count += 1
        freed_bytes += size

    return {
        "directory": str(directory),
        "removed_count": removed_count,
        "freed_bytes": freed_bytes,
        "remaining_count": kept_count,
        "remaining_bytes": kept_bytes,
    }


def prune_agent_bridge_root(agent_bridge_dir: Path, clear_all: bool = False, dry_run: bool = False) -> dict[str, Any]:
    """Prune all standard Saved/AgentBridge temporary subdirectories without touching session.json."""
    specs = [
        ("Captures", DEFAULT_CAPTURES_MAX_FILES, DEFAULT_CAPTURES_MAX_BYTES, False),
        ("Logs", DEFAULT_LOGS_MAX_FILES, DEFAULT_LOGS_MAX_BYTES, False),
        ("Outputs", DEFAULT_OUTPUTS_MAX_FILES, DEFAULT_OUTPUTS_MAX_BYTES, False),
        ("Snapshots", DEFAULT_SNAPSHOTS_MAX_FILES, DEFAULT_SNAPSHOTS_MAX_BYTES, False),
        ("Reports", DEFAULT_REPORTS_MAX_DIRS, DEFAULT_REPORTS_MAX_BYTES, True),
    ]
    results: dict[str, Any] = {}
    total_removed = 0
    total_freed = 0
    total_remaining_bytes = 0

    for subdir, max_items, max_bytes, dirs_only in specs:
        target = agent_bridge_dir / subdir
        res = prune_directory(
            target,
            max_entries=0 if clear_all else max_items,
            max_bytes=0 if clear_all else max_bytes,
            directories_only=dirs_only,
            dry_run=dry_run,
        )
        results[subdir] = res
        total_removed += res["removed_count"]
        total_freed += res["freed_bytes"]
        total_remaining_bytes += res["remaining_bytes"]

    return {
        "ok": True,
        "data": {
            "root": str(agent_bridge_dir),
            "clear_all": clear_all,
            "dry_run": dry_run,
            "total_removed": total_removed,
            "total_freed_kb": round(total_freed / 1024.0, 1),
            "total_remaining_kb": round(total_remaining_bytes / 1024.0, 1),
            "buckets": results,
        },
        "warnings": [],
        "error": None,
    }

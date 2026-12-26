"""Offline UE 4.27 CLI operations: build, automation tests, and audit commandlet."""

from __future__ import annotations

import json
import os
import re
import subprocess
import time
from pathlib import Path
from typing import Any

from .bridge_client import BridgeClientError, EditorBridgeClient
from .retention import (
    DEFAULT_LOGS_MAX_BYTES,
    DEFAULT_LOGS_MAX_FILES,
    DEFAULT_REPORTS_MAX_BYTES,
    DEFAULT_REPORTS_MAX_DIRS,
    DEFAULT_SNAPSHOTS_MAX_BYTES,
    DEFAULT_SNAPSHOTS_MAX_FILES,
    prune_agent_bridge_root,
    prune_directory,
)
from .ue_discovery import (
    EngineInstallation,
    ProjectContext,
    find_ue427_root,
    is_pid_alive,
    is_ue4_editor_running,
    read_active_session,
    resolve_project,
)

ERROR_LINE_RE = re.compile(
    r"(?:^|\s)(?:fatal\s+)?error(?:\s+[A-Z]+\d+)?\s*:|unresolved external symbol|Build failed|PackagingResults:\s*Error|LogAutomationController:\s*Error",
    re.IGNORECASE,
)
WARNING_LINE_RE = re.compile(
    r"(?:^|\s)warning(?:\s+[A-Z]+\d+)?\s*:|LogAutomationController:\s*Warning",
    re.IGNORECASE,
)


def _extract_diagnostics(lines: list[str], max_errors: int = 35, max_warnings: int = 12) -> tuple[list[str], list[str], int, int]:
    errors: list[str] = []
    warnings: list[str] = []
    total_errors = 0
    total_warnings = 0
    seen_error_indices: set[int] = set()

    for idx, line in enumerate(lines):
        stripped = line.strip()
        if not stripped:
            continue
        if ERROR_LINE_RE.search(stripped):
            total_errors += 1
            if len(errors) < max_errors and idx not in seen_error_indices:
                seen_error_indices.add(idx)
                errors.append(stripped)
                if idx + 1 < len(lines):
                    nxt = lines[idx + 1].strip()
                    if nxt and not ERROR_LINE_RE.search(nxt) and len(nxt) <= 220 and "note:" in nxt.lower():
                        errors.append(f"  {nxt}")
        elif WARNING_LINE_RE.search(stripped):
            total_warnings += 1
            if len(warnings) < max_warnings:
                warnings.append(stripped)

    return errors, warnings, total_errors, total_warnings


def _resolve_env(
    project_arg: str | None = None,
    engine_root_arg: str | None = None,
) -> tuple[EngineInstallation | None, ProjectContext | None, str | None]:
    engine = find_ue427_root(engine_root_arg)
    project = resolve_project(project_arg)
    if engine is None:
        return None, project, "UE 4.27 installation not found. Set UE4_27_ROOT or pass engine_root."
    if project is None:
        return engine, None, "UE4 .uproject not found. Pass project_path or set UE427_PROJECT."
    return engine, project, None


def get_env_info(project_path: str | None = None, engine_root: str | None = None) -> dict[str, Any]:
    """Return compact environment, engine, project, and active editor bridge status."""
    engine = find_ue427_root(engine_root)
    project = resolve_project(project_path)
    session = read_active_session(project)
    plugin_mounted = bool(project and (project.project_dir / "Plugins" / "UE427AgentBridge" / "UE427AgentBridge.uplugin").is_file())
    return {
        "ok": True,
        "data": {
            "engine_found": engine is not None,
            "engine_root": str(engine.root) if engine else None,
            "engine_source": engine.source if engine else None,
            "project_found": project is not None,
            "uproject_path": str(project.uproject_path) if project else None,
            "editor_target": project.detect_editor_target() if project else None,
            "plugin_mounted": plugin_mounted,
            "ue4_editor_running": is_ue4_editor_running(),
            "bridge_session_active": session is not None,
            "bridge_session": {
                "port": session["port"],
                "pid": session.get("pid"),
                "project_name": session.get("project_name"),
                "started_at": session.get("started_at"),
            }
            if session
            else None,
        },
        "warnings": [],
        "error": None,
    }


def build_editor(
    project_path: str | None = None,
    engine_root: str | None = None,
    target: str | None = None,
    configuration: str = "Development",
    platform: str = "Win64",
    clean: bool = False,
    allow_while_editor_running: bool = False,
    timeout_sec: int = 600,
) -> dict[str, Any]:
    """Run headless Build.bat for the project's Editor target with compact diagnostic output."""
    engine, project, err = _resolve_env(project_path, engine_root)
    if err or engine is None or project is None:
        return {"ok": False, "data": None, "warnings": [], "error": {"code": "ENV_ERROR", "message": err}}

    if not allow_while_editor_running and is_ue4_editor_running():
        return {
            "ok": False,
            "data": {"ue4_editor_running": True},
            "warnings": [],
            "error": {
                "code": "EDITOR_RUNNING",
                "message": "UE4Editor.exe is running and may lock Editor DLLs. Close UE4Editor (or pass allow_while_editor_running=true if using Live Coding / different project).",
            },
        }

    resolved_target = target or project.detect_editor_target()
    log_dir = project.agent_bridge_dir / "Logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    log_path = log_dir / f"build_{time.strftime('%Y%m%d_%H%M%S')}.log"

    cmd = [
        str(engine.build_bat),
        resolved_target,
        platform,
        configuration,
        str(project.uproject_path),
        "-WaitMutex",
        "-FromMsBuild",
    ]
    if clean:
        cmd.append("-Clean")

    started = time.monotonic()
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(project.project_dir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_sec,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return {
            "ok": False,
            "data": {"target": resolved_target, "timeout_sec": timeout_sec},
            "warnings": [],
            "error": {"code": "BUILD_TIMEOUT", "message": f"Build timed out after {timeout_sec}s."},
        }

    duration = round(time.monotonic() - started, 2)
    combined = (proc.stdout or "") + ("\n" + proc.stderr if proc.stderr else "")
    log_path.write_text(combined, encoding="utf-8")
    prune_directory(log_dir, DEFAULT_LOGS_MAX_FILES, DEFAULT_LOGS_MAX_BYTES)
    lines = combined.splitlines()
    errors, warnings, total_errors, total_warnings = _extract_diagnostics(lines)

    ok = proc.returncode == 0
    data: dict[str, Any] = {
        "target": resolved_target,
        "platform": platform,
        "configuration": configuration,
        "exit_code": proc.returncode,
        "duration_sec": duration,
        "error_count": total_errors,
        "warning_count": total_warnings,
        "log_path": str(log_path),
    }
    if not ok:
        data["errors"] = errors if errors else [line.strip() for line in lines[-25:] if line.strip()]
    if warnings:
        data["warnings_sample"] = warnings

    return {
        "ok": ok,
        "data": data,
        "warnings": [],
        "error": None if ok else {"code": "BUILD_FAILED", "message": f"UBT exited with code {proc.returncode}."},
    }


def run_automation_tests(
    test_filter: str,
    project_path: str | None = None,
    engine_root: str | None = None,
    timeout_sec: int = 300,
) -> dict[str, Any]:
    """Run headless UE 4.27 Automation Tests via UE4Editor-Cmd.exe -NullRHI."""
    engine, project, err = _resolve_env(project_path, engine_root)
    if err or engine is None or project is None:
        return {"ok": False, "data": None, "warnings": [], "error": {"code": "ENV_ERROR", "message": err}}

    if not test_filter or not test_filter.strip():
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "INVALID_ARG", "message": "test_filter must be a non-empty test prefix or name."},
        }

    stamp = time.strftime("%Y%m%d_%H%M%S")
    report_dir = project.agent_bridge_dir / "Reports" / f"automation_{stamp}"
    log_dir = project.agent_bridge_dir / "Logs"
    report_dir.mkdir(parents=True, exist_ok=True)
    log_dir.mkdir(parents=True, exist_ok=True)
    log_path = log_dir / f"automation_{stamp}.log"

    cmd = [
        str(engine.editor_cmd),
        str(project.uproject_path),
        f"-ExecCmds=Automation RunTests {test_filter.strip()}; Quit",
        "-NullRHI",
        "-unattended",
        "-nop4",
        "-nosplash",
        "-NoSound",
        "-TestExit=Automation Test Queue Empty",
        f"-ReportExportPath={report_dir}",
        f"-ABSLog={log_path}",
    ]

    started = time.monotonic()
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(project.project_dir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_sec,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return {
            "ok": False,
            "data": {"test_filter": test_filter, "timeout_sec": timeout_sec, "log_path": str(log_path)},
            "warnings": [],
            "error": {"code": "TEST_TIMEOUT", "message": f"Automation run timed out after {timeout_sec}s."},
        }

    duration = round(time.monotonic() - started, 2)
    prune_directory(log_dir, DEFAULT_LOGS_MAX_FILES, DEFAULT_LOGS_MAX_BYTES)
    prune_directory(project.agent_bridge_dir / "Reports", DEFAULT_REPORTS_MAX_DIRS, DEFAULT_REPORTS_MAX_BYTES, directories_only=True)
    index_json = report_dir / "index.json"
    summary: dict[str, Any] = {
        "test_filter": test_filter,
        "exit_code": proc.returncode,
        "duration_sec": duration,
        "report_dir": str(report_dir),
        "log_path": str(log_path),
    }

    if index_json.is_file():
        try:
            report = json.loads(index_json.read_text(encoding="utf-8-sig"))
            tests = report.get("tests", [])
            failures = []
            for test in tests:
                if test.get("state") != "Success":
                    entries = [
                        e.get("event", {}).get("message", "")
                        for e in test.get("entries", [])
                        if e.get("event", {}).get("type") in ("Error", "Warning")
                    ]
                    failures.append(
                        {
                            "name": test.get("fullTestPath") or test.get("testDisplayName"),
                            "state": test.get("state"),
                            "messages": entries[:10],
                        }
                    )
            summary.update(
                {
                    "succeeded": report.get("succeeded", 0),
                    "succeeded_with_warnings": report.get("succeededWithWarnings", 0),
                    "failed": report.get("failed", 0),
                    "not_run": report.get("notRun", 0),
                    "total_duration": report.get("totalDuration", 0),
                    "failures": failures[:20],
                }
            )
            ok = proc.returncode == 0 and int(report.get("failed", 0)) == 0
            return {
                "ok": ok,
                "data": summary,
                "warnings": [],
                "error": None if ok else {"code": "TESTS_FAILED", "message": f"{report.get('failed', 0)} automation test(s) failed."},
            }
        except (OSError, ValueError):
            pass

    log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.is_file() else (proc.stdout + "\n" + proc.stderr)
    errors, warnings, total_errors, total_warnings = _extract_diagnostics(log_text.splitlines())
    summary["error_count"] = total_errors
    summary["warning_count"] = total_warnings
    if errors:
        summary["errors"] = errors
    ok = proc.returncode == 0 and total_errors == 0
    return {
        "ok": ok,
        "data": summary,
        "warnings": warnings,
        "error": None if ok else {"code": "TESTS_RUN_ERROR", "message": f"UE4Editor-Cmd exited with code {proc.returncode} (no index.json produced)."},
    }


def run_audit_commandlet(
    project_path: str | None = None,
    engine_root: str | None = None,
    mode: str = "snapshot",
    path_prefix: str = "/Game",
    class_filter: str | None = None,
    output_path: str | None = None,
    include_tangents: bool = False,
    timeout_sec: int = 300,
) -> dict[str, Any]:
    """Run offline AgentBridgeAuditCommandlet via UE4Editor-Cmd.exe -NullRHI."""
    engine, project, err = _resolve_env(project_path, engine_root)
    if err or engine is None or project is None:
        return {"ok": False, "data": None, "warnings": [], "error": {"code": "ENV_ERROR", "message": err}}

    stamp = time.strftime("%Y%m%d_%H%M%S")
    out_dir = project.agent_bridge_dir / "Snapshots"
    log_dir = project.agent_bridge_dir / "Logs"
    out_dir.mkdir(parents=True, exist_ok=True)
    log_dir.mkdir(parents=True, exist_ok=True)

    resolved_output = Path(output_path) if output_path else (out_dir / f"{mode}_{stamp}.json")
    summary_file = out_dir / f"{mode}_{stamp}.summary.json"
    log_path = log_dir / f"audit_{stamp}.log"

    cmd = [
        str(engine.editor_cmd),
        str(project.uproject_path),
        "-run=AgentBridgeAudit",
        f"-Mode={mode}",
        f"-PathPrefix={path_prefix}",
        f"-Output={resolved_output}",
        f"-SummaryOutput={summary_file}",
        "-NullRHI",
        "-unattended",
        "-nop4",
        "-nosplash",
        "-NoSound",
        f"-ABSLog={log_path}",
    ]
    if class_filter:
        cmd.append(f"-ClassFilter={class_filter}")
    if include_tangents:
        cmd.append("-IncludeTangents")

    started = time.monotonic()
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(project.project_dir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_sec,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return {
            "ok": False,
            "data": {"mode": mode, "timeout_sec": timeout_sec, "log_path": str(log_path)},
            "warnings": [],
            "error": {"code": "COMMANDLET_TIMEOUT", "message": f"Audit commandlet timed out after {timeout_sec}s."},
        }

    duration = round(time.monotonic() - started, 2)
    prune_directory(log_dir, DEFAULT_LOGS_MAX_FILES, DEFAULT_LOGS_MAX_BYTES)
    prune_directory(out_dir, DEFAULT_SNAPSHOTS_MAX_FILES, DEFAULT_SNAPSHOTS_MAX_BYTES)
    result_data: dict[str, Any] = {
        "mode": mode,
        "exit_code": proc.returncode,
        "duration_sec": duration,
        "output_path": str(resolved_output),
        "log_path": str(log_path),
    }
    if summary_file.is_file():
        try:
            result_data["summary"] = json.loads(summary_file.read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            pass

    ok = proc.returncode == 0
    if not ok:
        log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.is_file() else (proc.stdout + "\n" + proc.stderr)
        errors, _, _, _ = _extract_diagnostics(log_text.splitlines(), max_errors=20)
        result_data["errors"] = errors
    return {
        "ok": ok,
        "data": result_data,
        "warnings": [],
        "error": None if ok else {"code": "COMMANDLET_FAILED", "message": f"AgentBridgeAudit exited with code {proc.returncode}."},
    }


def prune_artifacts(
    project_path: str | None = None,
    clear_all: bool = False,
    dry_run: bool = False,
) -> dict[str, Any]:
    """Inspect or prune temporary files under <Project>/Saved/AgentBridge without touching session.json."""
    project = resolve_project(project_path)
    if project is None:
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "ENV_ERROR", "message": "UE4 .uproject not found. Pass project_path or set UE427_PROJECT."},
        }
    return prune_agent_bridge_root(project.agent_bridge_dir, clear_all=clear_all, dry_run=dry_run)


def launch_editor(
    project_path: str | None = None,
    engine_root: str | None = None,
    wait_ready_sec: int = 90,
) -> dict[str, Any]:
    """Launch UE4Editor.exe for the project and optionally wait until UE427AgentBridge session is live."""
    engine, project, err = _resolve_env(project_path, engine_root)
    if err or engine is None or project is None:
        return {"ok": False, "data": None, "warnings": [], "error": {"code": "ENV_ERROR", "message": err}}

    existing = read_active_session(project)
    if existing is not None:
        return {
            "ok": True,
            "data": {
                "already_running": True,
                "pid": existing.get("pid"),
                "port": existing.get("port"),
                "project_name": existing.get("project_name"),
            },
            "warnings": [],
            "error": None,
        }

    if not engine.editor_exe.is_file():
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "EDITOR_EXE_MISSING", "message": f"UE4Editor.exe not found at {engine.editor_exe}"},
        }

    creation_flags = 0
    if os.name == "nt":
        CREATE_BREAKAWAY_FROM_JOB = 0x01000000
        creation_flags = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB

    started = time.monotonic()
    try:
        proc = subprocess.Popen(
            [str(engine.editor_exe), str(project.uproject_path)],
            cwd=str(project.project_dir),
            creationflags=creation_flags,
            close_fds=True,
        )
    except OSError:
        fallback_flags = (subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP) if os.name == "nt" else 0
        proc = subprocess.Popen(
            [str(engine.editor_exe), str(project.uproject_path)],
            cwd=str(project.project_dir),
            creationflags=fallback_flags,
            close_fds=True,
        )

    if wait_ready_sec <= 0:
        return {
            "ok": True,
            "data": {"launched": True, "pid": proc.pid, "bridge_ready": False},
            "warnings": [],
            "error": None,
        }

    client = EditorBridgeClient(project, timeout_sec=3.0)
    deadline = time.monotonic() + wait_ready_sec
    while time.monotonic() < deadline:
        if not is_pid_alive(proc.pid):
            return {
                "ok": False,
                "data": {"pid": proc.pid, "duration_sec": round(time.monotonic() - started, 2)},
                "warnings": [],
                "error": {"code": "EDITOR_EXITED_EARLY", "message": "UE4Editor.exe exited before AgentBridge came online."},
            }
        session = read_active_session(project)
        if session is not None:
            try:
                health = client.health()
                if health.get("ok"):
                    return {
                        "ok": True,
                        "data": {
                            "launched": True,
                            "bridge_ready": True,
                            "pid": session.get("pid"),
                            "port": session.get("port"),
                            "project_name": session.get("project_name"),
                            "duration_sec": round(time.monotonic() - started, 2),
                        },
                        "warnings": [],
                        "error": None,
                    }
            except BridgeClientError:
                pass
        time.sleep(0.5)

    return {
        "ok": False,
        "data": {"launched": True, "pid": proc.pid, "bridge_ready": False, "duration_sec": round(time.monotonic() - started, 2)},
        "warnings": [],
        "error": {"code": "LAUNCH_TIMEOUT", "message": f"UE4Editor launched (pid={proc.pid}), but AgentBridge did not respond within {wait_ready_sec}s."},
    }


def safe_restart_editor(
    project_path: str | None = None,
    engine_root: str | None = None,
    build: bool = True,
    regenerate_project_files: bool = False,
    force_discard_dirty: bool = False,
    wait_ready_sec: int = 90,
) -> dict[str, Any]:
    """Safely close editor (refusing if dirty packages exist unless forced), optionally build, and relaunch."""
    engine, project, err = _resolve_env(project_path, engine_root)
    if err or engine is None or project is None:
        return {"ok": False, "data": None, "warnings": [], "error": {"code": "ENV_ERROR", "message": err}}

    session = read_active_session(project)
    closed_pid: int | None = None
    if session is not None:
        client = EditorBridgeClient(project, timeout_sec=10.0)
        if not force_discard_dirty:
            try:
                dirty_resp = client.call_tool("editor.get_dirty_state", {})
                dirty_data = dirty_resp.get("data") or {}
                if dirty_resp.get("ok") and dirty_data.get("has_dirty_packages"):
                    return {
                        "ok": False,
                        "data": dirty_data,
                        "warnings": [],
                        "error": {
                            "code": "DIRTY_PACKAGES",
                            "message": "Refusing restart: editor has unsaved dirty maps/assets. Save first or pass force_discard_dirty=true.",
                        },
                    }
            except BridgeClientError as exc:
                return {"ok": False, "data": None, "warnings": [], "error": {"code": exc.code, "message": exc.message}}

        closed_pid = int(session.get("pid", 0) or 0)
        try:
            shut = client.call_tool("editor.request_shutdown", {"force": force_discard_dirty})
            if not shut.get("ok"):
                return shut
        except BridgeClientError as exc:
            return {"ok": False, "data": None, "warnings": [], "error": {"code": exc.code, "message": exc.message}}

        exit_deadline = time.monotonic() + 25.0
        while time.monotonic() < exit_deadline:
            if (closed_pid <= 0 or not is_pid_alive(closed_pid)) and not is_ue4_editor_running():
                break
            time.sleep(0.4)
        if (closed_pid > 0 and is_pid_alive(closed_pid)) or is_ue4_editor_running():
            return {
                "ok": False,
                "data": {"pid": closed_pid},
                "warnings": [],
                "error": {"code": "SHUTDOWN_TIMEOUT", "message": "UE4Editor.exe did not exit within 25s (maybe waiting on an unsaved dialog)."},
            }
    elif is_ue4_editor_running():
        return {
            "ok": False,
            "data": {"ue4_editor_running": True},
            "warnings": [],
            "error": {
                "code": "UNMANAGED_EDITOR_RUNNING",
                "message": "An UE4Editor.exe process is running without an active AgentBridge session for this project; close it manually first.",
            },
        }

    regen_summary: dict[str, Any] | None = None
    if regenerate_project_files:
        regen_res = generate_project_files(project_path=str(project.uproject_path), engine_root=str(engine.root))
        if not regen_res.get("ok"):
            return regen_res
        regen_summary = regen_res.get("data")

    build_summary: dict[str, Any] | None = None
    if build:
        build_res = build_editor(project_path=str(project.uproject_path), engine_root=str(engine.root))
        if not build_res.get("ok"):
            return build_res
        build_summary = build_res.get("data")

    launch_res = launch_editor(project_path=str(project.uproject_path), engine_root=str(engine.root), wait_ready_sec=wait_ready_sec)
    if not launch_res.get("ok"):
        return launch_res

    return {
        "ok": True,
        "data": {
            "closed_pid": closed_pid,
            "project_files": regen_summary,
            "build": build_summary,
            "launch": launch_res.get("data"),
        },
        "warnings": [],
        "error": None,
    }


def generate_project_files(
    project_path: str | None = None,
    engine_root: str | None = None,
    timeout_sec: int = 180,
) -> dict[str, Any]:
    """Run UnrealBuildTool -projectfiles to refresh .sln and .vcxproj after adding/removing C++ files."""
    engine, project, err = _resolve_env(project_path, engine_root)
    if err or engine is None or project is None:
        return {"ok": False, "data": None, "warnings": [], "error": {"code": "ENV_ERROR", "message": err}}

    if not engine.ubt_exe.is_file():
        return {
            "ok": False,
            "data": None,
            "warnings": [],
            "error": {"code": "UBT_MISSING", "message": f"UnrealBuildTool.exe not found at {engine.ubt_exe}"},
        }

    log_dir = project.agent_bridge_dir / "Logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    log_path = log_dir / f"genproj_{time.strftime('%Y%m%d_%H%M%S')}.log"

    cmd = [
        str(engine.ubt_exe),
        "-projectfiles",
        f"-project={project.uproject_path}",
        "-game",
        "-rocket",
        "-progress",
    ]
    started = time.monotonic()
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(project.project_dir),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout_sec,
            check=False,
        )
    except subprocess.TimeoutExpired:
        return {
            "ok": False,
            "data": {"timeout_sec": timeout_sec},
            "warnings": [],
            "error": {"code": "GENPROJ_TIMEOUT", "message": f"GenerateProjectFiles timed out after {timeout_sec}s."},
        }

    duration = round(time.monotonic() - started, 2)
    combined = (proc.stdout or "") + ("\n" + proc.stderr if proc.stderr else "")
    log_path.write_text(combined, encoding="utf-8")
    prune_directory(log_dir, DEFAULT_LOGS_MAX_FILES, DEFAULT_LOGS_MAX_BYTES)
    errors, warnings, total_errors, total_warnings = _extract_diagnostics(combined.splitlines())

    ok = proc.returncode == 0
    data: dict[str, Any] = {
        "uproject_path": str(project.uproject_path),
        "exit_code": proc.returncode,
        "duration_sec": duration,
        "error_count": total_errors,
        "warning_count": total_warnings,
        "log_path": str(log_path),
    }
    if not ok:
        data["errors"] = errors if errors else [line.strip() for line in combined.splitlines()[-20:] if line.strip()]
    return {
        "ok": ok,
        "data": data,
        "warnings": warnings,
        "error": None if ok else {"code": "GENPROJ_FAILED", "message": f"UnrealBuildTool -projectfiles exited with code {proc.returncode}."},
    }

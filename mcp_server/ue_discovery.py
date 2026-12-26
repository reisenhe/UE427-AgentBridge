"""UE 4.27 engine, project, and active Editor Bridge session discovery."""

from __future__ import annotations

import ctypes
import json
import os
import subprocess
from dataclasses import dataclass
from pathlib import Path
from typing import Any


@dataclass(frozen=True)
class EngineInstallation:
    root: Path
    source: str

    @property
    def build_bat(self) -> Path:
        return self.root / "Engine" / "Build" / "BatchFiles" / "Build.bat"

    @property
    def editor_cmd(self) -> Path:
        return self.root / "Engine" / "Binaries" / "Win64" / "UE4Editor-Cmd.exe"

    @property
    def editor_exe(self) -> Path:
        return self.root / "Engine" / "Binaries" / "Win64" / "UE4Editor.exe"

    @property
    def run_uat(self) -> Path:
        return self.root / "Engine" / "Build" / "BatchFiles" / "RunUAT.bat"

    @property
    def ubt_exe(self) -> Path:
        return self.root / "Engine" / "Binaries" / "DotNET" / "UnrealBuildTool.exe"


@dataclass(frozen=True)
class ProjectContext:
    uproject_path: Path

    @property
    def project_dir(self) -> Path:
        return self.uproject_path.parent

    @property
    def project_name(self) -> str:
        return self.uproject_path.stem

    @property
    def session_file(self) -> Path:
        return self.project_dir / "Saved" / "AgentBridge" / "session.json"

    @property
    def agent_bridge_dir(self) -> Path:
        return self.project_dir / "Saved" / "AgentBridge"

    def detect_editor_target(self) -> str:
        source_dir = self.project_dir / "Source"
        if source_dir.is_dir():
            for candidate in sorted(source_dir.glob("*Editor.Target.cs")):
                return candidate.name[: -len(".Target.cs")]
        return f"{self.project_name}Editor"


def _is_valid_ue4_root(path: Path) -> bool:
    return (path / "Engine" / "Build" / "BatchFiles" / "Build.bat").is_file()


def find_ue427_root(explicit_root: str | None = None) -> EngineInstallation | None:
    """Locate UE 4.27 installation directory using explicit path, env vars, or Launcher manifest."""
    candidates: list[tuple[Path, str]] = []
    if explicit_root:
        candidates.append((Path(explicit_root), "explicit_arg"))
    for env_key in ("UE4_27_ROOT", "UE427_ROOT", "UE_ROOT"):
        env_val = os.environ.get(env_key)
        if env_val:
            candidates.append((Path(env_val), f"env:{env_key}"))

    for path, src in candidates:
        if _is_valid_ue4_root(path):
            return EngineInstallation(root=path.resolve(), source=src)

    manifest = Path(r"C:\ProgramData\Epic\UnrealEngineLauncher\LauncherInstalled.dat")
    if manifest.is_file():
        try:
            data = json.loads(manifest.read_text(encoding="utf-8-sig"))
            for item in data.get("InstallationList", []):
                app_name = str(item.get("AppName", ""))
                artifact_id = str(item.get("ArtifactId", ""))
                loc = item.get("InstallLocation")
                if not loc:
                    continue
                if app_name == "UE_4.27" or artifact_id == "UE_4.27" or "4.27" in app_name:
                    p = Path(loc)
                    if _is_valid_ue4_root(p):
                        return EngineInstallation(root=p.resolve(), source="epic_launcher_manifest")
        except (OSError, ValueError):
            pass

    for fallback in (
        Path(r"C:\Program Files\Epic Games\UE_4.27"),
        Path(r"D:\Program Files\Epic Games\UE_4.27"),
        Path(r"E:\Epic Games\UE_4.27"),
        Path(r"E:\Epic App\UE_4.27"),
    ):
        if _is_valid_ue4_root(fallback):
            return EngineInstallation(root=fallback.resolve(), source="common_path")

    return None


def resolve_project(explicit_project: str | None = None, cwd: Path | None = None) -> ProjectContext | None:
    """Resolve a .uproject file from explicit path, env var, or searching upward/children."""
    raw = explicit_project or os.environ.get("UE427_PROJECT")
    if raw:
        p = Path(raw).expanduser().resolve()
        if p.is_file() and p.suffix.lower() == ".uproject":
            return ProjectContext(uproject_path=p)
        if p.is_dir():
            matches = sorted(p.glob("*.uproject"))
            if len(matches) == 1:
                return ProjectContext(uproject_path=matches[0].resolve())

    base = (cwd or Path.cwd()).resolve()
    for directory in (base, *base.parents):
        matches = sorted(directory.glob("*.uproject"))
        if len(matches) == 1:
            return ProjectContext(uproject_path=matches[0].resolve())
    return None


def is_pid_alive(pid: int) -> bool:
    """Check whether a Windows or POSIX PID is currently running."""
    if pid <= 0:
        return False
    if os.name == "nt":
        PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
        STILL_ACTIVE = 259
        handle = ctypes.windll.kernel32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, pid)
        if not handle:
            return False
        try:
            exit_code = ctypes.c_ulong()
            if ctypes.windll.kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code)):
                return exit_code.value == STILL_ACTIVE
            return True
        finally:
            ctypes.windll.kernel32.CloseHandle(handle)
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


def is_ue4_editor_running() -> bool:
    """Best-effort check whether UE4Editor.exe is currently running on Windows."""
    if os.name != "nt":
        return False
    try:
        proc = subprocess.run(
            ["tasklist", "/FI", "IMAGENAME eq UE4Editor.exe", "/FO", "CSV", "/NH"],
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
        return "UE4Editor.exe" in proc.stdout
    except (OSError, subprocess.SubprocessError):
        return False


def read_active_session(project: ProjectContext | None) -> dict[str, Any] | None:
    """Read and validate Saved/AgentBridge/session.json if the owning Editor PID is alive."""
    if project is None or not project.session_file.is_file():
        return None
    try:
        data = json.loads(project.session_file.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError):
        return None
    pid = int(data.get("pid", 0) or 0)
    if pid > 0 and not is_pid_alive(pid):
        return None
    if not data.get("port") or not data.get("token"):
        return None
    return data

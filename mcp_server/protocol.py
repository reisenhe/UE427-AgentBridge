"""Zero-dependency JSON-RPC 2.0 MCP Stdio server for UE427-AgentBridge."""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path
from typing import Any, TextIO

from . import MCP_PROTOCOL_VERSION, __version__
from .bridge_client import BridgeClientError, EditorBridgeClient
from .media_composer import compose_before_after_image, encode_frames_to_mp4
from .output_guard import apply_output_guard
from .visual_audit import VISUAL_PRESETS, analyze_frame
from .ue_cli import (
    build_editor,
    generate_project_files,
    get_env_info,
    launch_editor,
    prune_artifacts,
    run_audit_commandlet,
    run_automation_tests,
    safe_restart_editor,
)
from .ue_discovery import ProjectContext, resolve_project


def to_mcp_tool_name(bridge_name: str) -> str:
    """Map dot-separated bridge name (e.g. asset.inspect) to MCP-safe identifier (ue_asset_inspect)."""
    safe = re.sub(r"[^a-zA-Z0-9_-]+", "_", bridge_name).strip("_")
    return safe if safe.startswith("ue_") else f"ue_{safe}"


OFFLINE_TOOLS: list[dict[str, Any]] = [
    {
        "name": "ue_cli_env_info",
        "description": "Inspect local UE 4.27 path, project info, plugin mount state, and active editor bridge session.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "project_path": {"type": "string", "description": "Optional .uproject path override."},
                "engine_root": {"type": "string", "description": "Optional UE 4.27 root directory override."},
            },
        },
    },
    {
        "name": "ue_cli_build_editor",
        "description": "Compile the UE 4.27 Editor target via Build.bat. Returns compact diagnostics and full log path.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "project_path": {"type": "string", "description": "Optional .uproject path override."},
                "target": {"type": "string", "description": "Optional Editor target name override."},
                "configuration": {"type": "string", "default": "Development"},
                "platform": {"type": "string", "default": "Win64"},
                "clean": {"type": "boolean", "default": False},
                "allow_while_editor_running": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "name": "ue_cli_run_automation_tests",
        "description": "Run headless UE 4.27 Automation Tests (-NullRHI) matching test_filter and return compact pass/fail summary.",
        "inputSchema": {
            "type": "object",
            "required": ["test_filter"],
            "properties": {
                "test_filter": {"type": "string", "description": "Automation test name or prefix (e.g. THFPS)."},
                "project_path": {"type": "string"},
                "timeout_sec": {"type": "integer", "default": 300},
            },
        },
    },
    {
        "name": "ue_cli_run_audit_commandlet",
        "description": "Run offline AgentBridgeAudit commandlet (-NullRHI) to list assets or export JSON snapshots to disk.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "mode": {"type": "string", "enum": ["snapshot", "list"], "default": "snapshot"},
                "path_prefix": {"type": "string", "default": "/Game"},
                "class_filter": {"type": "string"},
                "output_path": {"type": "string"},
                "include_tangents": {"type": "boolean", "default": False},
                "project_path": {"type": "string"},
            },
        },
    },
    {
        "name": "ue_cli_generate_project_files",
        "description": "Refresh Visual Studio .sln/.vcxproj files via UnrealBuildTool -projectfiles after adding/removing C++ files or editing Build.cs.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "project_path": {"type": "string"},
            },
        },
    },
    {
        "name": "ue_cli_launch_editor",
        "description": "Launch UE4Editor.exe for this project and wait until UE427AgentBridge is online and ready.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "project_path": {"type": "string"},
                "wait_ready_sec": {"type": "integer", "default": 90},
            },
        },
    },
    {
        "name": "ue_cli_safe_restart_editor",
        "description": "Gracefully close UE4Editor (refusing if unsaved dirty maps/assets exist unless forced), optionally regenerate VS project files and build Editor target, then relaunch until Bridge reconnects.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "project_path": {"type": "string"},
                "build": {"type": "boolean", "default": True},
                "regenerate_project_files": {"type": "boolean", "default": False},
                "force_discard_dirty": {"type": "boolean", "default": False},
                "wait_ready_sec": {"type": "integer", "default": 90},
            },
        },
    },
    {
        "name": "ue_e2e_run_preview",
        "description": "Run a deterministic PIE action/camera preview, wait for completion, optionally encode MP4 video, and return compact motion telemetry + timestamped contact sheet path.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "duration_sec": {"type": "number", "default": 1.5, "minimum": 0.2, "maximum": 15},
                "look_at_actor": {"type": "string", "description": "Optional actor label/name/tag to aim at when PIE starts."},
                "actions": {
                    "type": "array",
                    "description": "Scheduled actions: {at, type: key_down|key_up|key_tap|look_at|look_delta|console, key/actor/yaw/pitch/command, hold_sec}.",
                    "items": {"type": "object"},
                },
                "capture_fps": {"type": "number", "default": 6},
                "max_sheet_frames": {"type": "integer", "default": 12},
                "export_video": {"type": "boolean", "default": False, "description": "Also encode a short MP4 video (requires opencv-python)."},
                "include_telemetry": {"type": "boolean", "default": True, "description": "Include raw 40Hz telemetry rows in addition to summary stats."},
                "auto_stop_pie": {"type": "boolean", "default": True},
                "format": {"type": "string", "enum": ["jpeg", "png"], "default": "jpeg"},
                "quality": {"type": "integer", "default": 85},
                "filename_prefix": {"type": "string", "default": "preview"},
            },
        },
    },
    {
        "name": "ue_media_compare_images",
        "description": "Stack two screenshots or contact sheets vertically with BEFORE/AFTER banners for direct visual diff.",
        "inputSchema": {
            "type": "object",
            "required": ["before_path", "after_path"],
            "properties": {
                "before_path": {"type": "string"},
                "after_path": {"type": "string"},
                "before_label": {"type": "string", "default": "BEFORE"},
                "after_label": {"type": "string", "default": "AFTER"},
                "output_path": {"type": "string"},
            },
        },
    },
    {
        "name": "ue_media_analyze_frame",
        "description": "Run style-agnostic photometric visual comfort & readability analysis on a screenshot (luminance percentiles, clipping, saturation budget, spatial contrast) and optionally render a 2x2 diagnostic plate (Original/Greyscale/ValueBands/PopIsolation).",
        "inputSchema": {
            "type": "object",
            "required": ["image_path"],
            "properties": {
                "image_path": {"type": "string", "description": "Absolute path to screenshot (JPG/PNG)."},
                "preset": {
                    "type": "string",
                    "enum": list(VISUAL_PRESETS.keys()),
                    "default": "balanced_midkey",
                    "description": "Lighting/gameplay condition preset (style-agnostic).",
                },
                "save_plate": {"type": "boolean", "default": True, "description": "Render 2x2 diagnostic plate image next to source (or at plate_output_path)."},
                "plate_output_path": {"type": "string", "description": "Optional explicit output path for 2x2 diagnostic plate."},
                "thresholds": {"type": "object", "description": "Optional numeric threshold overrides for preset rules."},
                "crop_letterbox": {"type": "boolean", "default": True, "description": "Auto-crop cinematic top/bottom black bars before measuring."},
            },
        },
    },
    {
        "name": "ue_cli_prune_artifacts",
        "description": "Inspect disk usage or prune temporary files in Saved/AgentBridge (Captures, Logs, Outputs, Snapshots, Reports) without touching session.json.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "clear_all": {"type": "boolean", "default": False},
                "dry_run": {"type": "boolean", "default": False},
                "project_path": {"type": "string"},
            },
        },
    },
    {
        "name": "ue_bridge_call",
        "description": "Invoke any live UE427AgentBridge tool by its native bridge name (including dynamic project extensions).",
        "inputSchema": {
            "type": "object",
            "required": ["tool_name"],
            "properties": {
                "tool_name": {"type": "string", "description": "Native bridge tool name (e.g. asset.inspect or thfps.sync_lab)."},
                "arguments": {"type": "object", "default": {}},
            },
        },
    },
]

# Static fallback schemas for built-in online tools so MCP clients can see them even before UE4Editor launches.
STATIC_ONLINE_TOOLS: list[dict[str, Any]] = [
    {
        "bridge_name": "bridge.get_status",
        "description": "Get active UE 4.27 editor status, current map, PIE state, and registered bridge tools.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "bridge_name": "asset.list",
        "description": "List assets under a /Game path prefix with pagination and compact entries.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path_prefix": {"type": "string", "default": "/Game"},
                "class_filter": {"type": "string"},
                "name_contains": {"type": "string"},
                "limit": {"type": "integer", "default": 50, "maximum": 200},
                "offset": {"type": "integer", "default": 0},
            },
        },
    },
    {
        "bridge_name": "asset.get_dependencies",
        "description": "Query asset dependencies and referencers via UE4 AssetRegistry.",
        "inputSchema": {
            "type": "object",
            "required": ["asset_path"],
            "properties": {
                "asset_path": {"type": "string"},
                "include_referencers": {"type": "boolean", "default": True},
                "limit": {"type": "integer", "default": 100},
            },
        },
    },
    {
        "bridge_name": "asset.inspect",
        "description": "Inspect UDataAsset, UDataTable, Blueprint CDO/sub-components, or MaterialInstance properties via reflection with optional component and field projection.",
        "inputSchema": {
            "type": "object",
            "required": ["asset_path"],
            "properties": {
                "asset_path": {"type": "string"},
                "component": {"type": "string", "description": "Optional sub-component name on a Blueprint/Actor class (native or SCS)."},
                "fields": {"type": "array", "items": {"type": "string"}, "description": "Optional whitelist of property names to return."},
                "exclude_defaults": {"type": "boolean", "default": False},
                "include_tangents": {"type": "boolean", "default": False, "description": "Expand FRuntimeFloatCurve tangent/interp metadata."},
            },
        },
    },
    {
        "bridge_name": "asset.create_blueprint",
        "description": "Create a shallow Blueprint subclass of a C++ or Blueprint parent_class (supports Ctrl+Z; save=false by default).",
        "inputSchema": {
            "type": "object",
            "required": ["parent_class", "asset_path"],
            "properties": {
                "parent_class": {"type": "string"},
                "asset_path": {"type": "string"},
                "properties": {"type": "object", "default": {}},
                "save": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "blueprint.add_component",
        "description": "Add a UActorComponent to a Blueprint's SCS tree, optionally attach to parent_component, patch properties, and compile.",
        "inputSchema": {
            "type": "object",
            "required": ["asset_path", "component_class", "component_name"],
            "properties": {
                "asset_path": {"type": "string"},
                "component_class": {"type": "string"},
                "component_name": {"type": "string"},
                "parent_component": {"type": "string"},
                "properties": {"type": "object", "default": {}},
                "compile": {"type": "boolean", "default": True},
                "save": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "asset.compile_blueprint",
        "description": "Explicitly compile a Blueprint asset and return structured error/warning diagnostics.",
        "inputSchema": {
            "type": "object",
            "required": ["asset_path"],
            "properties": {"asset_path": {"type": "string"}},
        },
    },
    {
        "bridge_name": "asset.create_data_asset",
        "description": "Create a new UDataAsset of the given class with optional initial property patch (supports Ctrl+Z; save=false by default).",
        "inputSchema": {
            "type": "object",
            "required": ["class_path", "asset_path"],
            "properties": {
                "class_path": {"type": "string"},
                "asset_path": {"type": "string"},
                "properties": {"type": "object", "default": {}},
                "save": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "asset.create_material_instance",
        "description": "Create or update a UMaterialInstanceConstant from parent_material with scalar/vector/texture parameters (supports Ctrl+Z; save=false by default).",
        "inputSchema": {
            "type": "object",
            "required": ["parent_material", "asset_path"],
            "properties": {
                "parent_material": {"type": "string"},
                "asset_path": {"type": "string"},
                "scalar_parameters": {"type": "object"},
                "vector_parameters": {"type": "object"},
                "texture_parameters": {"type": "object"},
                "reuse_if_exists": {"type": "boolean", "default": False},
                "save": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "asset.patch_properties",
        "description": "Patch selected properties (including Blueprint sub-components, FRuntimeFloatCurve keys, DataTable rows, and MIC parameters) with FScopedTransaction.",
        "inputSchema": {
            "type": "object",
            "required": ["asset_path", "properties"],
            "properties": {
                "asset_path": {"type": "string"},
                "component": {"type": "string", "description": "Optional sub-component name to patch on a Blueprint/Actor class."},
                "properties": {"type": "object"},
                "compile_blueprint": {"type": "boolean", "default": True},
                "save": {"type": "boolean", "default": False},
                "transaction_label": {"type": "string"},
            },
        },
    },
    {
        "bridge_name": "asset.save",
        "description": "Explicitly save specified packages or all dirty project packages to disk.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "asset_paths": {"type": "array", "items": {"type": "string"}},
                "save_all_dirty": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "asset.export_snapshot",
        "description": "Export data assets (DA_*/DT_*) under a path prefix to a deterministic, Git-diffable JSON snapshot file on disk.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path_prefix": {"type": "string", "default": "/Game"},
                "class_filter": {"type": "string"},
                "output_path": {"type": "string"},
                "include_tangents": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "level.list_actors",
        "description": "List actors in the active editor world with compact fields, filters, and pagination.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "class_filter": {"type": "string"},
                "tag": {"type": "string"},
                "name_contains": {"type": "string"},
                "selected_only": {"type": "boolean", "default": False},
                "include_bounds": {"type": "boolean", "default": False},
                "include_rotation_scale": {"type": "boolean", "default": False},
                "limit": {"type": "integer", "default": 50, "maximum": 200},
                "offset": {"type": "integer", "default": 0},
            },
        },
    },
    {
        "bridge_name": "level.inspect_actor",
        "description": "Inspect a uniquely matched level actor's transform, component list, and reflected properties (or a specific sub-component).",
        "inputSchema": {
            "type": "object",
            "required": ["actor_identifier"],
            "properties": {
                "actor_identifier": {"type": "string"},
                "component": {"type": "string"},
                "fields": {"type": "array", "items": {"type": "string"}},
                "exclude_defaults": {"type": "boolean", "default": True},
            },
        },
    },
    {
        "bridge_name": "level.spawn_actor",
        "description": "Spawn an actor in the active editor world inside an undoable FScopedTransaction.",
        "inputSchema": {
            "type": "object",
            "required": ["class_path"],
            "properties": {
                "class_path": {"type": "string"},
                "label": {"type": "string"},
                "location": {"type": "array", "items": {"type": "number"}},
                "rotation": {"type": "array", "items": {"type": "number"}},
                "scale": {"type": "array", "items": {"type": "number"}},
                "tags": {"type": "array", "items": {"type": "string"}},
                "properties": {"type": "object"},
                "component": {"type": "string"},
                "component_properties": {"type": "object"},
            },
        },
    },
    {
        "bridge_name": "level.delete_actor",
        "description": "Delete one or more uniquely matched actors in the active editor world inside an undoable FScopedTransaction.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "actor_identifier": {"type": "string"},
                "actor_identifiers": {"type": "array", "items": {"type": "string"}},
                "ignore_missing": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "level.patch_actor",
        "description": "Modify Transform, tags, label, or reflected properties on an actor (or its sub-component) by label, name, or tag inside an undoable transaction.",
        "inputSchema": {
            "type": "object",
            "required": ["actor_identifier"],
            "properties": {
                "actor_identifier": {"type": "string", "description": "Actor label, internal name, or tag match."},
                "component": {"type": "string", "description": "Optional sub-component name to patch."},
                "location": {"type": "array", "items": {"type": "number"}},
                "rotation": {"type": "array", "items": {"type": "number"}},
                "scale": {"type": "array", "items": {"type": "number"}},
                "label": {"type": "string"},
                "add_tags": {"type": "array", "items": {"type": "string"}},
                "remove_tags": {"type": "array", "items": {"type": "string"}},
                "properties": {"type": "object"},
            },
        },
    },
    {
        "bridge_name": "viewport.get_camera",
        "description": "Get active viewport camera location, rotation, FOV, view mode, and viewport dimensions.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "bridge_name": "viewport.capture",
        "description": "Capture the active editor or PIE viewport to disk (JPEG default for compact size; PNG for lossless). Supports multi-ViewMode comparison and auto-retention pruning.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "view_modes": {
                    "type": "array",
                    "items": {"type": "string", "enum": ["Lit", "Unlit", "BaseColor", "Wireframe", "LightingOnly", "ShaderComplexity"]},
                    "description": "Optional list of view modes to capture sequentially.",
                },
                "format": {"type": "string", "enum": ["jpeg", "png"], "default": "jpeg"},
                "quality": {"type": "integer", "default": 85, "minimum": 1, "maximum": 100},
                "camera_location": {"type": "array", "items": {"type": "number"}},
                "camera_rotation": {"type": "array", "items": {"type": "number"}},
                "restore_camera": {"type": "boolean", "default": False},
                "filename_prefix": {"type": "string", "default": "viewport"},
                "include_visible_actors": {"type": "boolean", "default": False},
            },
        },
    },
    {
        "bridge_name": "viewport.orbit_capture",
        "description": "Orbit the editor camera around target_actor or center and save a labeled multi-angle contact sheet image, restoring camera afterward.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "target_actor": {"type": "string"},
                "center": {"type": "array", "items": {"type": "number"}},
                "radius": {"type": "number"},
                "pitch_deg": {"type": "number", "default": -20},
                "count": {"type": "integer", "default": 6, "minimum": 2, "maximum": 8},
                "angles_deg": {"type": "array", "items": {"type": "number"}},
                "view_mode": {"type": "string", "default": "Lit"},
                "format": {"type": "string", "enum": ["jpeg", "png"], "default": "jpeg"},
                "quality": {"type": "integer", "default": 85},
                "filename_prefix": {"type": "string"},
            },
        },
    },
    {
        "bridge_name": "editor.get_dirty_state",
        "description": "List unsaved dirty maps and content assets in the active UE 4.27 editor.",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "bridge_name": "runtime.pie_control",
        "description": "Query, start, or stop Play In Editor (PIE).",
        "inputSchema": {
            "type": "object",
            "required": ["action"],
            "properties": {
                "action": {"type": "string", "enum": ["status", "start", "stop"]},
            },
        },
    },
    {
        "bridge_name": "runtime.exec_console",
        "description": "Execute a console command in the active editor or PIE world (guarded against destructive commands).",
        "inputSchema": {
            "type": "object",
            "required": ["command"],
            "properties": {
                "command": {"type": "string"},
                "target_world": {"type": "string", "enum": ["auto", "editor", "pie"], "default": "auto"},
            },
        },
    },
    {
        "bridge_name": "runtime.live_coding_compile",
        "description": "Trigger in-editor Live Coding hot compile for .cpp edits (if Live Coding is enabled in editor).",
        "inputSchema": {"type": "object", "properties": {}},
    },
    {
        "bridge_name": "runtime.read_log",
        "description": "Read recent UE4 Output Log entries with category, verbosity, and keyword filters.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "limit": {"type": "integer", "default": 80, "maximum": 300},
                "category": {"type": "string"},
                "min_verbosity": {"type": "string", "enum": ["VeryVerbose", "Verbose", "Log", "Display", "Warning", "Error"], "default": "Log"},
                "contains": {"type": "string"},
            },
        },
    },
]


class UE427McpServer:
    """MCP server routing offline CLI tools locally and online tools to UE427AgentBridge."""

    def __init__(self, project_path: str | None = None, engine_root: str | None = None) -> None:
        self.project_path = project_path
        self.engine_root = engine_root
        self.project: ProjectContext | None = resolve_project(project_path)
        self.client = EditorBridgeClient(self.project)
        self._mcp_to_bridge: dict[str, str] = {}
        self._rebuild_static_map()

    def _rebuild_static_map(self) -> None:
        self._mcp_to_bridge = {to_mcp_tool_name(item["bridge_name"]): item["bridge_name"] for item in STATIC_ONLINE_TOOLS}

    def list_tools(self) -> list[dict[str, Any]]:
        tools: list[dict[str, Any]] = list(OFFLINE_TOOLS)
        seen_names = {t["name"] for t in tools}

        dynamic_tools: list[dict[str, Any]] = []
        try:
            caps = self.client.fetch_capabilities()
            if caps.get("ok") and isinstance(caps.get("data"), dict):
                for entry in caps["data"].get("tools", []):
                    bridge_name = entry.get("name")
                    if not bridge_name:
                        continue
                    mcp_name = to_mcp_tool_name(bridge_name)
                    self._mcp_to_bridge[mcp_name] = bridge_name
                    if mcp_name not in seen_names:
                        seen_names.add(mcp_name)
                        dynamic_tools.append(
                            {
                                "name": mcp_name,
                                "description": entry.get("description", f"UE427AgentBridge tool {bridge_name}"),
                                "inputSchema": entry.get("inputSchema") or {"type": "object", "properties": {}},
                            }
                        )
        except BridgeClientError:
            pass

        if dynamic_tools:
            tools.extend(dynamic_tools)
        else:
            for item in STATIC_ONLINE_TOOLS:
                mcp_name = to_mcp_tool_name(item["bridge_name"])
                self._mcp_to_bridge[mcp_name] = item["bridge_name"]
                if mcp_name not in seen_names:
                    seen_names.add(mcp_name)
                    tools.append(
                        {
                            "name": mcp_name,
                            "description": item["description"],
                            "inputSchema": item["inputSchema"],
                        }
                    )
        return tools

    def execute_tool(self, name: str, arguments: dict[str, Any] | None = None) -> tuple[dict[str, Any], bool]:
        args = arguments or {}
        proj_arg = args.get("project_path") or self.project_path
        eng_arg = args.get("engine_root") or self.engine_root

        if name == "ue_cli_env_info":
            res = get_env_info(project_path=proj_arg, engine_root=eng_arg)
            return res, not res.get("ok", False)
        if name == "ue_cli_build_editor":
            res = build_editor(
                project_path=proj_arg,
                engine_root=eng_arg,
                target=args.get("target"),
                configuration=args.get("configuration", "Development"),
                platform=args.get("platform", "Win64"),
                clean=bool(args.get("clean", False)),
                allow_while_editor_running=bool(args.get("allow_while_editor_running", False)),
            )
            return res, not res.get("ok", False)
        if name == "ue_cli_run_automation_tests":
            res = run_automation_tests(
                test_filter=str(args.get("test_filter", "")),
                project_path=proj_arg,
                engine_root=eng_arg,
                timeout_sec=int(args.get("timeout_sec", 300)),
            )
            return res, not res.get("ok", False)
        if name == "ue_cli_run_audit_commandlet":
            res = run_audit_commandlet(
                project_path=proj_arg,
                engine_root=eng_arg,
                mode=str(args.get("mode", "snapshot")),
                path_prefix=str(args.get("path_prefix", "/Game")),
                class_filter=args.get("class_filter"),
                output_path=args.get("output_path"),
                include_tangents=bool(args.get("include_tangents", False)),
            )
            return res, not res.get("ok", False)
        if name == "ue_cli_generate_project_files":
            res = generate_project_files(project_path=proj_arg, engine_root=eng_arg)
            return res, not res.get("ok", False)
        if name == "ue_cli_launch_editor":
            res = launch_editor(
                project_path=proj_arg,
                engine_root=eng_arg,
                wait_ready_sec=int(args.get("wait_ready_sec", 90)),
            )
            return res, not res.get("ok", False)
        if name == "ue_cli_safe_restart_editor":
            res = safe_restart_editor(
                project_path=proj_arg,
                engine_root=eng_arg,
                build=bool(args.get("build", True)),
                regenerate_project_files=bool(args.get("regenerate_project_files", False)),
                force_discard_dirty=bool(args.get("force_discard_dirty", False)),
                wait_ready_sec=int(args.get("wait_ready_sec", 90)),
            )
            return res, not res.get("ok", False)
        if name == "ue_e2e_run_preview":
            return self._run_e2e_preview(args)
        if name == "ue_media_compare_images":
            res = compose_before_after_image(
                before_path=Path(str(args.get("before_path", ""))),
                after_path=Path(str(args.get("after_path", ""))),
                output_path=Path(str(args["output_path"])) if args.get("output_path") else None,
                before_label=str(args.get("before_label", "BEFORE")),
                after_label=str(args.get("after_label", "AFTER")),
            )
            return res, not res.get("ok", False)
        if name == "ue_media_analyze_frame":
            raw_thresholds = args.get("thresholds")
            res = analyze_frame(
                image_path=Path(str(args.get("image_path", ""))),
                preset=str(args.get("preset", "balanced_midkey")),
                save_plate=bool(args.get("save_plate", True)),
                plate_output_path=Path(str(args["plate_output_path"])) if args.get("plate_output_path") else None,
                thresholds=raw_thresholds if isinstance(raw_thresholds, dict) else None,
                crop_letterbox=bool(args.get("crop_letterbox", True)),
            )
            return res, not res.get("ok", False)
        if name == "ue_cli_prune_artifacts":
            res = prune_artifacts(
                project_path=proj_arg,
                clear_all=bool(args.get("clear_all", False)),
                dry_run=bool(args.get("dry_run", False)),
            )
            return res, not res.get("ok", False)
        if name == "ue_bridge_call":
            bridge_name = str(args.get("tool_name", "")).strip()
            bridge_args = args.get("arguments") if isinstance(args.get("arguments"), dict) else {}
            if not bridge_name:
                return {"ok": False, "error": {"code": "INVALID_ARG", "message": "tool_name is required."}}, True
            return self._call_bridge(bridge_name, bridge_args)

        bridge_name = self._mcp_to_bridge.get(name)
        if bridge_name is None:
            # Refresh capabilities once in case a dynamic project tool was registered after startup.
            self.list_tools()
            bridge_name = self._mcp_to_bridge.get(name)
        if bridge_name is None:
            return {"ok": False, "error": {"code": "UNKNOWN_TOOL", "message": f"Unknown tool: {name}"}}, True
        return self._call_bridge(bridge_name, args)

    def _run_e2e_preview(self, args: dict[str, Any]) -> tuple[dict[str, Any], bool]:
        if self.project is None:
            self.project = resolve_project(self.project_path)
            self.client = EditorBridgeClient(self.project)

        include_telemetry = bool(args.get("include_telemetry", True))
        export_video = bool(args.get("export_video", False))
        start_payload = {k: v for k, v in args.items() if k != "include_telemetry"}
        try:
            start_res = self.client.call_tool("e2e.start_preview", start_payload)
            if not start_res.get("ok"):
                return start_res, True
            job_id = str((start_res.get("data") or {}).get("job_id", ""))
            if not job_id:
                return {"ok": False, "error": {"code": "MISSING_JOB_ID", "message": "e2e.start_preview did not return job_id."}}, True

            duration = float(args.get("duration_sec", 1.5))
            job_res = self.client.wait_for_job(job_id, timeout_sec=max(30.0, duration + 25.0))
        except BridgeClientError as exc:
            return {"ok": False, "data": None, "warnings": [], "error": {"code": exc.code, "message": exc.message}}, True

        job_data = job_res.get("data") or {}
        if not job_res.get("ok") or job_data.get("status") != "succeeded":
            return {
                "ok": False,
                "data": job_data,
                "warnings": job_data.get("warnings", []),
                "error": job_data.get("error") or job_res.get("error") or {"code": "PREVIEW_FAILED", "message": "Preview job failed."},
            }, True

        result = dict(job_data.get("result") or {})
        warnings = list(job_data.get("warnings") or [])

        if export_video and result.get("video_frames_dir"):
            frames_dir = Path(str(result["video_frames_dir"]))
            sheet_path = result.get("contact_sheet_path")
            mp4_name = (Path(str(sheet_path)).stem.replace("_sheet_", "_video_") + ".mp4") if sheet_path else f"{job_id}.mp4"
            out_mp4 = frames_dir.parent / mp4_name
            vid = encode_frames_to_mp4(frames_dir, out_mp4, fps=float(result.get("video_fps", 12.0)), cleanup_frames_dir=True)
            result.pop("video_frames_dir", None)
            if vid.get("ok"):
                result["video_path"] = vid["video_path"]
                result["video_mime_type"] = vid["mime_type"]
                result["video_size_kb"] = vid["size_kb"]
            else:
                warnings.append(str(vid.get("error", "MP4 encoding failed.")))

        if not include_telemetry:
            result.pop("telemetry", None)
            result.pop("telemetry_columns", None)

        return {"ok": True, "data": result, "warnings": warnings, "error": None}, False

    def _call_bridge(self, bridge_name: str, arguments: dict[str, Any]) -> tuple[dict[str, Any], bool]:
        if self.project is None:
            self.project = resolve_project(self.project_path)
            self.client = EditorBridgeClient(self.project)
        try:
            res = self.client.call_tool(bridge_name, arguments)
            return res, not res.get("ok", False)
        except BridgeClientError as exc:
            return {"ok": False, "data": None, "warnings": [], "error": {"code": exc.code, "message": exc.message}}, True

    def handle_jsonrpc(self, message: dict[str, Any]) -> dict[str, Any] | None:
        req_id = message.get("id")
        method = message.get("method", "")
        params = message.get("params") or {}

        if method == "notifications/initialized" or (req_id is None and method.startswith("notifications/")):
            return None
        if method == "initialize":
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "protocolVersion": MCP_PROTOCOL_VERSION,
                    "capabilities": {"tools": {"listChanged": False}},
                    "serverInfo": {"name": "ue427-agent-bridge", "version": __version__},
                },
            }
        if method == "ping":
            return {"jsonrpc": "2.0", "id": req_id, "result": {}}
        if method == "tools/list":
            return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": self.list_tools()}}
        if method == "tools/call":
            tool_name = str(params.get("name", ""))
            tool_args = params.get("arguments") if isinstance(params.get("arguments"), dict) else {}
            payload, is_error = self.execute_tool(tool_name, tool_args)
            project_dir = self.project.project_dir if self.project else None
            guarded_text = apply_output_guard(tool_name, payload, project_dir=project_dir)
            return {
                "jsonrpc": "2.0",
                "id": req_id,
                "result": {
                    "content": [{"type": "text", "text": guarded_text}],
                    "isError": is_error,
                },
            }
        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "error": {"code": -32601, "message": f"Method not found: {method}"},
        }

    def serve_stdio(self, stdin: TextIO = sys.stdin, stdout: TextIO = sys.stdout) -> None:
        """Serve line-delimited JSON-RPC 2.0 MCP messages over stdio."""
        for raw_line in stdin:
            line = raw_line.strip()
            if not line:
                continue
            try:
                message = json.loads(line)
            except ValueError as exc:
                err_resp = {
                    "jsonrpc": "2.0",
                    "id": None,
                    "error": {"code": -32700, "message": f"Parse error: {exc}"},
                }
                stdout.write(json.dumps(err_resp, ensure_ascii=False, separators=(",", ":")) + "\n")
                stdout.flush()
                continue

            response = self.handle_jsonrpc(message)
            if response is not None:
                stdout.write(json.dumps(response, ensure_ascii=False, separators=(",", ":")) + "\n")
                stdout.flush()

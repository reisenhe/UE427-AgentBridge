"""Entry point for UE427-AgentBridge MCP Server and direct CLI utility."""

from __future__ import annotations

import argparse
import json
import sys
from typing import Sequence

from .output_guard import compact_json
from .protocol import UE427McpServer


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="ue427-agent-bridge", description="UE 4.27 Agent Bridge MCP server & CLI")
    parser.add_argument("--project", default=None, help="Path to target .uproject file or project directory")
    parser.add_argument("--engine-root", default=None, help="Override UE 4.27 installation root")

    subparsers = parser.add_subparsers(dest="command")
    subparsers.add_parser("mcp", help="Run as JSON-RPC 2.0 stdio MCP server (default)")

    cli_parser = subparsers.add_parser("cli", help="Run a single CLI or bridge command directly")
    cli_sub = cli_parser.add_subparsers(dest="cli_action", required=True)

    cli_sub.add_parser("status", help="Show UE 4.27 environment and active bridge session")

    b = cli_sub.add_parser("build", help="Build the project's Editor target")
    b.add_argument("--target", default=None)
    b.add_argument("--config", default="Development")
    b.add_argument("--platform", default="Win64")
    b.add_argument("--clean", action="store_true")
    b.add_argument("--allow-while-running", action="store_true")

    t = cli_sub.add_parser("test", help="Run headless UE 4.27 Automation Tests")
    t.add_argument("filter", help="Automation test prefix or name")
    t.add_argument("--timeout", type=int, default=300)

    a = cli_sub.add_parser("audit", help="Run offline AgentBridgeAudit commandlet")
    a.add_argument("--mode", choices=["snapshot", "list"], default="snapshot")
    a.add_argument("--path-prefix", default="/Game")
    a.add_argument("--class-filter", default=None)
    a.add_argument("--output", default=None)
    a.add_argument("--include-tangents", action="store_true")

    cli_sub.add_parser("genproj", help="Refresh Visual Studio .sln/.vcxproj via UnrealBuildTool -projectfiles")

    l = cli_sub.add_parser("launch", help="Launch UE4Editor.exe and wait for AgentBridge")
    l.add_argument("--wait", type=int, default=90, help="Seconds to wait for Bridge session")

    r = cli_sub.add_parser("restart", help="Safely close editor (guarding dirty packages), build, and relaunch")
    r.add_argument("--no-build", action="store_true")
    r.add_argument("--genproj", action="store_true", help="Also regenerate Visual Studio project files before build")
    r.add_argument("--force", action="store_true", help="Discard dirty packages if present")
    r.add_argument("--wait", type=int, default=90)

    p = cli_sub.add_parser("prune", help="Prune temporary artifacts under Saved/AgentBridge")
    p.add_argument("--all", dest="clear_all", action="store_true", help="Remove all temporary captures/logs/outputs/snapshots/reports")
    p.add_argument("--dry-run", action="store_true", help="Preview what would be pruned without deleting")

    v = cli_sub.add_parser("analyze", help="Run style-agnostic photometric visual comfort & readability analysis on an image")
    v.add_argument("image_path", help="Path to JPG/PNG image")
    v.add_argument("--preset", default="balanced_midkey", help="Optical preset: balanced_midkey|dark_interior|bright_outdoor|combat_vfx|greybox_blockout")
    v.add_argument("--no-plate", action="store_true", help="Skip rendering 2x2 diagnostic plate")
    v.add_argument("--plate-out", default=None, help="Explicit output path for 2x2 diagnostic plate")

    c = cli_sub.add_parser("call", help="Invoke a live UE427AgentBridge tool over localhost")
    c.add_argument("tool_name", help="Bridge tool name (e.g. asset.list) or MCP tool name")
    c.add_argument("json_args", nargs="?", default="{}", help="JSON object of tool arguments")

    cli_sub.add_parser("tools", help="List available MCP tools")
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    server = UE427McpServer(project_path=args.project, engine_root=args.engine_root)

    if args.command in (None, "mcp"):
        server.serve_stdio()
        return 0

    if args.command == "cli":
        action = args.cli_action
        if action == "status":
            res, is_err = server.execute_tool("ue_cli_env_info", {})
        elif action == "build":
            res, is_err = server.execute_tool(
                "ue_cli_build_editor",
                {
                    "target": args.target,
                    "configuration": args.config,
                    "platform": args.platform,
                    "clean": args.clean,
                    "allow_while_editor_running": args.allow_while_running,
                },
            )
        elif action == "test":
            res, is_err = server.execute_tool(
                "ue_cli_run_automation_tests",
                {"test_filter": args.filter, "timeout_sec": args.timeout},
            )
        elif action == "audit":
            res, is_err = server.execute_tool(
                "ue_cli_run_audit_commandlet",
                {
                    "mode": args.mode,
                    "path_prefix": args.path_prefix,
                    "class_filter": args.class_filter,
                    "output_path": args.output,
                    "include_tangents": args.include_tangents,
                },
            )
        elif action == "genproj":
            res, is_err = server.execute_tool("ue_cli_generate_project_files", {})
        elif action == "launch":
            res, is_err = server.execute_tool("ue_cli_launch_editor", {"wait_ready_sec": args.wait})
        elif action == "restart":
            res, is_err = server.execute_tool(
                "ue_cli_safe_restart_editor",
                {
                    "build": not args.no_build,
                    "regenerate_project_files": args.genproj,
                    "force_discard_dirty": args.force,
                    "wait_ready_sec": args.wait,
                },
            )
        elif action == "prune":
            res, is_err = server.execute_tool(
                "ue_cli_prune_artifacts",
                {"clear_all": args.clear_all, "dry_run": args.dry_run},
            )
        elif action == "analyze":
            res, is_err = server.execute_tool(
                "ue_media_analyze_frame",
                {
                    "image_path": args.image_path,
                    "preset": args.preset,
                    "save_plate": not args.no_plate,
                    "plate_output_path": args.plate_out,
                },
            )
        elif action == "tools":
            print(json.dumps(server.list_tools(), ensure_ascii=False, indent=2))
            return 0
        elif action == "call":
            parsed_args = json.loads(args.json_args)
            if args.tool_name.startswith("ue_"):
                res, is_err = server.execute_tool(args.tool_name, parsed_args)
            else:
                res, is_err = server.execute_tool("ue_bridge_call", {"tool_name": args.tool_name, "arguments": parsed_args})
        else:
            parser.error(f"Unsupported action: {action}")
            return 2

        print(compact_json(res))
        return 1 if is_err else 0

    return 0


if __name__ == "__main__":
    raise SystemExit(main())

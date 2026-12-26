"""Unit tests for UE427-AgentBridge Python CLI and zero-dependency MCP Server."""

from __future__ import annotations

import http.server
import io
import json
import os
import tempfile
import threading
import unittest
from pathlib import Path

from mcp_server.bridge_client import EditorBridgeClient
from mcp_server.output_guard import apply_output_guard, compact_json
from mcp_server.protocol import UE427McpServer, to_mcp_tool_name
from mcp_server.retention import prune_agent_bridge_root, prune_directory
from mcp_server.ue_cli import _extract_diagnostics
from mcp_server.ue_discovery import ProjectContext, read_active_session
from mcp_server.visual_audit import VISUAL_PRESETS, analyze_frame


class OutputGuardTests(unittest.TestCase):
    def test_compact_passes_under_limit(self) -> None:
        raw = apply_output_guard("asset.list", {"ok": True, "data": {"items": [1, 2]}}, max_chars=500)
        self.assertEqual(raw, '{"ok":true,"data":{"items":[1,2]}}')

    def test_oversized_spills_to_disk(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            project_dir = Path(tmp)
            big_payload = {"ok": True, "data": {"blob": "x" * 5000}}
            guarded = json.loads(apply_output_guard("asset.inspect", big_payload, project_dir=project_dir, max_chars=1200))
            self.assertTrue(guarded["truncated_by_mcp_guard"])
            out_path = Path(guarded["full_output_path"])
            self.assertTrue(out_path.is_file())
            self.assertEqual(json.loads(out_path.read_text(encoding="utf-8")), big_payload)


class DiagnosticExtractionTests(unittest.TestCase):
    def test_extracts_msvc_and_ue_errors(self) -> None:
        lines = [
            "Building 2 actions with 8 processes...",
            "Foo.cpp(12): warning C4996: deprecated",
            "Bar.cpp(44): error C2065: 'MissingVar': undeclared identifier",
            "Bar.cpp(40): note: see declaration of 'OtherVar'",
            "LogCompile: Error: Failed to compile",
        ]
        errors, warnings, total_err, total_warn = _extract_diagnostics(lines)
        self.assertEqual(total_err, 2)
        self.assertEqual(total_warn, 1)
        self.assertTrue(any("C2065" in e for e in errors))
        self.assertTrue(any("C4996" in w for w in warnings))


class MockBridgeServerTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.project_dir = Path(self.tmp.name)
        uproject = self.project_dir / "Demo.uproject"
        uproject.write_text("{}", encoding="utf-8")
        self.project = ProjectContext(uproject_path=uproject)
        self.token = "test_secret_token_123"

        token = self.token

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: object) -> None:
                return

            def do_GET(self) -> None:
                if self.path == "/v1/health":
                    self._send_json(200, {"ok": True, "data": {"status": "alive"}})
                    return
                if self.headers.get("Authorization") != f"Bearer {token}":
                    self._send_json(401, {"ok": False, "error": {"code": "UNAUTHORIZED", "message": "bad token"}})
                    return
                if self.path == "/v1/capabilities":
                    self._send_json(
                        200,
                        {
                            "ok": True,
                            "data": {
                                "tools": [
                                    {
                                        "name": "thfps.sync_lab",
                                        "description": "Custom project extension",
                                        "inputSchema": {"type": "object", "properties": {}},
                                    }
                                ]
                            },
                        },
                    )
                    return
                if self.path == "/v1/jobs/job_0001":
                    self._send_json(
                        200,
                        {
                            "ok": True,
                            "data": {
                                "job_id": "job_0001",
                                "status": "succeeded",
                                "result": {
                                    "contact_sheet_path": "demo_sheet.jpg",
                                    "summary": {"max_speed_2d": 1650},
                                    "telemetry": [[0, 0, 0, 0, 0, 0, 0, 90]],
                                },
                            },
                        },
                    )
                    return
                self._send_json(404, {"ok": False, "error": {"code": "NOT_FOUND", "message": self.path}})

            def do_POST(self) -> None:
                if self.headers.get("Authorization") != f"Bearer {token}":
                    self._send_json(401, {"ok": False, "error": {"code": "UNAUTHORIZED", "message": "bad token"}})
                    return
                length = int(self.headers.get("Content-Length", "0"))
                body = json.loads(self.rfile.read(length).decode("utf-8") or "{}")
                if self.path == "/v1/tools/e2e.start_preview":
                    self._send_json(200, {"ok": True, "data": {"job_id": "job_0001", "status": "running"}})
                    return
                self._send_json(200, {"ok": True, "data": {"echo_path": self.path, "args": body}})

            def _send_json(self, code: int, payload: dict) -> None:
                raw = compact_json(payload).encode("utf-8")
                self.send_response(code)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)

        self.httpd = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.httpd.server_address[1]
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

        self.project.session_file.parent.mkdir(parents=True, exist_ok=True)
        self.project.session_file.write_text(
            json.dumps({"pid": os.getpid(), "port": self.port, "token": self.token, "project_name": "Demo"}),
            encoding="utf-8",
        )

    def tearDown(self) -> None:
        self.httpd.shutdown()
        self.httpd.server_close()
        self.tmp.cleanup()

    def test_session_discovery_and_dynamic_mcp_tools(self) -> None:
        session = read_active_session(self.project)
        self.assertIsNotNone(session)
        assert session is not None
        self.assertEqual(session["port"], self.port)

        server = UE427McpServer(project_path=str(self.project.uproject_path))
        init_resp = server.handle_jsonrpc({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        self.assertIsNotNone(init_resp)
        assert init_resp is not None
        self.assertEqual(init_resp["result"]["serverInfo"]["name"], "ue427-agent-bridge")

        list_resp = server.handle_jsonrpc({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
        assert list_resp is not None
        tool_names = {t["name"] for t in list_resp["result"]["tools"]}
        self.assertIn("ue_cli_build_editor", tool_names)
        self.assertIn("ue_thfps_sync_lab", tool_names)

        call_resp = server.handle_jsonrpc(
            {
                "jsonrpc": "2.0",
                "id": 3,
                "method": "tools/call",
                "params": {"name": "ue_thfps_sync_lab", "arguments": {"dry_run": True}},
            }
        )
        assert call_resp is not None
        self.assertFalse(call_resp["result"]["isError"])
        body = json.loads(call_resp["result"]["content"][0]["text"])
        self.assertEqual(body["data"]["echo_path"], "/v1/tools/thfps.sync_lab")
        self.assertTrue(body["data"]["args"]["dry_run"])

    def test_stdio_roundtrip_and_name_mapping(self) -> None:
        self.assertEqual(to_mcp_tool_name("asset.patch_properties"), "ue_asset_patch_properties")
        client = EditorBridgeClient(self.project)
        self.assertTrue(client.health()["ok"])

        server = UE427McpServer(project_path=str(self.project.uproject_path))
        stdin = io.StringIO('{"jsonrpc":"2.0","id":9,"method":"ping"}\n')
        stdout = io.StringIO()
        server.serve_stdio(stdin=stdin, stdout=stdout)
        parsed = json.loads(stdout.getvalue().strip())
        self.assertEqual(parsed["id"], 9)
        self.assertEqual(parsed["result"], {})

    def test_e2e_preview_job_polling_and_telemetry_toggle(self) -> None:
        server = UE427McpServer(project_path=str(self.project.uproject_path))
        res, is_err = server.execute_tool("ue_e2e_run_preview", {"duration_sec": 0.5, "include_telemetry": False})
        self.assertFalse(is_err)
        self.assertTrue(res["ok"])
        self.assertEqual(res["data"]["contact_sheet_path"], "demo_sheet.jpg")
        self.assertNotIn("telemetry", res["data"])


class RetentionTests(unittest.TestCase):
    def test_prune_enforces_count_and_bytes_and_preserves_session(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            session = root / "session.json"
            session.write_text("{}", encoding="utf-8")
            cap = root / "Captures"
            cap.mkdir()
            for idx in range(5):
                f = cap / f"img_{idx}.jpg"
                f.write_bytes(b"a" * 100)
                os.utime(f, (1000 + idx, 1000 + idx))

            res = prune_directory(cap, max_entries=3, max_bytes=250)
            self.assertEqual(res["removed_count"], 3)
            self.assertEqual(res["remaining_count"], 2)
            remaining = sorted(p.name for p in cap.iterdir())
            self.assertEqual(remaining, ["img_3.jpg", "img_4.jpg"])

            full = prune_agent_bridge_root(root, clear_all=True)
            self.assertTrue(full["ok"])
            self.assertEqual(list(cap.iterdir()), [])
            self.assertTrue(session.is_file())


class VisualAuditTests(unittest.TestCase):
    def test_analyze_frame_validates_missing_file_and_bad_preset(self) -> None:
        missing = analyze_frame(Path("nonexistent_frame_12345.jpg"))
        self.assertFalse(missing["ok"])
        self.assertEqual(missing["error"]["code"], "FILE_NOT_FOUND")

        with tempfile.TemporaryDirectory() as tmp:
            dummy = Path(tmp) / "dummy.jpg"
            dummy.write_bytes(b"not an image")
            bad = analyze_frame(dummy, preset="no_such_preset")
            self.assertFalse(bad["ok"])
            self.assertEqual(bad["error"]["code"], "INVALID_PRESET")

    def test_analyze_frame_metrics_plate_and_letterbox_crop(self) -> None:
        try:
            import cv2  # type: ignore
            import numpy as np  # type: ignore
        except ImportError:
            self.skipTest("opencv-python not installed")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            # Construct a clean mid-key synthetic frame with dark bottom corners, gentle gradient, and tiny pop accent
            img = np.full((360, 640, 3), (52, 50, 48), dtype=np.uint8)
            img[:90, :] = (115, 112, 108)  # moderate sky
            img[120:240, 220:420] = (76, 74, 72)  # brighter center stage
            img[250:, :160] = (20, 20, 20)  # dark left weapon anchor
            img[250:, 480:] = (22, 22, 22)  # dark right weapon anchor
            img[170:186, 312:328] = (40, 220, 60)  # tiny high-sat green combat signifier (<0.2%)
            # Add cinematic black letterbox bars top/bottom to verify auto-cropping
            letterboxed = np.zeros((480, 640, 3), dtype=np.uint8)
            letterboxed[60:420, :] = img

            src = tmp_dir / "synthetic_midkey.png"
            plate_out = tmp_dir / "plate.jpg"
            cv2.imwrite(str(src), letterboxed)

            server = UE427McpServer()
            res, is_err = server.execute_tool(
                "ue_media_analyze_frame",
                {
                    "image_path": str(src),
                    "preset": "balanced_midkey",
                    "save_plate": True,
                    "plate_output_path": str(plate_out),
                },
            )
            self.assertFalse(is_err)
            self.assertTrue(res["ok"])
            data = res["data"]
            self.assertTrue(data["letterbox_cropped"])
            self.assertEqual(data["verdict"], "PASS")
            self.assertTrue(plate_out.is_file())
            self.assertGreater(data["metrics"]["luminance"]["p5"], 15.0)
            self.assertEqual(data["metrics"]["clipping"]["clipped_white_pct"], 0.0)
            self.assertLess(data["metrics"]["chroma"]["pop_area_pct"], 1.0)
            self.assertIn("greybox_blockout", VISUAL_PRESETS)


if __name__ == "__main__":
    unittest.main()

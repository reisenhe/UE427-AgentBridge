"""Local loopback HTTP client talking to UE427AgentBridge running inside UE4Editor."""

from __future__ import annotations

import json
import time
import urllib.error
import urllib.request
from typing import Any

from .ue_discovery import ProjectContext, read_active_session


class BridgeClientError(RuntimeError):
    def __init__(self, code: str, message: str, status_code: int | None = None) -> None:
        super().__init__(message)
        self.code = code
        self.message = message
        self.status_code = status_code


class EditorBridgeClient:
    """Zero-dependency HTTP client bound strictly to 127.0.0.1 using session.json Bearer token."""

    def __init__(self, project: ProjectContext | None, timeout_sec: float = 30.0) -> None:
        self.project = project
        self.timeout_sec = timeout_sec
        self._cached_session: dict[str, Any] | None = None

    def _get_session(self, force_refresh: bool = False) -> dict[str, Any]:
        if force_refresh or self._cached_session is None:
            self._cached_session = read_active_session(self.project)
        if not self._cached_session:
            raise BridgeClientError(
                "EDITOR_NOT_CONNECTED",
                "No active UE427AgentBridge editor session found (Saved/AgentBridge/session.json missing or stale). Start UE4Editor with the plugin mounted.",
            )
        return self._cached_session

    def _request(
        self,
        method: str,
        path: str,
        body: dict[str, Any] | None = None,
        require_auth: bool = True,
        retry_on_conn_error: bool = True,
    ) -> dict[str, Any]:
        session = self._get_session(force_refresh=False)
        url = f"http://127.0.0.1:{session['port']}{path}"
        headers = {"Accept": "application/json"}
        if require_auth:
            headers["Authorization"] = f"Bearer {session['token']}"
        raw_body: bytes | None = None
        if body is not None:
            headers["Content-Type"] = "application/json; charset=utf-8"
            raw_body = json.dumps(body, ensure_ascii=False, separators=(",", ":")).encode("utf-8")

        req = urllib.request.Request(url=url, data=raw_body, headers=headers, method=method)
        try:
            with urllib.request.urlopen(req, timeout=self.timeout_sec) as resp:
                text = resp.read().decode("utf-8", errors="replace")
                return json.loads(text) if text.strip() else {"ok": True, "data": {}}
        except urllib.error.HTTPError as exc:
            if exc.code == 401 and retry_on_conn_error and require_auth:
                self._cached_session = None
                if read_active_session(self.project) is not None:
                    return self._request(method, path, body=body, require_auth=require_auth, retry_on_conn_error=False)
            text = exc.read().decode("utf-8", errors="replace")
            try:
                parsed = json.loads(text)
                if isinstance(parsed, dict) and "ok" in parsed:
                    return parsed
            except ValueError:
                pass
            raise BridgeClientError("HTTP_ERROR", f"HTTP {exc.code}: {text[:300]}", status_code=exc.code) from exc
        except (urllib.error.URLError, TimeoutError, ConnectionError) as exc:
            if retry_on_conn_error:
                self._cached_session = None
                if read_active_session(self.project) is not None:
                    return self._request(method, path, body=body, require_auth=require_auth, retry_on_conn_error=False)
            raise BridgeClientError("CONNECTION_FAILED", f"Failed to reach UE427AgentBridge at {url}: {exc}") from exc

    def health(self) -> dict[str, Any]:
        return self._request("GET", "/v1/health", require_auth=False)

    def fetch_capabilities(self) -> dict[str, Any]:
        return self._request("GET", "/v1/capabilities", require_auth=True)

    def call_tool(self, tool_name: str, arguments: dict[str, Any] | None = None) -> dict[str, Any]:
        return self._request("POST", f"/v1/tools/{tool_name}", body=arguments or {}, require_auth=True)

    def get_job(self, job_id: str) -> dict[str, Any]:
        return self._request("GET", f"/v1/jobs/{job_id}", require_auth=True)

    def wait_for_job(self, job_id: str, timeout_sec: float = 45.0, poll_interval_sec: float = 0.25) -> dict[str, Any]:
        deadline = time.monotonic() + timeout_sec
        while time.monotonic() < deadline:
            resp = self.get_job(job_id)
            if not resp.get("ok"):
                return resp
            data = resp.get("data") or {}
            status = data.get("status")
            if status in ("succeeded", "failed"):
                return resp
            time.sleep(poll_interval_sec)
        raise BridgeClientError("JOB_TIMEOUT", f"Timed out after {timeout_sec}s waiting for job {job_id}.")

# 架构与协议规范

## 1. 双层架构

`UE427-AgentBridge` 将能力划分为相互独立又可协同的两层：

1. **离线 CLI 层（`mcp_server/ue_cli.py`）**：不依赖 UE 编辑器运行，负责自动发现 UE 4.27 安装目录、调用 `Build.bat` 增量编译、通过 `UE4Editor-Cmd.exe -NullRHI` 运行 Automation Tests，以及调用离线 `AgentBridgeAuditCommandlet`。
2. **在线 Editor Bridge 层（`Plugin/Source/UE427AgentBridge`）**：仅在编辑器加载，通过 UE 4.27 内置 `HTTPServer` 监听本机回环空闲端口（默认 `42700~42799`），将状态与随机 Token 写入 `<Project>/Saved/AgentBridge/session.json`。

## 2. 安全模型

- **仅限本机**：HTTP 绑定地址配置为 `127.0.0.1`（并校验 `Host` 头仅允许 `127.0.0.1` / `localhost`）。
- **每会话随机 Bearer Token**：插件启动时生成 32 字节随机十六进制 Token，写入 `session.json`；除 `/v1/health` 仅返回最基本连通标识外，所有端点（含 `/v1/capabilities` 与 `/v1/tools/*`）必须携带 `Authorization: Bearer <token>`。
- **可撤销与不静默落盘**：写操作全部包裹 `FScopedTransaction`（编辑器中可直接 `Ctrl+Z`）；`asset.patch_properties` 与 `asset.create_data_asset` 默认仅改内存并 `MarkPackageDirty()`，仅当显式传入 `"save": true` 时保存 `.uasset`。
- **PIE 保护**：工具显式声明运行上下文 `editor_only` / `pie_only` / `any`；PIE 期间默认拦截持久化资产修改。

## 3. HTTP / JSON 协议

### 端点

- `GET /v1/health`：返回服务活跃状态与协议版本（不泄露敏感信息）。
- `GET /v1/capabilities`（需鉴权）：返回项目摘要与所有已注册工具定义（名称、分类、权限、上下文、参数 JSON Schema）。
- `GET /v1/jobs/{job_id}`（需鉴权）：查询异步任务（如 PIE 动作与相机节奏预览）进度、摘要与产物路径。
- `POST /v1/tools/{tool_name}`（需鉴权）：传入 JSON 对象参数，在 UE GameThread 同步执行工具（或提交异步任务返回 `job_id`）。

### 统一响应信封

```json
{
  "ok": true,
  "data": {},
  "warnings": [],
  "error": null,
  "meta": {
    "tool": "asset.inspect",
    "duration_ms": 2.1,
    "protocol_version": "1.0"
  }
}
```

## 4. Token 经济性契约

所有内建及外部扩展工具须遵守以下约定：

1. **分页与上限**：所有列表接口强制 `limit`（默认 `50`，最大 `200`）与 `offset`，始终返回 `total`、`returned`、`truncated`。
2. **字段投影与默认值过滤**：`asset.inspect` 支持 `fields` 白名单投影与 `exclude_defaults`；`FRuntimeFloatCurve` 默认紧凑数组 `[[t, v], ...]`，仅当 `include_tangents: true` 时输出完整切线与插值模式。
3. **大产物落盘与自动滚动清理**：截图（默认 JPEG 质量 85，按需切换无损 PNG）、完整资产快照 JSON、完整构建日志一律落盘至 `<Project>/Saved/AgentBridge/`，返回体只包含路径与精炼摘要。写入时按目录自动淘汰旧产物，防止长期膨胀（默认上限：`Captures` ≤ 50 份 / 100 MB、`Logs` & `Outputs` ≤ 30 份、`Snapshots` & `Reports` ≤ 20 份），且永不清理 `session.json` 或显式导至项目受控目录的文件；同时提供 `cli prune` / `ue_cli_prune_artifacts` 手动查看或清空。
4. **MCP 响应软上限**：`mcp_server` 使用紧凑 JSON 编码；若单次工具响应超过阈值（默认 `16384` 字符），自动将完整内容写入 `Saved/AgentBridge/Outputs/<id>.json`，向模型返回精炼截断预览 + `full_output_path`。

## 5. 宿主项目扩展接口

任意宿主 UE 4.27 项目的 Editor 模块可通过 `IUE427AgentBridgeModule` 动态注册自定义工具，无需修改本插件或 Python MCP Server：

```cpp
if (IUE427AgentBridgeModule::IsAvailable())
{
    IUE427AgentBridgeModule::Get().RegisterTool(MakeShared<FMyProjectSyncTool>());
}
```

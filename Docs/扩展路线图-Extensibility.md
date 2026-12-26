# 扩展路线图：面向 E2E 输入驱动与多模态媒体理解

本插件在 V0.1 阶段保持克制与稳定，同时在协议和模块结构上为下一代更强模型预留清晰扩展槽位。

## 1. 宿主项目扩展（已开放）

- 通过 `IUE427AgentBridgeModule::RegisterTool` / `UnregisterTool` 挂载领域命令（例如关卡 Manifest 同步、项目专属资产合规检查、波次数据导入）。
- Python MCP Server 动态读取 `/v1/capabilities`，新增工具自动暴露给客户端。

## 2. PIE 虚拟输入与 E2E 自动化测试（预留命名空间 `input.*` / `e2e.*`）

当模型具备更强的空间操作与端到端闭环能力时，可在 `Plugin/Source/UE427AgentBridge/Private/Tools/` 新增 `InputTools` 与 `E2ETools`：

- **设计要点**：
  - 全部标记为 `EAgentBridgeContext::PieOnly`，避免污染编辑态视口输入。
  - 优先采用**声明式动作序列脚本**（如 `[{"at": 0.0, "key": "W", "action": "press"}, {"at": 0.2, "key": "LeftShift", "action": "press"}, {"at": 0.5, "action": "capture"}]`），由引擎内 `FTicker` 按确定性帧步进驱动 `APlayerController::InputKey` / `FSlateApplication`，避免 HTTP 往返延迟导致高速动作时序失真。
  - 执行结束后一次性返回时间轴遥测 JSON（位置、速度、事件日志）与关键帧截图路径列表。
- **协议扩展**：在统一信封的 `meta` 中预留异步 `job_id` 与 `/v1/jobs/{job_id}` 轮询机制，避免长时 E2E 剧本阻塞 HTTP 请求。

## 3. 视频与音频多模态理解（预留命名空间 `media.*`）

Antigravity 等现代多模态 Agent 已原生支持读取 `.png`、`.mp4`、`.wav` 等媒体文件：

- **统一产物目录**：`<Project>/Saved/AgentBridge/Captures/`。
- **统一媒体描述结构**：
  ```json
  {
    "artifact_path": ".../Saved/AgentBridge/Captures/capture_001.png",
    "mime_type": "image/png",
    "width": 1280,
    "height": 720,
    "view_mode": "Lit",
    "camera": { "location": [0, 0, 100], "rotation": [0, 0, 0], "fov": 90 }
  }
  ```
- **后续演进路径**：
  - **V0.1**：单帧视口/PIE PNG 截图与多 `ViewMode`（`Lit`/`Unlit`/`BaseColor`/`Wireframe`）对比连拍。
  - **V0.2+**：PIE 短时段低帧率关键帧序列导出 + `ffmpeg` 合成 `.mp4`（或 UE 4.27 内置 `MovieSceneCapture`），以及通过 `AudioMixer` / `SubmixRecorder` 导出短时 `.wav` 音频片段供模型评估开火音效、空间定位与混音层次。

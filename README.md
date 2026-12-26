# UE427-AgentBridge

面向 **Unreal Engine 4.27** 的轻量级、项目无关 AI 协同工具链：

- **UE 4.27 Editor 插件（`Plugin/`）**：纯 UE 4.27 内置 C++ 模块，零引擎源码改动、绝不进入打包游戏。通过本机回环 HTTP + Session Token 提供资产观测、反射热调参（支持 `DA_*`/`DT_*`/`MI_*`、`FRuntimeFloatCurve`、蓝图与关卡 Actor 子组件穿透读写及 `Ctrl+Z` 撤销）、浅层蓝图组装（创建蓝图、SCS 加组件、显式蓝图编译）、纯文本 JSON 快照、关卡 Actor 读写、多 ViewMode 视口截图、多角度环绕拼图（`viewport.orbit_capture`）、异步 PIE 确定性动作与相机节奏预览（`e2e.start_preview` + 数值水印 Contact Sheet）、Live Coding 热编、脏包检查/安全退出与环形日志读取，并开放宿主项目扩展注册接口。
- **零依赖 Python MCP Server（`mcp_server/`）**：仅使用 Python 3.10+ 标准库实现标准 JSON-RPC 2.0 MCP Stdio 协议，内建离线 CLI（增量编译 `Build.bat`、`GenerateProjectFiles` 刷新 VS 工程、受控启动/安全重启编辑器、`-NullRHI` 无头 Automation Test、离线资产审计与缓存清理），并在编辑器运行时自动同步在线工具表；若本机装有 `opencv-python` 则自动解锁可选短 `.mp4` 导出、Before/After 对比拼图与跨风格光学视觉体检（`ue_media_analyze_frame` + 2x2 诊断图板）。
- **配套 Agent Skill（`skills/`，可选解耦）**：提供跨题材、跨引擎的视觉可读性与舒适度评审技能（`skills/visual-readability-review/`），供 Antigravity 主 Agent 或审图 Subagent 按需加载，无需依赖 UE4 插件即可独立评审任意渲染图或实机截图。
- **Token 经济性设计**：分页、字段投影、紧凑曲线表示、截图/大快照自动落盘与超大输出自动转存，避免浪费上下文同时保证参数精确无损。

## 环境要求

- Unreal Engine 4.27（官方 Launcher 版或源码版均可）
- Python 3.10+（无需安装任何第三方 pip 包）
- Visual Studio 2019/2022（用于编译 UE 4.27 C++ 插件）

## 快速开始

### 1. 挂载到任意 UE 4.27 项目（零污染，不修改目标项目 `.uproject` 或 `.gitignore`）

```powershell
.\scripts\link_to_project.ps1 -ProjectDir "E:\Unreal Project\Touhou-FPS-Series\TH_FPS"
```

卸载清理：

```powershell
.\scripts\unlink_from_project.ps1 -ProjectDir "E:\Unreal Project\Touhou-FPS-Series\TH_FPS"
```

### 2. 命令行验证离线编译与测试

```powershell
python -m mcp_server --project "E:\Unreal Project\Touhou-FPS-Series\TH_FPS\TH_FPS.uproject" cli build
python -m mcp_server --project "E:\Unreal Project\Touhou-FPS-Series\TH_FPS\TH_FPS.uproject" cli status
python -m mcp_server --project "E:\Unreal Project\Touhou-FPS-Series\TH_FPS\TH_FPS.uproject" cli prune --dry-run
```

### 3. 接入 Antigravity / 其他 MCP 客户端

参考 [examples/mcp_config.json](examples/mcp_config.json)，将 `mcp_server` 作为 Stdio MCP Server 添加到 `~/.gemini/config/mcp_config.json`（或你的 MCP 客户端配置）。

可选：将配套的跨风格视觉评审 Skill 链接到全局 Antigravity 技能目录（`~/.gemini/config/skills/`）：

```powershell
.\scripts\install_skills.ps1
```

### 4. 打包分发给其他 UE 4.27 用户

```powershell
.\scripts\package_plugin.ps1 -OutputDir ".\Packaged\UE427AgentBridge"
```

## 文档

- [架构与协议](Docs/架构与协议-Architecture.md)
- [扩展路线图（E2E 输入 / 多模态音视频）](Docs/扩展路线图-Extensibility.md)

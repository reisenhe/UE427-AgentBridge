# UE427-AgentBridge 仓库协作规范

本仓库维护面向 **Unreal Engine 4.27** 的通用 AI 协同插件（`UE427AgentBridge`）及配套零依赖 Python MCP Server。

## 项目边界

- 目标引擎固定为 **Unreal Engine 4.27**；不引入任何引擎源码修改，不依赖非 UE 4.27 内置的第三方 C++ 库。
- `Plugin/` 仅包含 `Editor` 类型模块，绝不进入打包游戏产物。
- `mcp_server/` 坚持 **Python 3.10+ 纯标准库实现**（零外部 pip 依赖），确保跨机器开箱即用。
- 保持**项目无关性**：不在本仓库硬编码任何具体游戏项目（如 `TH_FPS`）的资产路径、Gameplay 类或领域规则；具体项目通过 `IUE427AgentBridgeModule::RegisterTool` 扩展。

## Token 经济性与信息保真原则

- 所有查询工具默认**紧凑输出 + 分页限制**（`limit`、`offset`、字段投影 `fields`），禁止无上限倾倒列表、完整日志或 Base64 图像字节。
- 大型产物（完整快照 JSON、PNG 截图、未来视频/音频）一律落盘至 `<Project>/Saved/AgentBridge/`，接口仅返回文件路径、元数据与精确摘要。
- 参数与关键信息必须精确无损：数值、路径、资产引用、错误行号与曲线关键帧不得模糊概括；MCP 侧超限输出自动落盘并返回 `full_output_path`。

## 安全与事务约束

- 在线桥接服务仅限本机回环使用，并强制校验每会话随机 `Bearer Token`（通过 `<Project>/Saved/AgentBridge/session.json` 本地传递）。
- 编辑器内所有资产、属性与关卡 Actor 写操作必须包裹在 `FScopedTransaction` 中（支持 `Ctrl+Z` 撤销），且默认不自动落盘（需显式 `"save": true` 或单独调用 `asset.save`）。
- 未经明确允许，不得在 PIE 运行态修改持久化磁盘资产。

## 代码与文档规范

- 面向协作的文档、提交说明与关键注释使用简体中文；C++ 标识符、协议字段、文件路径与技术术语保持英文。
- 保持类与工具处理器职责单一；新增工具必须自带参数 JSON Schema、权限分级（`read`/`write`/`exec`）和运行上下文（`editor_only`/`pie_only`/`any`）。
- 交付前必须验证：Python 单元测试通过；C++ 改动需在宿主 UE 4.27 项目上编译 `Development Editor | Win64` 通过。
- 未经用户明确要求，不执行 `git commit` 或 `git push`。

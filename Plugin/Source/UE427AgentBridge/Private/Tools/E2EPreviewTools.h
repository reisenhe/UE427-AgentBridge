// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"

class FAgentBridgeJobManager;
class FAgentBridgeRegistry;

namespace AgentBridgeE2EPreviewTools
{
	/** 注册异步 PIE 动作与相机节奏预览工具（e2e.start_preview）。 */
	void RegisterTools(FAgentBridgeRegistry& Registry, FAgentBridgeJobManager& JobManager);

	/** 模块卸载时停止任何正在进行的预览会话并释放按键/Ticker。 */
	void ShutdownActiveSessions();
}

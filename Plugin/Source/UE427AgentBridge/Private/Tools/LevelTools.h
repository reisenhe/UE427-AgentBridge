// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"

class FAgentBridgeRegistry;

namespace AgentBridgeLevelTools
{
	/** 注册 level.* 系列内置工具到 Registry。 */
	void RegisterTools(FAgentBridgeRegistry& Registry);
}

// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"

class FAgentBridgeLogCapture;
class FAgentBridgeRegistry;

namespace AgentBridgeRuntimeTools
{
	/** 注册 bridge.get_status 与 runtime.* 系列运行控制与日志工具。 */
	void RegisterTools(FAgentBridgeRegistry& Registry, FAgentBridgeLogCapture& LogCapture, TFunction<uint32()> GetPortFn);
}

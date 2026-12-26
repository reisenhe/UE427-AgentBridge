// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "IAgentBridgeTool.h"

/** 自描述工具注册中心，统一处理上下文守卫与能力清单序列化。 */
class FAgentBridgeRegistry
{
public:
	bool RegisterTool(const TSharedRef<IAgentBridgeTool>& Tool);
	bool UnregisterTool(FName ToolName);
	TSharedPtr<IAgentBridgeTool> FindTool(FName ToolName) const;

	/** 构建 /v1/capabilities 的工具列表 JSON。 */
	TArray<TSharedPtr<FJsonValue>> BuildCapabilitiesJson() const;

	/** 获取所有已注册工具名（按字母序）。 */
	TArray<FString> GetSortedToolNames() const;

	/** 在 GameThread 执行工具并强制检查 EditorOnly / PieOnly 上下文守卫。 */
	FAgentBridgeResult ExecuteTool(FName ToolName, const TSharedRef<FJsonObject>& Params, double& OutDurationMs) const;

private:
	mutable FCriticalSection Mutex;
	TMap<FName, TSharedRef<IAgentBridgeTool>> Tools;
};

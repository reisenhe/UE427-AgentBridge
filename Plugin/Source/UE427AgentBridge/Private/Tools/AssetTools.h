// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class FAgentBridgeRegistry;

namespace AgentBridgeAssetTools
{
	/** 注册 asset.* 系列内置工具到 Registry。 */
	void RegisterTools(FAgentBridgeRegistry& Registry);

	/**
	 * 在线工具与离线 Commandlet 共用的纯文本快照导出核心。
	 * 默认导出所有 UDataAsset 与 UDataTable，按 ObjectPath 稳定排序，便于 Git Diff。
	 */
	bool ExportDataAssetSnapshotToFile(
		const FString& PathPrefix,
		const FString& ClassFilter,
		const FString& OutputPath,
		bool bIncludeTangents,
		TSharedRef<FJsonObject>& OutSummary,
		FString& OutError);
}

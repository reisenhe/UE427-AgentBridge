// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"
#include "Modules/ModuleManager.h"
#include "IAgentBridgeTool.h"

/**
 * UE427AgentBridge 公开模块接口。
 * 宿主项目（例如具体游戏的 Editor 模块）可通过 RegisterTool 注入项目专属能力，
 * Python MCP Server 将自动通过 /v1/capabilities 发现这些工具。
 */
class UE427AGENTBRIDGE_API IUE427AgentBridgeModule : public IModuleInterface
{
public:
	static bool IsAvailable()
	{
		return FModuleManager::Get().IsModuleLoaded(TEXT("UE427AgentBridge"));
	}

	static IUE427AgentBridgeModule& Get()
	{
		return FModuleManager::LoadModuleChecked<IUE427AgentBridgeModule>(TEXT("UE427AgentBridge"));
	}

	/** 注册或覆盖一个工具；工具名建议采用 "<domain>.<action>"，例如 "thfps.sync_lab"。 */
	virtual bool RegisterTool(const TSharedRef<IAgentBridgeTool>& Tool) = 0;

	/** 注销已注册的工具。 */
	virtual bool UnregisterTool(FName ToolName) = 0;

	/** 当前本机 HTTP Bridge 是否正在监听。 */
	virtual bool IsBridgeRunning() const = 0;

	/** 当前监听端口号；未运行时为 0。 */
	virtual uint32 GetListenPort() const = 0;

	/** 当前会话发现文件路径（Saved/AgentBridge/session.json）。 */
	virtual FString GetSessionFilePath() const = 0;
};

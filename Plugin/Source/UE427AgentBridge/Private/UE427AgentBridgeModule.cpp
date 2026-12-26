// Copyright UE427-AgentBridge Contributors. MIT License.

#include "IUE427AgentBridgeModule.h"

#include "Core/AgentBridgeJobManager.h"
#include "Core/AgentBridgeLogCapture.h"
#include "Core/AgentBridgeRegistry.h"
#include "Core/AgentBridgeServer.h"
#include "Engine/Engine.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "HAL/PlatformMisc.h"
#include "Tools/AssetTools.h"
#include "Tools/E2EPreviewTools.h"
#include "Tools/LevelTools.h"
#include "Tools/RuntimeTools.h"
#include "Tools/ViewportTools.h"

DEFINE_LOG_CATEGORY_STATIC(LogUE427AgentBridge, Log, All);

class FUE427AgentBridgeModule final : public IUE427AgentBridgeModule
{
public:
	virtual void StartupModule() override
	{
		Registry = MakeUnique<FAgentBridgeRegistry>();
		JobManager = MakeUnique<FAgentBridgeJobManager>();
		LogCapture = MakeUnique<FAgentBridgeLogCapture>(2000);
		Server = MakeUnique<FAgentBridgeServer>(*Registry, *JobManager);

		// 注册内置通用工具
		AgentBridgeAssetTools::RegisterTools(*Registry);
		AgentBridgeLevelTools::RegisterTools(*Registry);
		AgentBridgeViewportTools::RegisterTools(*Registry);
		AgentBridgeE2EPreviewTools::RegisterTools(*Registry, *JobManager);
		AgentBridgeRuntimeTools::RegisterTools(
			*Registry,
			*LogCapture,
			[this]() -> uint32 { return Server.IsValid() ? Server->GetListenPort() : 0; });

		// Commandlet / 无头自动化测试进程不启动在线 HTTP 服务，避免争用端口或覆盖活跃编辑器的 session.json
		if (!GIsEditor || IsRunningCommandlet() || FApp::IsUnattended())
		{
			return;
		}

		const FString AutoStartEnv = FPlatformMisc::GetEnvironmentVariable(TEXT("UE427_BRIDGE_AUTOSTART"));
		if (AutoStartEnv.Equals(TEXT("0")) || AutoStartEnv.Equals(TEXT("false"), ESearchCase::IgnoreCase))
		{
			UE_LOG(LogUE427AgentBridge, Log, TEXT("UE427AgentBridge autostart disabled via UE427_BRIDGE_AUTOSTART."));
			return;
		}

		// 模块在 Default 阶段加载以支持 Commandlet 发现；在线 HTTP 服务延后到 PostEngineInit 启动。
		if (GEngine != nullptr)
		{
			StartOnlineBridge();
		}
		else
		{
			PostEngineInitHandle = FCoreDelegates::OnPostEngineInit.AddRaw(this, &FUE427AgentBridgeModule::StartOnlineBridge);
		}
	}

	virtual void ShutdownModule() override
	{
		AgentBridgeE2EPreviewTools::ShutdownActiveSessions();
		if (PostEngineInitHandle.IsValid())
		{
			FCoreDelegates::OnPostEngineInit.Remove(PostEngineInitHandle);
			PostEngineInitHandle.Reset();
		}
		if (Server.IsValid())
		{
			Server->Stop();
			Server.Reset();
		}
		if (LogCapture.IsValid())
		{
			LogCapture->Detach();
			LogCapture.Reset();
		}
		JobManager.Reset();
		Registry.Reset();
	}

	virtual bool RegisterTool(const TSharedRef<IAgentBridgeTool>& Tool) override
	{
		return Registry.IsValid() && Registry->RegisterTool(Tool);
	}

	virtual bool UnregisterTool(FName ToolName) override
	{
		return Registry.IsValid() && Registry->UnregisterTool(ToolName);
	}

	virtual bool IsBridgeRunning() const override
	{
		return Server.IsValid() && Server->IsRunning();
	}

	virtual uint32 GetListenPort() const override
	{
		return Server.IsValid() ? Server->GetListenPort() : 0;
	}

	virtual FString GetSessionFilePath() const override
	{
		return Server.IsValid() ? Server->GetSessionFilePath() : FString();
	}

private:
	void StartOnlineBridge()
	{
		if (LogCapture.IsValid())
		{
			LogCapture->Attach();
		}
		if (Server.IsValid())
		{
			Server->Start(42700, 42799);
		}
	}

	FDelegateHandle PostEngineInitHandle;
	TUniquePtr<FAgentBridgeRegistry> Registry;
	TUniquePtr<FAgentBridgeJobManager> JobManager;
	TUniquePtr<FAgentBridgeLogCapture> LogCapture;
	TUniquePtr<FAgentBridgeServer> Server;
};

IMPLEMENT_MODULE(FUE427AgentBridgeModule, UE427AgentBridge)

// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "HttpRouteHandle.h"

class FAgentBridgeJobManager;
class FAgentBridgeRegistry;
class IHttpRouter;
struct FAgentBridgeResult;
struct FHttpServerRequest;

/**
 * 仅监听 127.0.0.1 的编辑器本地 HTTP Bridge 服务。
 * 强制校验 Host 与每会话随机 Bearer Token，并在 Saved/AgentBridge/session.json 写入发现信息。
 */
class FAgentBridgeServer
{
public:
	FAgentBridgeServer(FAgentBridgeRegistry& InRegistry, FAgentBridgeJobManager& InJobManager);
	~FAgentBridgeServer();

	bool Start(uint32 PortRangeStart = 42700, uint32 PortRangeEnd = 42799);
	void Stop();

	bool IsRunning() const { return bRunning; }
	uint32 GetListenPort() const { return ListenPort; }
	const FString& GetSessionFilePath() const { return SessionFilePath; }

private:
	bool FindAvailableLoopbackPort(uint32 PortStart, uint32 PortEnd, uint32& OutPort) const;
	void ConfigureLoopbackBindOverride(uint32 Port) const;
	bool WriteSessionFile() const;
	void RemoveSessionFile() const;

	bool ValidateRequestSecurity(const FHttpServerRequest& Request, bool bRequireToken, FString& OutErrorCode, FString& OutErrorMessage) const;
	static FString SerializeCompactJson(const TSharedRef<FJsonObject>& JsonObject);
	static TSharedRef<FJsonObject> BuildEnvelope(const FAgentBridgeResult& Result, const FString& ToolName, double DurationMs);
	static FString GenerateSessionToken();

	FAgentBridgeRegistry& Registry;
	FAgentBridgeJobManager& JobManager;
	TSharedPtr<IHttpRouter> HttpRouter;
	TArray<FHttpRouteHandle> RouteHandles;
	uint32 ListenPort = 0;
	FString SessionToken;
	FString SessionFilePath;
	bool bRunning = false;
};

// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "AgentBridgeAuditCommandlet.generated.h"

/**
 * 无头离线审计与快照导出 Commandlet：
 * UE4Editor-Cmd.exe <Project.uproject> -run=AgentBridgeAudit -Mode=snapshot|list -PathPrefix=/Game -Output=... -NullRHI -unattended
 */
UCLASS()
class UAgentBridgeAuditCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UAgentBridgeAuditCommandlet();
	virtual int32 Main(const FString& Params) override;
};

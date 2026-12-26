// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "AgentBridgeTypes.h"

/**
 * 所有内置与宿主项目扩展工具实现的统一接口。
 * Execute 始终在 UE GameThread 上调用。
 */
class UE427AGENTBRIDGE_API IAgentBridgeTool
{
public:
	virtual ~IAgentBridgeTool() = default;

	virtual const FAgentBridgeToolSpec& GetSpec() const = 0;
	virtual FAgentBridgeResult Execute(const TSharedRef<FJsonObject>& Params) = 0;
};

/** 便于以 Lambda 快速注册工具的轻量包装器。 */
class UE427AGENTBRIDGE_API FFunctionalAgentBridgeTool final : public IAgentBridgeTool
{
public:
	using FExecuteFn = TFunction<FAgentBridgeResult(const TSharedRef<FJsonObject>&)>;

	FFunctionalAgentBridgeTool(FAgentBridgeToolSpec InSpec, FExecuteFn InExecuteFn)
		: Spec(MoveTemp(InSpec))
		, ExecuteFn(MoveTemp(InExecuteFn))
	{
	}

	virtual const FAgentBridgeToolSpec& GetSpec() const override
	{
		return Spec;
	}

	virtual FAgentBridgeResult Execute(const TSharedRef<FJsonObject>& Params) override
	{
		return ExecuteFn ? ExecuteFn(Params) : FAgentBridgeResult::Fail(TEXT("NOT_IMPLEMENTED"), TEXT("Tool handler is empty."));
	}

private:
	FAgentBridgeToolSpec Spec;
	FExecuteFn ExecuteFn;
};

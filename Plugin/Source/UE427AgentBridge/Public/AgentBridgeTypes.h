// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/** 工具权限分级，供能力发现与外部审计使用。 */
enum class EAgentBridgePermission : uint8
{
	Read,
	Write,
	Exec
};

/** 工具允许执行的运行上下文，防止在 PIE 运行时误改持久化资产。 */
enum class EAgentBridgeContext : uint8
{
	EditorOnly,
	PieOnly,
	Any
};

/** 自描述工具元数据与参数 Schema。 */
struct UE427AGENTBRIDGE_API FAgentBridgeToolSpec
{
	FName Name;
	FString Category;
	FString Description;
	EAgentBridgePermission Permission = EAgentBridgePermission::Read;
	EAgentBridgeContext Context = EAgentBridgeContext::Any;
	/** 标准 JSON Schema 对象字符串，描述输入参数结构。 */
	FString InputSchemaJson = TEXT("{\"type\":\"object\",\"properties\":{}}");
};

/** 工具执行的统一结果信封。 */
struct UE427AGENTBRIDGE_API FAgentBridgeResult
{
	bool bOk = true;
	TSharedPtr<FJsonObject> Data;
	TArray<FString> Warnings;
	FString ErrorCode;
	FString ErrorMessage;
	FString TransactionId;

	static FAgentBridgeResult Success(const TSharedRef<FJsonObject>& InData, const FString& InTransactionId = FString())
	{
		FAgentBridgeResult Result;
		Result.bOk = true;
		Result.Data = InData;
		Result.TransactionId = InTransactionId;
		return Result;
	}

	static FAgentBridgeResult Fail(const FString& InErrorCode, const FString& InErrorMessage)
	{
		FAgentBridgeResult Result;
		Result.bOk = false;
		Result.ErrorCode = InErrorCode;
		Result.ErrorMessage = InErrorMessage;
		return Result;
	}
};

inline const TCHAR* AgentBridgePermissionToString(EAgentBridgePermission Permission)
{
	switch (Permission)
	{
	case EAgentBridgePermission::Read: return TEXT("read");
	case EAgentBridgePermission::Write: return TEXT("write");
	case EAgentBridgePermission::Exec: return TEXT("exec");
	default: return TEXT("read");
	}
}

inline const TCHAR* AgentBridgeContextToString(EAgentBridgeContext Context)
{
	switch (Context)
	{
	case EAgentBridgeContext::EditorOnly: return TEXT("editor_only");
	case EAgentBridgeContext::PieOnly: return TEXT("pie_only");
	case EAgentBridgeContext::Any: return TEXT("any");
	default: return TEXT("any");
	}
}

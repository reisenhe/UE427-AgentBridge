// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Core/AgentBridgeRegistry.h"

#include "Editor.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool FAgentBridgeRegistry::RegisterTool(const TSharedRef<IAgentBridgeTool>& Tool)
{
	const FName ToolName = Tool->GetSpec().Name;
	if (ToolName.IsNone())
	{
		return false;
	}

	FScopeLock Lock(&Mutex);
	Tools.Add(ToolName, Tool);
	return true;
}

bool FAgentBridgeRegistry::UnregisterTool(FName ToolName)
{
	FScopeLock Lock(&Mutex);
	return Tools.Remove(ToolName) > 0;
}

TSharedPtr<IAgentBridgeTool> FAgentBridgeRegistry::FindTool(FName ToolName) const
{
	FScopeLock Lock(&Mutex);
	if (const TSharedRef<IAgentBridgeTool>* Found = Tools.Find(ToolName))
	{
		return *Found;
	}
	return nullptr;
}

TArray<FString> FAgentBridgeRegistry::GetSortedToolNames() const
{
	FScopeLock Lock(&Mutex);
	TArray<FString> Names;
	Names.Reserve(Tools.Num());
	for (const TPair<FName, TSharedRef<IAgentBridgeTool>>& Pair : Tools)
	{
		Names.Add(Pair.Key.ToString());
	}
	Names.Sort();
	return Names;
}

TArray<TSharedPtr<FJsonValue>> FAgentBridgeRegistry::BuildCapabilitiesJson() const
{
	TArray<TSharedRef<IAgentBridgeTool>> Snapshot;
	{
		FScopeLock Lock(&Mutex);
		for (const TPair<FName, TSharedRef<IAgentBridgeTool>>& Pair : Tools)
		{
			Snapshot.Add(Pair.Value);
		}
	}

	Snapshot.Sort([](const TSharedRef<IAgentBridgeTool>& A, const TSharedRef<IAgentBridgeTool>& B)
	{
		return A->GetSpec().Name.ToString() < B->GetSpec().Name.ToString();
	});

	TArray<TSharedPtr<FJsonValue>> OutArray;
	OutArray.Reserve(Snapshot.Num());
	for (const TSharedRef<IAgentBridgeTool>& Tool : Snapshot)
	{
		const FAgentBridgeToolSpec& Spec = Tool->GetSpec();
		TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetStringField(TEXT("name"), Spec.Name.ToString());
		Item->SetStringField(TEXT("category"), Spec.Category);
		Item->SetStringField(TEXT("description"), Spec.Description);
		Item->SetStringField(TEXT("permission"), AgentBridgePermissionToString(Spec.Permission));
		Item->SetStringField(TEXT("context"), AgentBridgeContextToString(Spec.Context));

		TSharedPtr<FJsonObject> SchemaObj;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Spec.InputSchemaJson);
		if (FJsonSerializer::Deserialize(Reader, SchemaObj) && SchemaObj.IsValid())
		{
			Item->SetObjectField(TEXT("inputSchema"), SchemaObj);
		}
		else
		{
			TSharedRef<FJsonObject> Fallback = MakeShared<FJsonObject>();
			Fallback->SetStringField(TEXT("type"), TEXT("object"));
			Fallback->SetObjectField(TEXT("properties"), MakeShared<FJsonObject>());
			Item->SetObjectField(TEXT("inputSchema"), Fallback);
		}

		OutArray.Add(MakeShared<FJsonValueObject>(Item));
	}

	return OutArray;
}

FAgentBridgeResult FAgentBridgeRegistry::ExecuteTool(FName ToolName, const TSharedRef<FJsonObject>& Params, double& OutDurationMs) const
{
	const double StartSec = FPlatformTime::Seconds();
	const TSharedPtr<IAgentBridgeTool> Tool = FindTool(ToolName);
	if (!Tool.IsValid())
	{
		OutDurationMs = (FPlatformTime::Seconds() - StartSec) * 1000.0;
		return FAgentBridgeResult::Fail(TEXT("TOOL_NOT_FOUND"), FString::Printf(TEXT("Tool not registered: %s"), *ToolName.ToString()));
	}

	const bool bInPie = (GEditor != nullptr && GEditor->IsPlaySessionInProgress());
	const EAgentBridgeContext Ctx = Tool->GetSpec().Context;
	if (Ctx == EAgentBridgeContext::EditorOnly && bInPie)
	{
		OutDurationMs = (FPlatformTime::Seconds() - StartSec) * 1000.0;
		return FAgentBridgeResult::Fail(TEXT("PIE_ACTIVE"), TEXT("This tool modifies editor/persistent state and cannot run while PIE is active. Stop PIE first."));
	}
	if (Ctx == EAgentBridgeContext::PieOnly && !bInPie)
	{
		OutDurationMs = (FPlatformTime::Seconds() - StartSec) * 1000.0;
		return FAgentBridgeResult::Fail(TEXT("PIE_NOT_ACTIVE"), TEXT("This tool requires an active PIE session."));
	}

	FAgentBridgeResult Result = Tool->Execute(Params);
	OutDurationMs = (FPlatformTime::Seconds() - StartSec) * 1000.0;
	return Result;
}

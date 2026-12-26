// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Commandlets/AgentBridgeAuditCommandlet.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Core/AgentBridgeJsonUtils.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Tools/AssetTools.h"

DEFINE_LOG_CATEGORY_STATIC(LogAgentBridgeAudit, Log, All);

UAgentBridgeAuditCommandlet::UAgentBridgeAuditCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

int32 UAgentBridgeAuditCommandlet::Main(const FString& Params)
{
	FString Mode = TEXT("snapshot");
	FString PathPrefix = TEXT("/Game");
	FString ClassFilter;
	FString OutputPath;
	FString SummaryOutputPath;
	FParse::Value(*Params, TEXT("Mode="), Mode);
	FParse::Value(*Params, TEXT("PathPrefix="), PathPrefix);
	FParse::Value(*Params, TEXT("ClassFilter="), ClassFilter);
	FParse::Value(*Params, TEXT("Output="), OutputPath);
	FParse::Value(*Params, TEXT("SummaryOutput="), SummaryOutputPath);
	const bool bIncludeTangents = FParse::Param(*Params, TEXT("IncludeTangents"));

	if (OutputPath.IsEmpty())
	{
		OutputPath = FPaths::ConvertRelativePathToFull(
			FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentBridge"), TEXT("Snapshots"), TEXT("audit_output.json")));
	}

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	AssetRegistry.SearchAllAssets(true);

	TSharedRef<FJsonObject> Summary = MakeShared<FJsonObject>();
	if (Mode.Equals(TEXT("snapshot"), ESearchCase::IgnoreCase))
	{
		FString Err;
		if (!AgentBridgeAssetTools::ExportDataAssetSnapshotToFile(PathPrefix, ClassFilter, OutputPath, bIncludeTangents, Summary, Err))
		{
			UE_LOG(LogAgentBridgeAudit, Error, TEXT("Snapshot export failed: %s"), *Err);
			return 1;
		}
	}
	else if (Mode.Equals(TEXT("list"), ESearchCase::IgnoreCase))
	{
		FString CleanPrefix = PathPrefix;
		while (CleanPrefix.Len() > 1 && CleanPrefix.EndsWith(TEXT("/")))
		{
			CleanPrefix.LeftChopInline(1);
		}
		TArray<FAssetData> Assets;
		AssetRegistry.GetAssetsByPath(FName(*CleanPrefix), Assets, true);
		Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.ObjectPath.ToString() < B.ObjectPath.ToString(); });

		TArray<TSharedPtr<FJsonValue>> Items;
		for (const FAssetData& Asset : Assets)
		{
			if (!ClassFilter.IsEmpty() && !Asset.AssetClass.ToString().Contains(ClassFilter, ESearchCase::IgnoreCase))
			{
				continue;
			}
			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("path"), Asset.PackageName.ToString());
			Item->SetStringField(TEXT("name"), Asset.AssetName.ToString());
			Item->SetStringField(TEXT("class"), Asset.AssetClass.ToString());
			Items.Add(MakeShared<FJsonValueObject>(Item));
		}

		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetStringField(TEXT("path_prefix"), CleanPrefix);
		Root->SetNumberField(TEXT("total"), Items.Num());
		Root->SetArrayField(TEXT("items"), Items);

		IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutputPath), true);
		if (!FFileHelper::SaveStringToFile(AgentBridgeJsonUtils::ToPrettyJsonString(Root), *OutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			UE_LOG(LogAgentBridgeAudit, Error, TEXT("Failed to write asset list to %s"), *OutputPath);
			return 1;
		}

		Summary->SetStringField(TEXT("output_path"), FPaths::ConvertRelativePathToFull(OutputPath));
		Summary->SetStringField(TEXT("path_prefix"), CleanPrefix);
		Summary->SetNumberField(TEXT("total"), Items.Num());
	}
	else
	{
		UE_LOG(LogAgentBridgeAudit, Error, TEXT("Unsupported Mode: %s (expected snapshot or list)"), *Mode);
		return 1;
	}

	if (!SummaryOutputPath.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(SummaryOutputPath), true);
		FFileHelper::SaveStringToFile(AgentBridgeJsonUtils::ToCompactJsonString(Summary), *SummaryOutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	UE_LOG(LogAgentBridgeAudit, Display, TEXT("AgentBridgeAudit finished (%s): %s"), *Mode, *OutputPath);
	return 0;
}

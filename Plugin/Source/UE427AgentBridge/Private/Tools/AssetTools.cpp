// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Tools/AssetTools.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Components/ActorComponent.h"
#include "Components/SceneComponent.h"
#include "Core/AgentBridgeJsonUtils.h"
#include "Core/AgentBridgeRegistry.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/DataAsset.h"
#include "Engine/DataTable.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "FileHelpers.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "ScopedTransaction.h"
#include "UObject/Package.h"

namespace AgentBridgeAssetTools
{
	namespace Internal
	{
		static FString SanitizePackagePathPrefix(const FString& InPrefix)
		{
			FString Prefix = InPrefix.TrimStartAndEnd();
			if (Prefix.IsEmpty())
			{
				return TEXT("/Game");
			}
			while (Prefix.Len() > 1 && Prefix.EndsWith(TEXT("/")))
			{
				Prefix.LeftChopInline(1);
			}
			return Prefix;
		}

		static bool MatchesClassFilter(const FAssetData& Asset, const FString& ClassFilter)
		{
			if (ClassFilter.IsEmpty())
			{
				return true;
			}
			const FString AssetClass = Asset.AssetClass.ToString();
			if (AssetClass.Equals(ClassFilter, ESearchCase::IgnoreCase) || AssetClass.Contains(ClassFilter, ESearchCase::IgnoreCase))
			{
				return true;
			}
			return false;
		}

		static FAgentBridgeResult HandleAssetList(const TSharedRef<FJsonObject>& Params)
		{
			FString PathPrefix = TEXT("/Game");
			Params->TryGetStringField(TEXT("path_prefix"), PathPrefix);
			PathPrefix = SanitizePackagePathPrefix(PathPrefix);

			FString ClassFilter;
			Params->TryGetStringField(TEXT("class_filter"), ClassFilter);
			FString NameContains;
			Params->TryGetStringField(TEXT("name_contains"), NameContains);

			int32 Limit = 50;
			double LimitNum = 50.0;
			if (Params->TryGetNumberField(TEXT("limit"), LimitNum))
			{
				Limit = FMath::Clamp(static_cast<int32>(LimitNum), 1, 200);
			}
			int32 Offset = 0;
			double OffsetNum = 0.0;
			if (Params->TryGetNumberField(TEXT("offset"), OffsetNum))
			{
				Offset = FMath::Max(0, static_cast<int32>(OffsetNum));
			}

			IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
			TArray<FAssetData> AllAssets;
			AssetRegistry.GetAssetsByPath(FName(*PathPrefix), AllAssets, true);

			TArray<FAssetData> Filtered;
			for (const FAssetData& Asset : AllAssets)
			{
				if (!MatchesClassFilter(Asset, ClassFilter))
				{
					continue;
				}
				if (!NameContains.IsEmpty() && !Asset.AssetName.ToString().Contains(NameContains, ESearchCase::IgnoreCase) && !Asset.ObjectPath.ToString().Contains(NameContains, ESearchCase::IgnoreCase))
				{
					continue;
				}
				Filtered.Add(Asset);
			}

			Filtered.Sort([](const FAssetData& A, const FAssetData& B)
			{
				return A.ObjectPath.ToString() < B.ObjectPath.ToString();
			});

			TArray<TSharedPtr<FJsonValue>> Items;
			const int32 EndIdx = FMath::Min(Filtered.Num(), Offset + Limit);
			for (int32 i = Offset; i < EndIdx; ++i)
			{
				const FAssetData& Asset = Filtered[i];
				TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
				Item->SetStringField(TEXT("path"), Asset.PackageName.ToString());
				Item->SetStringField(TEXT("object_path"), Asset.ObjectPath.ToString());
				Item->SetStringField(TEXT("name"), Asset.AssetName.ToString());
				Item->SetStringField(TEXT("class"), Asset.AssetClass.ToString());
				Items.Add(MakeShared<FJsonValueObject>(Item));
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("path_prefix"), PathPrefix);
			Data->SetNumberField(TEXT("total"), Filtered.Num());
			Data->SetNumberField(TEXT("offset"), Offset);
			Data->SetNumberField(TEXT("returned"), Items.Num());
			Data->SetBoolField(TEXT("truncated"), EndIdx < Filtered.Num());
			Data->SetArrayField(TEXT("items"), Items);
			return FAgentBridgeResult::Success(Data);
		}

		static FAgentBridgeResult HandleGetDependencies(const TSharedRef<FJsonObject>& Params)
		{
			FString AssetPath;
			if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("asset_path is required."));
			}

			bool bIncludeReferencers = true;
			Params->TryGetBoolField(TEXT("include_referencers"), bIncludeReferencers);
			int32 Limit = 100;
			double LimitNum = 100.0;
			if (Params->TryGetNumberField(TEXT("limit"), LimitNum))
			{
				Limit = FMath::Clamp(static_cast<int32>(LimitNum), 1, 500);
			}

			const FString PackagePath = FPackageName::ObjectPathToPackageName(AssetPath);
			IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

			TArray<FName> Deps;
			AssetRegistry.GetDependencies(FName(*PackagePath), Deps, UE::AssetRegistry::EDependencyCategory::Package);
			Deps.Sort([](const FName& A, const FName& B) { return A.ToString() < B.ToString(); });

			TArray<TSharedPtr<FJsonValue>> DepValues;
			for (int32 i = 0; i < FMath::Min(Deps.Num(), Limit); ++i)
			{
				DepValues.Add(MakeShared<FJsonValueString>(Deps[i].ToString()));
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("package"), PackagePath);
			Data->SetNumberField(TEXT("dependencies_total"), Deps.Num());
			Data->SetBoolField(TEXT("dependencies_truncated"), Deps.Num() > Limit);
			Data->SetArrayField(TEXT("dependencies"), DepValues);

			if (bIncludeReferencers)
			{
				TArray<FName> Refs;
				AssetRegistry.GetReferencers(FName(*PackagePath), Refs, UE::AssetRegistry::EDependencyCategory::Package);
				Refs.Sort([](const FName& A, const FName& B) { return A.ToString() < B.ToString(); });

				TArray<TSharedPtr<FJsonValue>> RefValues;
				for (int32 i = 0; i < FMath::Min(Refs.Num(), Limit); ++i)
				{
					RefValues.Add(MakeShared<FJsonValueString>(Refs[i].ToString()));
				}
				Data->SetNumberField(TEXT("referencers_total"), Refs.Num());
				Data->SetBoolField(TEXT("referencers_truncated"), Refs.Num() > Limit);
				Data->SetArrayField(TEXT("referencers"), RefValues);
			}

			return FAgentBridgeResult::Success(Data);
		}

		static FAgentBridgeResult HandleInspect(const TSharedRef<FJsonObject>& Params)
		{
			FString AssetPath;
			if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("asset_path is required."));
			}

			TSet<FString> FieldWhitelist;
			const TArray<TSharedPtr<FJsonValue>>* FieldsArr = nullptr;
			if (Params->TryGetArrayField(TEXT("fields"), FieldsArr) && FieldsArr != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Val : *FieldsArr)
				{
					if (Val.IsValid() && Val->Type == EJson::String && !Val->AsString().IsEmpty())
					{
						FieldWhitelist.Add(Val->AsString());
					}
				}
			}

			bool bExcludeDefaults = false;
			Params->TryGetBoolField(TEXT("exclude_defaults"), bExcludeDefaults);
			bool bIncludeTangents = false;
			Params->TryGetBoolField(TEXT("include_tangents"), bIncludeTangents);
			FString ComponentName;
			Params->TryGetStringField(TEXT("component"), ComponentName);

			FString LoadErr;
			UObject* Asset = AgentBridgeJsonUtils::LoadAssetOrObject(AssetPath, LoadErr);
			if (Asset == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("ASSET_NOT_FOUND"), LoadErr);
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("asset_path"), Asset->GetPathName());
			Data->SetStringField(TEXT("class"), Asset->GetClass()->GetPathName());
			Data->SetBoolField(TEXT("is_dirty"), Asset->GetOutermost() ? Asset->GetOutermost()->IsDirty() : false);

			if (!ComponentName.IsEmpty())
			{
				FString CompErr;
				UActorComponent* Comp = AgentBridgeJsonUtils::FindSubComponentByName(Asset, ComponentName, CompErr);
				if (Comp == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("COMPONENT_NOT_FOUND"), CompErr);
				}
				Data->SetStringField(TEXT("component"), Comp->GetName());
				Data->SetStringField(TEXT("component_class"), Comp->GetClass()->GetPathName());
				Data->SetObjectField(TEXT("properties"), AgentBridgeJsonUtils::ExportObjectProperties(Comp, FieldWhitelist, bExcludeDefaults, bIncludeTangents));
				return FAgentBridgeResult::Success(Data);
			}

			if (UDataTable* DataTable = Cast<UDataTable>(Asset))
			{
				Data->SetStringField(TEXT("row_struct"), DataTable->GetRowStruct() ? DataTable->GetRowStruct()->GetPathName() : FString());
				Data->SetObjectField(TEXT("rows"), AgentBridgeJsonUtils::ExportDataTableRows(DataTable, bIncludeTangents));
			}
			else if (UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(Asset))
			{
				Data->SetStringField(TEXT("parent"), MIC->Parent ? MIC->Parent->GetPathName() : FString());
				Data->SetObjectField(TEXT("material_parameters"), AgentBridgeJsonUtils::ExportMaterialInstanceParameters(MIC));
			}
			else
			{
				if (UBlueprint* Bp = Cast<UBlueprint>(Asset))
				{
					Data->SetStringField(TEXT("generated_class"), Bp->GeneratedClass ? Bp->GeneratedClass->GetPathName() : FString());
				}
				const TArray<TSharedPtr<FJsonValue>> Comps = AgentBridgeJsonUtils::ListSubComponents(Asset);
				if (Comps.Num() > 0)
				{
					Data->SetArrayField(TEXT("components"), Comps);
				}
				Data->SetObjectField(TEXT("properties"), AgentBridgeJsonUtils::ExportObjectProperties(Asset, FieldWhitelist, bExcludeDefaults, bIncludeTangents));
			}

			return FAgentBridgeResult::Success(Data);
		}

		static TSharedRef<FJsonObject> CompileBlueprintWithReport(UBlueprint* Blueprint)
		{
			FCompilerResultsLog Results;
			Results.bSilentMode = true;
			FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::None, &Results);

			TArray<TSharedPtr<FJsonValue>> MessagesArr;
			TSet<FString> SeenMessages;
			for (int32 i = 0; i < Results.Messages.Num() && MessagesArr.Num() < 20; ++i)
			{
				const TSharedRef<FTokenizedMessage>& Msg = Results.Messages[i];
				const EMessageSeverity::Type Sev = Msg->GetSeverity();
				if (Sev == EMessageSeverity::Error || Sev == EMessageSeverity::Warning || Sev == EMessageSeverity::PerformanceWarning)
				{
					const FString Text = Msg->ToText().ToString();
					if (!SeenMessages.Contains(Text))
					{
						SeenMessages.Add(Text);
						MessagesArr.Add(MakeShared<FJsonValueString>(Text));
					}
				}
			}

			TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
			Report->SetNumberField(TEXT("num_errors"), Results.NumErrors);
			Report->SetNumberField(TEXT("num_warnings"), Results.NumWarnings);
			Report->SetBoolField(TEXT("up_to_date"), Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings);
			if (MessagesArr.Num() > 0)
			{
				Report->SetArrayField(TEXT("messages"), MessagesArr);
			}
			return Report;
		}

		static FAgentBridgeResult HandleCreateDataAsset(const TSharedRef<FJsonObject>& Params)
		{
			FString ClassPath;
			FString AssetPath;
			if (!Params->TryGetStringField(TEXT("class_path"), ClassPath) || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("class_path and asset_path are required."));
			}

			FString ClassErr;
			UClass* AssetClass = AgentBridgeJsonUtils::ResolveClassByPathOrName(ClassPath, ClassErr);
			if (AssetClass == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("CLASS_NOT_FOUND"), ClassErr);
			}
			if (!AssetClass->IsChildOf(UDataAsset::StaticClass()) || AssetClass->HasAnyClassFlags(CLASS_Abstract))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_CLASS"), FString::Printf(TEXT("Class %s must be a concrete subclass of UDataAsset."), *AssetClass->GetName()));
			}

			const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
			const FString AssetName = FPackageName::GetLongPackageAssetName(PackageName);
			if (!FPackageName::IsValidLongPackageName(PackageName) || AssetName.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_PATH"), FString::Printf(TEXT("Invalid package path: %s"), *AssetPath));
			}

			const FString FullObjectPath = FString::Printf(TEXT("%s.%s"), *PackageName, *AssetName);
			if (StaticLoadObject(UObject::StaticClass(), nullptr, *FullObjectPath) != nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("ASSET_EXISTS"), FString::Printf(TEXT("Asset already exists: %s"), *FullObjectPath));
			}

			bool bSave = false;
			Params->TryGetBoolField(TEXT("save"), bSave);

			const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("AgentBridge: Create %s"), *AssetName)));
			UPackage* Package = CreatePackage(*PackageName);
			if (Package == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("CREATE_PACKAGE_FAILED"), FString::Printf(TEXT("Failed to create package: %s"), *PackageName));
			}

			UDataAsset* NewAsset = NewObject<UDataAsset>(Package, AssetClass, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
			if (NewAsset == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("CREATE_ASSET_FAILED"), TEXT("NewObject<UDataAsset> returned null."));
			}

			TArray<FString> ChangedFields;
			TArray<FString> Warnings;
			const TSharedPtr<FJsonObject>* InitialProps = nullptr;
			if (Params->TryGetObjectField(TEXT("properties"), InitialProps) && InitialProps != nullptr && InitialProps->IsValid())
			{
				FString PatchErr;
				if (!AgentBridgeJsonUtils::PatchObjectProperties(NewAsset, InitialProps->ToSharedRef(), ChangedFields, Warnings, PatchErr))
				{
					return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
				}
			}

			FAssetRegistryModule::AssetCreated(NewAsset);
			NewAsset->MarkPackageDirty();

			FString SavedFile;
			bool bSavedOk = false;
			if (bSave)
			{
				FString SaveErr;
				bSavedOk = AgentBridgeJsonUtils::SavePackageToDisk(Package, SavedFile, SaveErr);
				if (!bSavedOk)
				{
					return FAgentBridgeResult::Fail(TEXT("SAVE_FAILED"), SaveErr);
				}
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
			Data->SetStringField(TEXT("class"), AssetClass->GetPathName());
			Data->SetBoolField(TEXT("saved"), bSavedOk);
			if (!SavedFile.IsEmpty())
			{
				Data->SetStringField(TEXT("saved_file"), SavedFile);
			}
			TArray<TSharedPtr<FJsonValue>> ChangedArr;
			for (const FString& F : ChangedFields) ChangedArr.Add(MakeShared<FJsonValueString>(F));
			Data->SetArrayField(TEXT("changed_fields"), ChangedArr);

			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TEXT("create_data_asset"));
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandleCreateMaterialInstance(const TSharedRef<FJsonObject>& Params)
		{
			FString ParentPath;
			FString AssetPath;
			if (!Params->TryGetStringField(TEXT("parent_material"), ParentPath) || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("parent_material and asset_path are required."));
			}

			FString LoadErr;
			UMaterialInterface* ParentMat = Cast<UMaterialInterface>(AgentBridgeJsonUtils::LoadAssetOrObject(ParentPath, LoadErr));
			if (ParentMat == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("PARENT_NOT_FOUND"), LoadErr.IsEmpty() ? TEXT("parent_material must resolve to a UMaterialInterface.") : LoadErr);
			}

			const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
			const FString AssetName = FPackageName::GetLongPackageAssetName(PackageName);
			if (!FPackageName::IsValidLongPackageName(PackageName) || AssetName.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_PATH"), FString::Printf(TEXT("Invalid package path: %s"), *AssetPath));
			}

			bool bSave = false;
			Params->TryGetBoolField(TEXT("save"), bSave);
			bool bReuseIfExists = false;
			Params->TryGetBoolField(TEXT("reuse_if_exists"), bReuseIfExists);

			const FString FullObjectPath = FString::Printf(TEXT("%s.%s"), *PackageName, *AssetName);
			UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(StaticLoadObject(UMaterialInstanceConstant::StaticClass(), nullptr, *FullObjectPath));
			if (MIC != nullptr && !bReuseIfExists)
			{
				return FAgentBridgeResult::Fail(TEXT("ASSET_EXISTS"), FString::Printf(TEXT("MaterialInstance already exists: %s"), *FullObjectPath));
			}

			TArray<FString> ChangedFields;
			TArray<FString> Warnings;
			const bool bCreatedNew = (MIC == nullptr);
			{
				const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("AgentBridge: Create MaterialInstance %s"), *AssetName)));
				if (bCreatedNew)
				{
					UPackage* Package = CreatePackage(*PackageName);
					if (Package == nullptr)
					{
						return FAgentBridgeResult::Fail(TEXT("CREATE_PACKAGE_FAILED"), FString::Printf(TEXT("Failed to create package: %s"), *PackageName));
					}
					MIC = NewObject<UMaterialInstanceConstant>(Package, UMaterialInstanceConstant::StaticClass(), FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
					if (MIC == nullptr)
					{
						return FAgentBridgeResult::Fail(TEXT("CREATE_ASSET_FAILED"), TEXT("NewObject<UMaterialInstanceConstant> returned null."));
					}
				}
				else
				{
					MIC->Modify();
				}

				MIC->SetParentEditorOnly(ParentMat);

				TSharedRef<FJsonObject> ParamPatch = MakeShared<FJsonObject>();
				const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
				if (Params->TryGetObjectField(TEXT("scalar_parameters"), ObjPtr) && ObjPtr != nullptr && ObjPtr->IsValid())
				{
					ParamPatch->SetObjectField(TEXT("scalar_parameters"), *ObjPtr);
				}
				if (Params->TryGetObjectField(TEXT("vector_parameters"), ObjPtr) && ObjPtr != nullptr && ObjPtr->IsValid())
				{
					ParamPatch->SetObjectField(TEXT("vector_parameters"), *ObjPtr);
				}
				if (Params->TryGetObjectField(TEXT("texture_parameters"), ObjPtr) && ObjPtr != nullptr && ObjPtr->IsValid())
				{
					ParamPatch->SetObjectField(TEXT("texture_parameters"), *ObjPtr);
				}

				if (ParamPatch->Values.Num() > 0)
				{
					FString PatchErr;
					if (!AgentBridgeJsonUtils::PatchObjectProperties(MIC, ParamPatch, ChangedFields, Warnings, PatchErr))
					{
						return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
					}
				}
				else
				{
					MIC->PostEditChange();
				}

				if (bCreatedNew)
				{
					FAssetRegistryModule::AssetCreated(MIC);
				}
				MIC->MarkPackageDirty();
			}

			FString SavedFile;
			bool bSavedOk = false;
			if (bSave)
			{
				FString SaveErr;
				bSavedOk = AgentBridgeJsonUtils::SavePackageToDisk(MIC->GetOutermost(), SavedFile, SaveErr);
				if (!bSavedOk)
				{
					return FAgentBridgeResult::Fail(TEXT("SAVE_FAILED"), SaveErr);
				}
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("asset_path"), MIC->GetPathName());
			Data->SetStringField(TEXT("parent"), ParentMat->GetPathName());
			Data->SetBoolField(TEXT("created"), bCreatedNew);
			Data->SetBoolField(TEXT("saved"), bSavedOk);
			if (!SavedFile.IsEmpty())
			{
				Data->SetStringField(TEXT("saved_file"), SavedFile);
			}
			Data->SetObjectField(TEXT("material_parameters"), AgentBridgeJsonUtils::ExportMaterialInstanceParameters(MIC));
			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TEXT("create_material_instance"));
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandlePatchProperties(const TSharedRef<FJsonObject>& Params)
		{
			FString AssetPath;
			const TSharedPtr<FJsonObject>* PropertiesObj = nullptr;
			if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || !Params->TryGetObjectField(TEXT("properties"), PropertiesObj) || PropertiesObj == nullptr || !PropertiesObj->IsValid())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("asset_path and properties object are required."));
			}

			FString LoadErr;
			UObject* Asset = AgentBridgeJsonUtils::LoadAssetOrObject(AssetPath, LoadErr);
			if (Asset == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("ASSET_NOT_FOUND"), LoadErr);
			}

			bool bSave = false;
			Params->TryGetBoolField(TEXT("save"), bSave);
			bool bCompileBlueprint = true;
			Params->TryGetBoolField(TEXT("compile_blueprint"), bCompileBlueprint);
			FString ComponentName;
			Params->TryGetStringField(TEXT("component"), ComponentName);
			FString TxLabel = FString::Printf(TEXT("AgentBridge: Patch %s"), *Asset->GetName());
			Params->TryGetStringField(TEXT("transaction_label"), TxLabel);

			UObject* PatchTarget = Asset;
			if (!ComponentName.IsEmpty())
			{
				FString CompErr;
				UActorComponent* Comp = AgentBridgeJsonUtils::FindSubComponentByName(Asset, ComponentName, CompErr);
				if (Comp == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("COMPONENT_NOT_FOUND"), CompErr);
				}
				PatchTarget = Comp;
			}

			TArray<FString> ChangedFields;
			TArray<FString> Warnings;
			TSharedPtr<FJsonObject> CompileReport;
			{
				const FScopedTransaction Transaction(FText::FromString(TxLabel));
				FString PatchErr;
				if (!AgentBridgeJsonUtils::PatchObjectProperties(PatchTarget, PropertiesObj->ToSharedRef(), ChangedFields, Warnings, PatchErr))
				{
					return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
				}
				Asset->MarkPackageDirty();

				if (UBlueprint* Bp = Cast<UBlueprint>(Asset))
				{
					FBlueprintEditorUtils::MarkBlueprintAsModified(Bp);
					if (bCompileBlueprint)
					{
						CompileReport = CompileBlueprintWithReport(Bp);
					}
				}
			}

			FString SavedFile;
			bool bSavedOk = false;
			if (bSave)
			{
				FString SaveErr;
				bSavedOk = AgentBridgeJsonUtils::SavePackageToDisk(Asset->GetOutermost(), SavedFile, SaveErr);
				if (!bSavedOk)
				{
					return FAgentBridgeResult::Fail(TEXT("SAVE_FAILED"), SaveErr);
				}
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("asset_path"), Asset->GetPathName());
			if (!ComponentName.IsEmpty())
			{
				Data->SetStringField(TEXT("component"), PatchTarget->GetName());
			}
			Data->SetBoolField(TEXT("dirty"), Asset->GetOutermost() ? Asset->GetOutermost()->IsDirty() : false);
			Data->SetBoolField(TEXT("saved"), bSavedOk);
			if (!SavedFile.IsEmpty())
			{
				Data->SetStringField(TEXT("saved_file"), SavedFile);
			}
			if (CompileReport.IsValid())
			{
				Data->SetObjectField(TEXT("blueprint_compile"), CompileReport);
			}
			TArray<TSharedPtr<FJsonValue>> ChangedArr;
			for (const FString& F : ChangedFields) ChangedArr.Add(MakeShared<FJsonValueString>(F));
			Data->SetArrayField(TEXT("changed_fields"), ChangedArr);

			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TxLabel);
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandleCreateBlueprint(const TSharedRef<FJsonObject>& Params)
		{
			FString ParentClassPath;
			FString AssetPath;
			if (!Params->TryGetStringField(TEXT("parent_class"), ParentClassPath) || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("parent_class and asset_path are required."));
			}

			FString ClassErr;
			UClass* ParentClass = AgentBridgeJsonUtils::ResolveClassByPathOrName(ParentClassPath, ClassErr);
			if (ParentClass == nullptr || !FKismetEditorUtilities::CanCreateBlueprintOfClass(ParentClass))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_CLASS"), ClassErr.IsEmpty() ? FString::Printf(TEXT("Cannot create Blueprint subclass of %s."), *ParentClassPath) : ClassErr);
			}

			const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
			const FString AssetName = FPackageName::GetLongPackageAssetName(PackageName);
			if (!FPackageName::IsValidLongPackageName(PackageName) || AssetName.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_PATH"), FString::Printf(TEXT("Invalid package path: %s"), *AssetPath));
			}

			const FString FullObjectPath = FString::Printf(TEXT("%s.%s"), *PackageName, *AssetName);
			if (StaticLoadObject(UObject::StaticClass(), nullptr, *FullObjectPath) != nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("ASSET_EXISTS"), FString::Printf(TEXT("Asset already exists: %s"), *FullObjectPath));
			}

			bool bSave = false;
			Params->TryGetBoolField(TEXT("save"), bSave);

			TArray<FString> ChangedFields;
			TArray<FString> Warnings;
			UBlueprint* NewBlueprint = nullptr;
			TSharedPtr<FJsonObject> CompileReport;
			{
				const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("AgentBridge: Create Blueprint %s"), *AssetName)));
				UPackage* Package = CreatePackage(*PackageName);
				if (Package == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("CREATE_PACKAGE_FAILED"), FString::Printf(TEXT("Failed to create package: %s"), *PackageName));
				}

				NewBlueprint = FKismetEditorUtilities::CreateBlueprint(
					ParentClass,
					Package,
					FName(*AssetName),
					BPTYPE_Normal,
					UBlueprint::StaticClass(),
					UBlueprintGeneratedClass::StaticClass());
				if (NewBlueprint == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("CREATE_BLUEPRINT_FAILED"), TEXT("FKismetEditorUtilities::CreateBlueprint returned null."));
				}

				const TSharedPtr<FJsonObject>* InitialProps = nullptr;
				if (Params->TryGetObjectField(TEXT("properties"), InitialProps) && InitialProps != nullptr && InitialProps->IsValid())
				{
					FString PatchErr;
					if (!AgentBridgeJsonUtils::PatchObjectProperties(NewBlueprint, InitialProps->ToSharedRef(), ChangedFields, Warnings, PatchErr))
					{
						return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
					}
				}

				CompileReport = CompileBlueprintWithReport(NewBlueprint);
				FAssetRegistryModule::AssetCreated(NewBlueprint);
				NewBlueprint->MarkPackageDirty();
			}

			FString SavedFile;
			bool bSavedOk = false;
			if (bSave)
			{
				FString SaveErr;
				bSavedOk = AgentBridgeJsonUtils::SavePackageToDisk(NewBlueprint->GetOutermost(), SavedFile, SaveErr);
				if (!bSavedOk)
				{
					return FAgentBridgeResult::Fail(TEXT("SAVE_FAILED"), SaveErr);
				}
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("asset_path"), NewBlueprint->GetPathName());
			Data->SetStringField(TEXT("parent_class"), ParentClass->GetPathName());
			Data->SetStringField(TEXT("generated_class"), NewBlueprint->GeneratedClass ? NewBlueprint->GeneratedClass->GetPathName() : FString());
			Data->SetBoolField(TEXT("saved"), bSavedOk);
			if (!SavedFile.IsEmpty())
			{
				Data->SetStringField(TEXT("saved_file"), SavedFile);
			}
			if (CompileReport.IsValid())
			{
				Data->SetObjectField(TEXT("blueprint_compile"), CompileReport);
			}
			Data->SetArrayField(TEXT("components"), AgentBridgeJsonUtils::ListSubComponents(NewBlueprint));

			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TEXT("create_blueprint"));
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandleBlueprintAddComponent(const TSharedRef<FJsonObject>& Params)
		{
			FString AssetPath, ComponentClassPath, ComponentName;
			if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) ||
				!Params->TryGetStringField(TEXT("component_class"), ComponentClassPath) ||
				!Params->TryGetStringField(TEXT("component_name"), ComponentName))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("asset_path, component_class, and component_name are required."));
			}

			FString LoadErr;
			UBlueprint* Blueprint = Cast<UBlueprint>(AgentBridgeJsonUtils::LoadAssetOrObject(AssetPath, LoadErr));
			if (Blueprint == nullptr || Blueprint->SimpleConstructionScript == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NOT_A_BLUEPRINT"), LoadErr.IsEmpty() ? TEXT("Asset is not an Actor Blueprint with SimpleConstructionScript.") : LoadErr);
			}

			FString ClassErr;
			UClass* CompClass = AgentBridgeJsonUtils::ResolveClassByPathOrName(ComponentClassPath, ClassErr);
			if (CompClass == nullptr || !CompClass->IsChildOf(UActorComponent::StaticClass()) || CompClass->HasAnyClassFlags(CLASS_Abstract))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_COMPONENT_CLASS"), ClassErr.IsEmpty() ? TEXT("component_class must resolve to a concrete UActorComponent subclass.") : ClassErr);
			}

			if (Blueprint->SimpleConstructionScript->FindSCSNode(FName(*ComponentName)) != nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("COMPONENT_EXISTS"), FString::Printf(TEXT("SCS component '%s' already exists on %s."), *ComponentName, *Blueprint->GetName()));
			}

			FString ParentComponentName;
			Params->TryGetStringField(TEXT("parent_component"), ParentComponentName);
			bool bCompile = true;
			Params->TryGetBoolField(TEXT("compile"), bCompile);
			bool bSave = false;
			Params->TryGetBoolField(TEXT("save"), bSave);

			TArray<FString> ChangedFields;
			TArray<FString> Warnings;
			TSharedPtr<FJsonObject> CompileReport;
			USCS_Node* NewNode = nullptr;
			{
				const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("AgentBridge: Add Component %s to %s"), *ComponentName, *Blueprint->GetName())));
				Blueprint->Modify();
				Blueprint->SimpleConstructionScript->Modify();

				NewNode = Blueprint->SimpleConstructionScript->CreateNode(CompClass, FName(*ComponentName));
				if (NewNode == nullptr || NewNode->ComponentTemplate == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("CREATE_NODE_FAILED"), TEXT("SimpleConstructionScript::CreateNode returned null."));
				}

				bool bAttached = false;
				if (!ParentComponentName.IsEmpty())
				{
					if (USCS_Node* ParentScs = Blueprint->SimpleConstructionScript->FindSCSNode(FName(*ParentComponentName)))
					{
						ParentScs->AddChildNode(NewNode);
						bAttached = true;
					}
					else
					{
						FString FindErr;
						if (USceneComponent* NativeParent = Cast<USceneComponent>(AgentBridgeJsonUtils::FindSubComponentByName(Blueprint, ParentComponentName, FindErr)))
						{
							NewNode->SetParent(NativeParent);
							Blueprint->SimpleConstructionScript->AddNode(NewNode);
							bAttached = true;
						}
						else
						{
							return FAgentBridgeResult::Fail(TEXT("PARENT_COMPONENT_NOT_FOUND"), FString::Printf(TEXT("parent_component '%s' not found on %s."), *ParentComponentName, *Blueprint->GetName()));
						}
					}
				}
				if (!bAttached)
				{
					Blueprint->SimpleConstructionScript->AddNode(NewNode);
				}

				const TSharedPtr<FJsonObject>* PropsObj = nullptr;
				if (Params->TryGetObjectField(TEXT("properties"), PropsObj) && PropsObj != nullptr && PropsObj->IsValid())
				{
					FString PatchErr;
					if (!AgentBridgeJsonUtils::PatchObjectProperties(NewNode->ComponentTemplate, PropsObj->ToSharedRef(), ChangedFields, Warnings, PatchErr))
					{
						return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
					}
				}

				FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
				if (bCompile)
				{
					CompileReport = CompileBlueprintWithReport(Blueprint);
				}
				Blueprint->MarkPackageDirty();
			}

			FString SavedFile;
			bool bSavedOk = false;
			if (bSave)
			{
				FString SaveErr;
				bSavedOk = AgentBridgeJsonUtils::SavePackageToDisk(Blueprint->GetOutermost(), SavedFile, SaveErr);
				if (!bSavedOk)
				{
					return FAgentBridgeResult::Fail(TEXT("SAVE_FAILED"), SaveErr);
				}
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
			Data->SetStringField(TEXT("component_name"), NewNode->GetVariableName().ToString());
			Data->SetStringField(TEXT("component_class"), CompClass->GetPathName());
			Data->SetBoolField(TEXT("saved"), bSavedOk);
			if (CompileReport.IsValid())
			{
				Data->SetObjectField(TEXT("blueprint_compile"), CompileReport);
			}
			Data->SetArrayField(TEXT("components"), AgentBridgeJsonUtils::ListSubComponents(Blueprint));

			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TEXT("blueprint_add_component"));
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandleCompileBlueprint(const TSharedRef<FJsonObject>& Params)
		{
			FString AssetPath;
			if (!Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("asset_path is required."));
			}

			FString LoadErr;
			UBlueprint* Blueprint = Cast<UBlueprint>(AgentBridgeJsonUtils::LoadAssetOrObject(AssetPath, LoadErr));
			if (Blueprint == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NOT_A_BLUEPRINT"), LoadErr.IsEmpty() ? TEXT("Asset is not a UBlueprint.") : LoadErr);
			}

			TSharedRef<FJsonObject> Report = CompileBlueprintWithReport(Blueprint);
			Report->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
			const bool bOk = static_cast<int32>(Report->GetNumberField(TEXT("num_errors"))) == 0;
			if (!bOk)
			{
				FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(TEXT("BLUEPRINT_COMPILE_FAILED"), TEXT("Blueprint compiled with errors."));
				FailRes.Data = Report;
				return FailRes;
			}
			return FAgentBridgeResult::Success(Report);
		}

		static FAgentBridgeResult HandleSave(const TSharedRef<FJsonObject>& Params)
		{
			bool bSaveAllDirty = false;
			Params->TryGetBoolField(TEXT("save_all_dirty"), bSaveAllDirty);

			TArray<UPackage*> PackagesToSave;
			if (bSaveAllDirty)
			{
				FEditorFileUtils::GetDirtyContentPackages(PackagesToSave);
				TArray<UPackage*> DirtyWorlds;
				FEditorFileUtils::GetDirtyWorldPackages(DirtyWorlds);
				for (UPackage* WorldPkg : DirtyWorlds)
				{
					PackagesToSave.AddUnique(WorldPkg);
				}
			}
			else
			{
				const TArray<TSharedPtr<FJsonValue>>* PathsArr = nullptr;
				if (!Params->TryGetArrayField(TEXT("asset_paths"), PathsArr) || PathsArr == nullptr || PathsArr->Num() == 0)
				{
					return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("Provide asset_paths array or set save_all_dirty=true."));
				}
				for (const TSharedPtr<FJsonValue>& Val : *PathsArr)
				{
					if (!Val.IsValid() || Val->Type != EJson::String)
					{
						continue;
					}
					const FString RawPath = Val->AsString();
					const FString PkgName = RawPath.Contains(TEXT(".")) ? FPackageName::ObjectPathToPackageName(RawPath) : RawPath;
					if (UPackage* ExistingPkg = FindPackage(nullptr, *PkgName))
					{
						PackagesToSave.AddUnique(ExistingPkg);
						continue;
					}

					FString LoadErr;
					UObject* Obj = AgentBridgeJsonUtils::LoadAssetOrObject(RawPath, LoadErr);
					if (Obj == nullptr || Obj->GetOutermost() == nullptr)
					{
						return FAgentBridgeResult::Fail(TEXT("ASSET_NOT_FOUND"), LoadErr);
					}
					PackagesToSave.AddUnique(Obj->GetOutermost());
				}
			}

			TArray<TSharedPtr<FJsonValue>> SavedList;
			TArray<TSharedPtr<FJsonValue>> SavedFiles;
			TArray<FString> Warnings;
			for (UPackage* Pkg : PackagesToSave)
			{
				FString SavedFile, SaveErr;
				if (AgentBridgeJsonUtils::SavePackageToDisk(Pkg, SavedFile, SaveErr))
				{
					SavedList.Add(MakeShared<FJsonValueString>(Pkg->GetName()));
					SavedFiles.Add(MakeShared<FJsonValueString>(SavedFile));
				}
				else
				{
					Warnings.Add(SaveErr);
				}
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetNumberField(TEXT("saved_count"), SavedList.Num());
			Data->SetArrayField(TEXT("saved_packages"), SavedList);
			Data->SetArrayField(TEXT("saved_files"), SavedFiles);
			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data);
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandleExportSnapshot(const TSharedRef<FJsonObject>& Params)
		{
			FString PathPrefix = TEXT("/Game");
			Params->TryGetStringField(TEXT("path_prefix"), PathPrefix);
			FString ClassFilter;
			Params->TryGetStringField(TEXT("class_filter"), ClassFilter);
			FString OutputPath;
			Params->TryGetStringField(TEXT("output_path"), OutputPath);
			bool bIncludeTangents = false;
			Params->TryGetBoolField(TEXT("include_tangents"), bIncludeTangents);

			if (OutputPath.IsEmpty())
			{
				const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
				OutputPath = FPaths::ConvertRelativePathToFull(
					FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentBridge"), TEXT("Snapshots"), FString::Printf(TEXT("snapshot_%s.json"), *Stamp)));
			}

			TSharedRef<FJsonObject> Summary = MakeShared<FJsonObject>();
			FString Err;
			if (!ExportDataAssetSnapshotToFile(PathPrefix, ClassFilter, OutputPath, bIncludeTangents, Summary, Err))
			{
				return FAgentBridgeResult::Fail(TEXT("SNAPSHOT_FAILED"), Err);
			}
			return FAgentBridgeResult::Success(Summary);
		}
	} // namespace Internal

	bool ExportDataAssetSnapshotToFile(
		const FString& PathPrefix,
		const FString& ClassFilter,
		const FString& OutputPath,
		bool bIncludeTangents,
		TSharedRef<FJsonObject>& OutSummary,
		FString& OutError)
	{
		const FString CleanPrefix = Internal::SanitizePackagePathPrefix(PathPrefix);
		IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

		TArray<FAssetData> AllAssets;
		AssetRegistry.GetAssetsByPath(FName(*CleanPrefix), AllAssets, true);
		AllAssets.Sort([](const FAssetData& A, const FAssetData& B)
		{
			return A.ObjectPath.ToString() < B.ObjectPath.ToString();
		});

		TArray<TSharedPtr<FJsonValue>> SnapshotAssets;
		TArray<TSharedPtr<FJsonValue>> CompactIndex;
		const TSet<FString> EmptyWhitelist;

		for (const FAssetData& AssetData : AllAssets)
		{
			if (!ClassFilter.IsEmpty() && !Internal::MatchesClassFilter(AssetData, ClassFilter))
			{
				continue;
			}

			UClass* LoadedClass = AssetData.GetClass();
			if (LoadedClass == nullptr)
			{
				// 若类尚未加载，按路径判断或按需加载常见数据资产
				if (ClassFilter.IsEmpty())
				{
					const FString AssetName = AssetData.AssetName.ToString();
					const FString ClassName = AssetData.AssetClass.ToString();
					const bool bLooksLikeData = AssetName.StartsWith(TEXT("DA_")) || AssetName.StartsWith(TEXT("DT_")) || ClassName.Contains(TEXT("DataTable")) || ClassName.Contains(TEXT("DataAsset"));
					if (!bLooksLikeData)
					{
						continue;
					}
				}
			}
			else if (ClassFilter.IsEmpty())
			{
				if (!LoadedClass->IsChildOf(UDataAsset::StaticClass()) && !LoadedClass->IsChildOf(UDataTable::StaticClass()))
				{
					continue;
				}
			}

			UObject* Asset = AssetData.GetAsset();
			if (Asset == nullptr)
			{
				continue;
			}
			if (ClassFilter.IsEmpty() && !Asset->IsA<UDataAsset>() && !Asset->IsA<UDataTable>())
			{
				continue;
			}

			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("package"), AssetData.PackageName.ToString());
			Entry->SetStringField(TEXT("object_path"), Asset->GetPathName());
			Entry->SetStringField(TEXT("class"), Asset->GetClass()->GetPathName());

			if (UDataTable* DataTable = Cast<UDataTable>(Asset))
			{
				Entry->SetStringField(TEXT("row_struct"), DataTable->GetRowStruct() ? DataTable->GetRowStruct()->GetPathName() : FString());
				Entry->SetObjectField(TEXT("rows"), AgentBridgeJsonUtils::ExportDataTableRows(DataTable, bIncludeTangents));
			}
			else
			{
				Entry->SetObjectField(TEXT("properties"), AgentBridgeJsonUtils::ExportObjectProperties(Asset, EmptyWhitelist, false, bIncludeTangents));
			}

			SnapshotAssets.Add(MakeShared<FJsonValueObject>(Entry));

			TSharedRef<FJsonObject> Brief = MakeShared<FJsonObject>();
			Brief->SetStringField(TEXT("path"), AssetData.PackageName.ToString());
			Brief->SetStringField(TEXT("class"), Asset->GetClass()->GetName());
			CompactIndex.Add(MakeShared<FJsonValueObject>(Brief));
		}

		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetNumberField(TEXT("schema_version"), 1);
		Root->SetStringField(TEXT("path_prefix"), CleanPrefix);
		Root->SetNumberField(TEXT("asset_count"), SnapshotAssets.Num());
		Root->SetArrayField(TEXT("assets"), SnapshotAssets);

		const FString Dir = FPaths::GetPath(OutputPath);
		if (!Dir.IsEmpty())
		{
			IFileManager::Get().MakeDirectory(*Dir, true);
		}
		const FString JsonText = AgentBridgeJsonUtils::ToPrettyJsonString(Root);
		if (!FFileHelper::SaveStringToFile(JsonText, *OutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			OutError = FString::Printf(TEXT("Failed to write snapshot file: %s"), *OutputPath);
			return false;
		}

		OutSummary->SetStringField(TEXT("output_path"), FPaths::ConvertRelativePathToFull(OutputPath));
		OutSummary->SetStringField(TEXT("path_prefix"), CleanPrefix);
		OutSummary->SetNumberField(TEXT("asset_count"), SnapshotAssets.Num());
		OutSummary->SetArrayField(TEXT("assets"), CompactIndex);
		return true;
	}

	void RegisterTools(FAgentBridgeRegistry& Registry)
	{
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.list")),
				TEXT("asset"),
				TEXT("List assets under a /Game path prefix with compact fields and pagination."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{\"path_prefix\":{\"type\":\"string\",\"default\":\"/Game\"},\"class_filter\":{\"type\":\"string\"},\"name_contains\":{\"type\":\"string\"},\"limit\":{\"type\":\"integer\",\"default\":50,\"maximum\":200},\"offset\":{\"type\":\"integer\",\"default\":0}}}")
			},
			&Internal::HandleAssetList));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.get_dependencies")),
				TEXT("asset"),
				TEXT("Query package dependencies and referencers via AssetRegistry."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"required\":[\"asset_path\"],\"properties\":{\"asset_path\":{\"type\":\"string\"},\"include_referencers\":{\"type\":\"boolean\",\"default\":true},\"limit\":{\"type\":\"integer\",\"default\":100}}}")
			},
			&Internal::HandleGetDependencies));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.inspect")),
				TEXT("asset"),
				TEXT("Inspect UDataAsset, UDataTable, Blueprint CDO/components, or MaterialInstance properties via reflection with optional field/component targeting."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"required\":[\"asset_path\"],\"properties\":{\"asset_path\":{\"type\":\"string\"},\"component\":{\"type\":\"string\"},\"fields\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"exclude_defaults\":{\"type\":\"boolean\",\"default\":false},\"include_tangents\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleInspect));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.create_blueprint")),
				TEXT("blueprint"),
				TEXT("Create a shallow Blueprint subclass of a C++ or Blueprint parent_class inside an undoable transaction (save=false by default)."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"parent_class\",\"asset_path\"],\"properties\":{\"parent_class\":{\"type\":\"string\"},\"asset_path\":{\"type\":\"string\"},\"properties\":{\"type\":\"object\"},\"save\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleCreateBlueprint));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("blueprint.add_component")),
				TEXT("blueprint"),
				TEXT("Add a UActorComponent node to a Blueprint's SimpleConstructionScript, optionally attach to parent_component, patch properties, and compile."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"asset_path\",\"component_class\",\"component_name\"],\"properties\":{\"asset_path\":{\"type\":\"string\"},\"component_class\":{\"type\":\"string\"},\"component_name\":{\"type\":\"string\"},\"parent_component\":{\"type\":\"string\"},\"properties\":{\"type\":\"object\"},\"compile\":{\"type\":\"boolean\",\"default\":true},\"save\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleBlueprintAddComponent));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.compile_blueprint")),
				TEXT("blueprint"),
				TEXT("Explicitly compile a Blueprint asset and return structured error/warning diagnostics."),
				EAgentBridgePermission::Exec,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"asset_path\"],\"properties\":{\"asset_path\":{\"type\":\"string\"}}}")
			},
			&Internal::HandleCompileBlueprint));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.create_data_asset")),
				TEXT("asset"),
				TEXT("Create a concrete UDataAsset with optional initial properties inside an undoable transaction (save=false by default)."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"class_path\",\"asset_path\"],\"properties\":{\"class_path\":{\"type\":\"string\"},\"asset_path\":{\"type\":\"string\"},\"properties\":{\"type\":\"object\"},\"save\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleCreateDataAsset));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.create_material_instance")),
				TEXT("asset"),
				TEXT("Create (or update with reuse_if_exists=true) a UMaterialInstanceConstant from parent_material with scalar/vector/texture parameters inside an undoable transaction."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"parent_material\",\"asset_path\"],\"properties\":{\"parent_material\":{\"type\":\"string\"},\"asset_path\":{\"type\":\"string\"},\"scalar_parameters\":{\"type\":\"object\"},\"vector_parameters\":{\"type\":\"object\"},\"texture_parameters\":{\"type\":\"object\"},\"reuse_if_exists\":{\"type\":\"boolean\",\"default\":false},\"save\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleCreateMaterialInstance));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.patch_properties")),
				TEXT("asset"),
				TEXT("Patch selected properties, Blueprint sub-component properties, FRuntimeFloatCurve keys, DataTable rows, or MaterialInstance parameters inside an undoable FScopedTransaction."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"asset_path\",\"properties\"],\"properties\":{\"asset_path\":{\"type\":\"string\"},\"component\":{\"type\":\"string\"},\"properties\":{\"type\":\"object\"},\"compile_blueprint\":{\"type\":\"boolean\",\"default\":true},\"save\":{\"type\":\"boolean\",\"default\":false},\"transaction_label\":{\"type\":\"string\"}}}")
			},
			&Internal::HandlePatchProperties));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.save")),
				TEXT("asset"),
				TEXT("Explicitly save specified asset/map packages or all dirty content and map packages to disk."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"properties\":{\"asset_paths\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"save_all_dirty\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleSave));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("asset.export_snapshot")),
				TEXT("asset"),
				TEXT("Export DataAssets and DataTables under path_prefix to a deterministic JSON snapshot file on disk."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{\"path_prefix\":{\"type\":\"string\",\"default\":\"/Game\"},\"class_filter\":{\"type\":\"string\"},\"output_path\":{\"type\":\"string\"},\"include_tangents\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleExportSnapshot));
	}
}

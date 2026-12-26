// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Tools/LevelTools.h"

#include "Components/ActorComponent.h"
#include "Core/AgentBridgeJsonUtils.h"
#include "Core/AgentBridgeRegistry.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "ScopedTransaction.h"

namespace AgentBridgeLevelTools
{
	namespace Internal
	{
		static UWorld* GetEditorWorld(FString& OutError)
		{
			if (GEditor == nullptr)
			{
				OutError = TEXT("GEditor is unavailable.");
				return nullptr;
			}
			UWorld* World = GEditor->GetEditorWorldContext().World();
			if (World == nullptr || World->PersistentLevel == nullptr)
			{
				OutError = TEXT("No active editor world or persistent level.");
				return nullptr;
			}
			return World;
		}

		static TSharedRef<FJsonObject> BuildActorSummary(AActor* Actor, bool bIncludeBounds, bool bIncludeRotScale, bool bIncludeComponents = false)
		{
			TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
			Obj->SetStringField(TEXT("label"), Actor->GetActorLabel());
			Obj->SetStringField(TEXT("name"), Actor->GetName());
			Obj->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
			Obj->SetArrayField(TEXT("location"), AgentBridgeJsonUtils::MakeVectorArray(Actor->GetActorLocation()));

			if (bIncludeRotScale)
			{
				Obj->SetArrayField(TEXT("rotation"), AgentBridgeJsonUtils::MakeRotatorArray(Actor->GetActorRotation()));
				Obj->SetArrayField(TEXT("scale"), AgentBridgeJsonUtils::MakeVectorArray(Actor->GetActorScale3D()));
			}
			if (bIncludeBounds)
			{
				FVector Origin, Extent;
				Actor->GetActorBounds(false, Origin, Extent);
				TSharedRef<FJsonObject> BoundsObj = MakeShared<FJsonObject>();
				BoundsObj->SetArrayField(TEXT("origin"), AgentBridgeJsonUtils::MakeVectorArray(Origin));
				BoundsObj->SetArrayField(TEXT("extent"), AgentBridgeJsonUtils::MakeVectorArray(Extent));
				Obj->SetObjectField(TEXT("bounds"), BoundsObj);
			}
			if (bIncludeComponents)
			{
				Obj->SetArrayField(TEXT("components"), AgentBridgeJsonUtils::ListSubComponents(Actor));
			}
			if (Actor->Tags.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> TagArr;
				for (const FName& Tag : Actor->Tags)
				{
					TagArr.Add(MakeShared<FJsonValueString>(Tag.ToString()));
				}
				Obj->SetArrayField(TEXT("tags"), TagArr);
			}
			return Obj;
		}

		static FAgentBridgeResult HandleListActors(const TSharedRef<FJsonObject>& Params)
		{
			FString WorldErr;
			UWorld* World = GetEditorWorld(WorldErr);
			if (World == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_EDITOR_WORLD"), WorldErr);
			}

			FString ClassFilter, TagFilter, NameContains;
			Params->TryGetStringField(TEXT("class_filter"), ClassFilter);
			Params->TryGetStringField(TEXT("tag"), TagFilter);
			Params->TryGetStringField(TEXT("name_contains"), NameContains);

			bool bSelectedOnly = false;
			bool bIncludeBounds = false;
			bool bIncludeRotScale = false;
			bool bIncludeComponents = false;
			Params->TryGetBoolField(TEXT("selected_only"), bSelectedOnly);
			Params->TryGetBoolField(TEXT("include_bounds"), bIncludeBounds);
			Params->TryGetBoolField(TEXT("include_rotation_scale"), bIncludeRotScale);
			Params->TryGetBoolField(TEXT("include_components"), bIncludeComponents);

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

			TArray<AActor*> Matched;
			for (AActor* Actor : World->PersistentLevel->Actors)
			{
				if (!IsValid(Actor) || Actor->IsPendingKill())
				{
					continue;
				}
				if (bSelectedOnly && !Actor->IsSelected())
				{
					continue;
				}
				if (!ClassFilter.IsEmpty() && !Actor->GetClass()->GetName().Contains(ClassFilter, ESearchCase::IgnoreCase) && !Actor->GetClass()->GetPathName().Contains(ClassFilter, ESearchCase::IgnoreCase))
				{
					continue;
				}
				if (!TagFilter.IsEmpty())
				{
					bool bHasTag = false;
					for (const FName& T : Actor->Tags)
					{
						if (T.ToString().Contains(TagFilter, ESearchCase::IgnoreCase))
						{
							bHasTag = true;
							break;
						}
					}
					if (!bHasTag)
					{
						continue;
					}
				}
				if (!NameContains.IsEmpty() && !Actor->GetActorLabel().Contains(NameContains, ESearchCase::IgnoreCase) && !Actor->GetName().Contains(NameContains, ESearchCase::IgnoreCase))
				{
					continue;
				}
				Matched.Add(Actor);
			}

			Matched.Sort([](const AActor& A, const AActor& B)
			{
				return A.GetActorLabel() < B.GetActorLabel();
			});

			TArray<TSharedPtr<FJsonValue>> Items;
			const int32 EndIdx = FMath::Min(Matched.Num(), Offset + Limit);
			for (int32 i = Offset; i < EndIdx; ++i)
			{
				Items.Add(MakeShared<FJsonValueObject>(BuildActorSummary(Matched[i], bIncludeBounds, bIncludeRotScale, bIncludeComponents)));
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("map_name"), World->GetMapName());
			Data->SetStringField(TEXT("map_package"), World->GetOutermost()->GetName());
			Data->SetNumberField(TEXT("total"), Matched.Num());
			Data->SetNumberField(TEXT("offset"), Offset);
			Data->SetNumberField(TEXT("returned"), Items.Num());
			Data->SetBoolField(TEXT("truncated"), EndIdx < Matched.Num());
			Data->SetArrayField(TEXT("actors"), Items);
			return FAgentBridgeResult::Success(Data);
		}

		static FAgentBridgeResult HandleSpawnActor(const TSharedRef<FJsonObject>& Params)
		{
			FString WorldErr;
			UWorld* World = GetEditorWorld(WorldErr);
			if (World == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_EDITOR_WORLD"), WorldErr);
			}

			FString ClassPath;
			if (!Params->TryGetStringField(TEXT("class_path"), ClassPath) || ClassPath.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("class_path is required."));
			}

			FString ClassErr;
			UClass* ActorClass = AgentBridgeJsonUtils::ResolveClassByPathOrName(ClassPath, ClassErr);
			if (ActorClass == nullptr || !ActorClass->IsChildOf(AActor::StaticClass()) || ActorClass->HasAnyClassFlags(CLASS_Abstract))
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_CLASS"), ClassErr.IsEmpty() ? TEXT("class_path must resolve to a concrete AActor subclass.") : ClassErr);
			}

			FVector Location = FVector::ZeroVector;
			FRotator Rotation = FRotator::ZeroRotator;
			FVector Scale = FVector::OneVector;
			if (Params->HasField(TEXT("location")))
			{
				AgentBridgeJsonUtils::TryReadVector(Params->TryGetField(TEXT("location")), Location);
			}
			if (Params->HasField(TEXT("rotation")))
			{
				AgentBridgeJsonUtils::TryReadRotator(Params->TryGetField(TEXT("rotation")), Rotation);
			}
			if (Params->HasField(TEXT("scale")))
			{
				AgentBridgeJsonUtils::TryReadVector(Params->TryGetField(TEXT("scale")), Scale);
			}

			const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("AgentBridge: Spawn %s"), *ActorClass->GetName())));
			FActorSpawnParameters SpawnParams;
			SpawnParams.ObjectFlags = RF_Transactional;
			AActor* Spawned = World->SpawnActor<AActor>(ActorClass, Location, Rotation, SpawnParams);
			if (Spawned == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("SPAWN_FAILED"), TEXT("World->SpawnActor returned null."));
			}

			Spawned->SetActorScale3D(Scale);
			FString Label;
			if (Params->TryGetStringField(TEXT("label"), Label) && !Label.IsEmpty())
			{
				Spawned->SetActorLabel(Label);
			}

			const TArray<TSharedPtr<FJsonValue>>* TagsArr = nullptr;
			if (Params->TryGetArrayField(TEXT("tags"), TagsArr) && TagsArr != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Val : *TagsArr)
				{
					if (Val.IsValid() && Val->Type == EJson::String && !Val->AsString().IsEmpty())
					{
						Spawned->Tags.AddUnique(FName(*Val->AsString()));
					}
				}
			}

			TArray<FString> ChangedFields;
			TArray<FString> Warnings;
			const TSharedPtr<FJsonObject>* PropsObj = nullptr;
			if (Params->TryGetObjectField(TEXT("properties"), PropsObj) && PropsObj != nullptr && PropsObj->IsValid())
			{
				FString PatchErr;
				if (!AgentBridgeJsonUtils::PatchObjectProperties(Spawned, PropsObj->ToSharedRef(), ChangedFields, Warnings, PatchErr))
				{
					return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
				}
			}

			const TSharedPtr<FJsonObject>* CompPropsObj = nullptr;
			if (Params->TryGetObjectField(TEXT("component_properties"), CompPropsObj) && CompPropsObj != nullptr && CompPropsObj->IsValid())
			{
				FString ComponentName;
				Params->TryGetStringField(TEXT("component"), ComponentName);
				UActorComponent* TargetComp = nullptr;
				if (!ComponentName.IsEmpty())
				{
					FString CompErr;
					TargetComp = AgentBridgeJsonUtils::FindSubComponentByName(Spawned, ComponentName, CompErr);
					if (TargetComp == nullptr)
					{
						return FAgentBridgeResult::Fail(TEXT("COMPONENT_NOT_FOUND"), CompErr);
					}
				}
				else
				{
					TargetComp = Spawned->GetRootComponent();
				}
				if (TargetComp == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("COMPONENT_NOT_FOUND"), TEXT("Spawned actor has no RootComponent for component_properties."));
				}
				FString PatchErr;
				if (!AgentBridgeJsonUtils::PatchObjectProperties(TargetComp, CompPropsObj->ToSharedRef(), ChangedFields, Warnings, PatchErr))
				{
					return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
				}
			}

			Spawned->ReregisterAllComponents();
			Spawned->PostEditMove(true);
			Spawned->MarkPackageDirty();
			TSharedRef<FJsonObject> Data = BuildActorSummary(Spawned, true, true);
			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TEXT("spawn_actor"));
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static AActor* ResolveUniqueActor(UWorld* World, const FString& Identifier, FString& OutError)
		{
			TArray<AActor*> Matches;
			for (AActor* Actor : World->PersistentLevel->Actors)
			{
				if (!IsValid(Actor) || Actor->IsPendingKill())
				{
					continue;
				}
				if (Actor->GetActorLabel().Equals(Identifier, ESearchCase::IgnoreCase) ||
					Actor->GetName().Equals(Identifier, ESearchCase::IgnoreCase))
				{
					Matches.Add(Actor);
				}
			}
			if (Matches.Num() == 0)
			{
				for (AActor* Actor : World->PersistentLevel->Actors)
				{
					if (!IsValid(Actor) || Actor->IsPendingKill())
					{
						continue;
					}
					for (const FName& Tag : Actor->Tags)
					{
						if (Tag.ToString().Equals(Identifier, ESearchCase::IgnoreCase))
						{
							Matches.Add(Actor);
							break;
						}
					}
				}
			}

			if (Matches.Num() == 0)
			{
				OutError = FString::Printf(TEXT("No actor found matching identifier: %s"), *Identifier);
				return nullptr;
			}
			if (Matches.Num() > 1)
			{
				OutError = FString::Printf(TEXT("Identifier '%s' matched %d actors; provide a unique actor name or tag."), *Identifier, Matches.Num());
				return nullptr;
			}
			return Matches[0];
		}

		static FAgentBridgeResult HandleInspectActor(const TSharedRef<FJsonObject>& Params)
		{
			FString WorldErr;
			UWorld* World = GetEditorWorld(WorldErr);
			if (World == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_EDITOR_WORLD"), WorldErr);
			}

			FString Identifier;
			if (!Params->TryGetStringField(TEXT("actor_identifier"), Identifier) || Identifier.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("actor_identifier is required."));
			}

			FString ResolveErr;
			AActor* Actor = ResolveUniqueActor(World, Identifier, ResolveErr);
			if (Actor == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("ACTOR_NOT_FOUND"), ResolveErr);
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

			bool bExcludeDefaults = true;
			Params->TryGetBoolField(TEXT("exclude_defaults"), bExcludeDefaults);
			FString ComponentName;
			Params->TryGetStringField(TEXT("component"), ComponentName);

			TSharedRef<FJsonObject> Data = BuildActorSummary(Actor, true, true, ComponentName.IsEmpty());
			if (!ComponentName.IsEmpty())
			{
				FString CompErr;
				UActorComponent* Comp = AgentBridgeJsonUtils::FindSubComponentByName(Actor, ComponentName, CompErr);
				if (Comp == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("COMPONENT_NOT_FOUND"), CompErr);
				}
				Data->SetStringField(TEXT("component"), Comp->GetName());
				Data->SetStringField(TEXT("component_class"), Comp->GetClass()->GetPathName());
				Data->SetObjectField(TEXT("properties"), AgentBridgeJsonUtils::ExportObjectProperties(Comp, FieldWhitelist, bExcludeDefaults, false));
			}
			else
			{
				Data->SetObjectField(TEXT("properties"), AgentBridgeJsonUtils::ExportObjectProperties(Actor, FieldWhitelist, bExcludeDefaults, false));
			}
			return FAgentBridgeResult::Success(Data);
		}

		static FAgentBridgeResult HandlePatchActor(const TSharedRef<FJsonObject>& Params)
		{
			FString WorldErr;
			UWorld* World = GetEditorWorld(WorldErr);
			if (World == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_EDITOR_WORLD"), WorldErr);
			}

			FString Identifier;
			if (!Params->TryGetStringField(TEXT("actor_identifier"), Identifier) || Identifier.IsEmpty())
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("actor_identifier is required."));
			}

			FString ResolveErr;
			AActor* Actor = ResolveUniqueActor(World, Identifier, ResolveErr);
			if (Actor == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("ACTOR_NOT_FOUND"), ResolveErr);
			}

			TArray<FString> ChangedFields;
			TArray<FString> Warnings;
			{
				const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("AgentBridge: Patch Actor %s"), *Actor->GetActorLabel())));
				Actor->Modify();

				if (Params->HasField(TEXT("location")))
				{
					FVector Loc;
					if (AgentBridgeJsonUtils::TryReadVector(Params->TryGetField(TEXT("location")), Loc))
					{
						Actor->SetActorLocation(Loc);
						ChangedFields.Add(TEXT("location"));
					}
				}
				if (Params->HasField(TEXT("rotation")))
				{
					FRotator Rot;
					if (AgentBridgeJsonUtils::TryReadRotator(Params->TryGetField(TEXT("rotation")), Rot))
					{
						Actor->SetActorRotation(Rot);
						ChangedFields.Add(TEXT("rotation"));
					}
				}
				if (Params->HasField(TEXT("scale")))
				{
					FVector Scale;
					if (AgentBridgeJsonUtils::TryReadVector(Params->TryGetField(TEXT("scale")), Scale))
					{
						Actor->SetActorScale3D(Scale);
						ChangedFields.Add(TEXT("scale"));
					}
				}

				FString NewLabel;
				if (Params->TryGetStringField(TEXT("label"), NewLabel) && !NewLabel.IsEmpty())
				{
					Actor->SetActorLabel(NewLabel);
					ChangedFields.Add(TEXT("label"));
				}

				const TArray<TSharedPtr<FJsonValue>>* AddTags = nullptr;
				if (Params->TryGetArrayField(TEXT("add_tags"), AddTags) && AddTags != nullptr)
				{
					for (const TSharedPtr<FJsonValue>& Val : *AddTags)
					{
						if (Val.IsValid() && Val->Type == EJson::String && !Val->AsString().IsEmpty())
						{
							Actor->Tags.AddUnique(FName(*Val->AsString()));
							ChangedFields.Add(TEXT("tags"));
						}
					}
				}

				const TArray<TSharedPtr<FJsonValue>>* RemoveTags = nullptr;
				if (Params->TryGetArrayField(TEXT("remove_tags"), RemoveTags) && RemoveTags != nullptr)
				{
					for (const TSharedPtr<FJsonValue>& Val : *RemoveTags)
					{
						if (Val.IsValid() && Val->Type == EJson::String)
						{
							Actor->Tags.Remove(FName(*Val->AsString()));
							ChangedFields.Add(TEXT("tags"));
						}
					}
				}

				const TSharedPtr<FJsonObject>* PropsObj = nullptr;
				if (Params->TryGetObjectField(TEXT("properties"), PropsObj) && PropsObj != nullptr && PropsObj->IsValid())
				{
					UObject* PropTarget = Actor;
					FString ComponentName;
					if (Params->TryGetStringField(TEXT("component"), ComponentName) && !ComponentName.IsEmpty())
					{
						FString CompErr;
						UActorComponent* Comp = AgentBridgeJsonUtils::FindSubComponentByName(Actor, ComponentName, CompErr);
						if (Comp == nullptr)
						{
							return FAgentBridgeResult::Fail(TEXT("COMPONENT_NOT_FOUND"), CompErr);
						}
						PropTarget = Comp;
					}
					FString PatchErr;
					if (!AgentBridgeJsonUtils::PatchObjectProperties(PropTarget, PropsObj->ToSharedRef(), ChangedFields, Warnings, PatchErr))
					{
						return FAgentBridgeResult::Fail(TEXT("PATCH_FAILED"), PatchErr);
					}
				}

				Actor->PostEditMove(true);
				Actor->MarkPackageDirty();
			}

			TSharedRef<FJsonObject> Data = BuildActorSummary(Actor, true, true);
			TArray<TSharedPtr<FJsonValue>> ChangedArr;
			for (const FString& F : ChangedFields) ChangedArr.Add(MakeShared<FJsonValueString>(F));
			Data->SetArrayField(TEXT("changed_fields"), ChangedArr);

			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TEXT("patch_actor"));
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandleDeleteActor(const TSharedRef<FJsonObject>& Params)
		{
			FString WorldErr;
			UWorld* World = GetEditorWorld(WorldErr);
			if (World == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_EDITOR_WORLD"), WorldErr);
			}

			TArray<FString> Identifiers;
			FString SingleId;
			if (Params->TryGetStringField(TEXT("actor_identifier"), SingleId) && !SingleId.IsEmpty())
			{
				Identifiers.Add(SingleId);
			}
			const TArray<TSharedPtr<FJsonValue>>* MultiArr = nullptr;
			if (Params->TryGetArrayField(TEXT("actor_identifiers"), MultiArr) && MultiArr != nullptr)
			{
				for (const TSharedPtr<FJsonValue>& Val : *MultiArr)
				{
					if (Val.IsValid() && Val->Type == EJson::String && !Val->AsString().IsEmpty())
					{
						Identifiers.AddUnique(Val->AsString());
					}
				}
			}
			if (Identifiers.Num() == 0)
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("Provide actor_identifier or actor_identifiers."));
			}

			bool bIgnoreMissing = false;
			Params->TryGetBoolField(TEXT("ignore_missing"), bIgnoreMissing);

			TArray<AActor*> ToDelete;
			TArray<FString> Warnings;
			for (const FString& Id : Identifiers)
			{
				FString ResolveErr;
				AActor* Actor = ResolveUniqueActor(World, Id, ResolveErr);
				if (Actor == nullptr)
				{
					if (bIgnoreMissing)
					{
						Warnings.Add(ResolveErr);
						continue;
					}
					return FAgentBridgeResult::Fail(TEXT("ACTOR_NOT_FOUND"), ResolveErr);
				}
				ToDelete.AddUnique(Actor);
			}

			TArray<TSharedPtr<FJsonValue>> DeletedArr;
			if (ToDelete.Num() > 0)
			{
				const FScopedTransaction Transaction(FText::FromString(FString::Printf(TEXT("AgentBridge: Delete %d Actor(s)"), ToDelete.Num())));
				World->PersistentLevel->Modify();
				for (AActor* Actor : ToDelete)
				{
					const FString Label = Actor->GetActorLabel();
					const FString Name = Actor->GetName();
					if (GEditor != nullptr && Actor->IsSelected())
					{
						GEditor->SelectActor(Actor, false, false, true);
					}
					if (World->EditorDestroyActor(Actor, true))
					{
						DeletedArr.Add(MakeShared<FJsonValueString>(Label.IsEmpty() ? Name : Label));
					}
					else
					{
						Warnings.Add(FString::Printf(TEXT("EditorDestroyActor returned false for %s"), *Name));
					}
				}
				World->MarkPackageDirty();
				if (GEditor != nullptr)
				{
					GEditor->RedrawLevelEditingViewports();
				}
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetNumberField(TEXT("deleted_count"), DeletedArr.Num());
			Data->SetArrayField(TEXT("deleted"), DeletedArr);
			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data, TEXT("delete_actor"));
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}
	} // namespace Internal

	void RegisterTools(FAgentBridgeRegistry& Registry)
	{
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("level.list_actors")),
				TEXT("level"),
				TEXT("List actors in the active editor world with compact fields, filters, and pagination."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{\"class_filter\":{\"type\":\"string\"},\"tag\":{\"type\":\"string\"},\"name_contains\":{\"type\":\"string\"},\"selected_only\":{\"type\":\"boolean\",\"default\":false},\"include_bounds\":{\"type\":\"boolean\",\"default\":false},\"include_rotation_scale\":{\"type\":\"boolean\",\"default\":false},\"include_components\":{\"type\":\"boolean\",\"default\":false},\"limit\":{\"type\":\"integer\",\"default\":50,\"maximum\":200},\"offset\":{\"type\":\"integer\",\"default\":0}}}")
			},
			&Internal::HandleListActors));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("level.inspect_actor")),
				TEXT("level"),
				TEXT("Inspect a uniquely matched level actor's transform, component list, and reflected properties (or a specific sub-component's properties)."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"required\":[\"actor_identifier\"],\"properties\":{\"actor_identifier\":{\"type\":\"string\"},\"component\":{\"type\":\"string\"},\"fields\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"exclude_defaults\":{\"type\":\"boolean\",\"default\":true}}}")
			},
			&Internal::HandleInspectActor));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("level.spawn_actor")),
				TEXT("level"),
				TEXT("Spawn a concrete AActor subclass in the active editor world inside an undoable FScopedTransaction."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"class_path\"],\"properties\":{\"class_path\":{\"type\":\"string\"},\"label\":{\"type\":\"string\"},\"location\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"rotation\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"scale\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"tags\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"properties\":{\"type\":\"object\"},\"component\":{\"type\":\"string\"},\"component_properties\":{\"type\":\"object\"}}}")
			},
			&Internal::HandleSpawnActor));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("level.patch_actor")),
				TEXT("level"),
				TEXT("Modify Transform, label, tags, or reflected properties on a uniquely matched actor (or its sub-component) inside an undoable transaction."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"required\":[\"actor_identifier\"],\"properties\":{\"actor_identifier\":{\"type\":\"string\"},\"component\":{\"type\":\"string\"},\"location\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"rotation\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"scale\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"label\":{\"type\":\"string\"},\"add_tags\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"remove_tags\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"properties\":{\"type\":\"object\"}}}")
			},
			&Internal::HandlePatchActor));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("level.delete_actor")),
				TEXT("level"),
				TEXT("Delete one or more uniquely matched actors in the active editor world inside an undoable FScopedTransaction."),
				EAgentBridgePermission::Write,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"properties\":{\"actor_identifier\":{\"type\":\"string\"},\"actor_identifiers\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"ignore_missing\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleDeleteActor));
	}
}

// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Tools/ViewportTools.h"

#include "Core/AgentBridgeImageUtils.h"
#include "Core/AgentBridgeJsonUtils.h"
#include "Core/AgentBridgeRegistry.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "LevelEditorViewport.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

namespace AgentBridgeViewportTools
{
	namespace Internal
	{
		static FLevelEditorViewportClient* FindActivePerspectiveViewportClient()
		{
			if (GEditor == nullptr)
			{
				return nullptr;
			}

			FViewport* ActiveViewport = GEditor->GetActiveViewport();
			FLevelEditorViewportClient* FirstPerspective = nullptr;
			for (FLevelEditorViewportClient* Client : GEditor->GetLevelViewportClients())
			{
				if (Client == nullptr)
				{
					continue;
				}
				if (Client->Viewport == ActiveViewport && Client->IsPerspective())
				{
					return Client;
				}
				if (FirstPerspective == nullptr && Client->IsPerspective())
				{
					FirstPerspective = Client;
				}
			}

			if (FirstPerspective != nullptr)
			{
				return FirstPerspective;
			}
			const TArray<FLevelEditorViewportClient*>& Clients = GEditor->GetLevelViewportClients();
			return Clients.Num() > 0 ? Clients[0] : nullptr;
		}

		static const TCHAR* ViewModeToString(EViewModeIndex Mode, FName BufferVisMode)
		{
			switch (Mode)
			{
			case VMI_Lit: return TEXT("Lit");
			case VMI_Unlit: return TEXT("Unlit");
			case VMI_Wireframe:
			case VMI_BrushWireframe: return TEXT("Wireframe");
			case VMI_LightingOnly: return TEXT("LightingOnly");
			case VMI_ShaderComplexity: return TEXT("ShaderComplexity");
			case VMI_VisualizeBuffer:
				if (BufferVisMode == FName(TEXT("BaseColor")))
				{
					return TEXT("BaseColor");
				}
				return TEXT("VisualizeBuffer");
			default: return TEXT("Other");
			}
		}

		static bool ApplyRequestedViewMode(FLevelEditorViewportClient* Client, const FString& ModeName)
		{
			if (Client == nullptr)
			{
				return false;
			}
			if (ModeName.Equals(TEXT("Lit"), ESearchCase::IgnoreCase))
			{
				Client->SetViewMode(VMI_Lit);
				return true;
			}
			if (ModeName.Equals(TEXT("Unlit"), ESearchCase::IgnoreCase))
			{
				Client->SetViewMode(VMI_Unlit);
				return true;
			}
			if (ModeName.Equals(TEXT("BaseColor"), ESearchCase::IgnoreCase))
			{
				Client->SetViewMode(VMI_VisualizeBuffer);
				Client->ChangeBufferVisualizationMode(FName(TEXT("BaseColor")));
				return true;
			}
			if (ModeName.Equals(TEXT("Wireframe"), ESearchCase::IgnoreCase))
			{
				Client->SetViewMode(VMI_Wireframe);
				return true;
			}
			if (ModeName.Equals(TEXT("LightingOnly"), ESearchCase::IgnoreCase))
			{
				Client->SetViewMode(VMI_LightingOnly);
				return true;
			}
			if (ModeName.Equals(TEXT("ShaderComplexity"), ESearchCase::IgnoreCase))
			{
				Client->SetViewMode(VMI_ShaderComplexity);
				return true;
			}
			return false;
		}

		static bool CaptureViewportToImageFile(
			FViewport* Viewport,
			const FString& OutputPath,
			EImageFormat ImageFormat,
			int32 Quality,
			int32& OutWidth,
			int32& OutHeight,
			FString& OutError)
		{
			TArray<FColor> Pixels;
			if (!AgentBridgeImageUtils::CaptureViewportPixels(Viewport, Pixels, OutWidth, OutHeight, OutError, true))
			{
				return false;
			}
			return AgentBridgeImageUtils::SavePixelsToImage(Pixels, OutWidth, OutHeight, OutputPath, ImageFormat, Quality, OutError);
		}

		static TArray<TSharedPtr<FJsonValue>> CollectNearbyActors(UWorld* World, const FVector& CameraLoc, int32 MaxCount)
		{
			struct FActorDist
			{
				AActor* Actor;
				float DistSq;
			};
			TArray<FActorDist> Candidates;
			if (World != nullptr && World->PersistentLevel != nullptr)
			{
				for (AActor* Actor : World->PersistentLevel->Actors)
				{
					if (!IsValid(Actor) || Actor->IsPendingKill())
					{
						continue;
					}
					Candidates.Add({Actor, FVector::DistSquared(CameraLoc, Actor->GetActorLocation())});
				}
			}

			Candidates.Sort([](const FActorDist& A, const FActorDist& B) { return A.DistSq < B.DistSq; });

			TArray<TSharedPtr<FJsonValue>> Result;
			const int32 Count = FMath::Min(MaxCount, Candidates.Num());
			for (int32 i = 0; i < Count; ++i)
			{
				AActor* Actor = Candidates[i].Actor;
				TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
				Obj->SetStringField(TEXT("label"), Actor->GetActorLabel());
				Obj->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
				Obj->SetArrayField(TEXT("location"), AgentBridgeJsonUtils::MakeVectorArray(Actor->GetActorLocation()));
				Obj->SetNumberField(TEXT("distance_cm"), FMath::RoundToDouble(FMath::Sqrt(Candidates[i].DistSq)));
				Result.Add(MakeShared<FJsonValueObject>(Obj));
			}
			return Result;
		}

		static AActor* FindUniqueActorByIdentifier(UWorld* World, const FString& Identifier, FString& OutError)
		{
			if (World == nullptr || World->PersistentLevel == nullptr)
			{
				OutError = TEXT("No active editor world.");
				return nullptr;
			}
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
				OutError = FString::Printf(TEXT("No actor matched: %s"), *Identifier);
				return nullptr;
			}
			if (Matches.Num() > 1)
			{
				OutError = FString::Printf(TEXT("Multiple actors matched '%s'; use a unique label or tag."), *Identifier);
				return nullptr;
			}
			return Matches[0];
		}

		static FAgentBridgeResult HandleGetCamera(const TSharedRef<FJsonObject>& Params)
		{
			FLevelEditorViewportClient* Client = FindActivePerspectiveViewportClient();
			if (Client == nullptr || Client->Viewport == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_VIEWPORT"), TEXT("No active level editor viewport found."));
			}

			const FIntPoint Size = Client->Viewport->GetSizeXY();
			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetArrayField(TEXT("location"), AgentBridgeJsonUtils::MakeVectorArray(Client->GetViewLocation()));
			Data->SetArrayField(TEXT("rotation"), AgentBridgeJsonUtils::MakeRotatorArray(Client->GetViewRotation()));
			Data->SetNumberField(TEXT("fov"), Client->ViewFOV);
			Data->SetStringField(TEXT("view_mode"), ViewModeToString(Client->GetViewMode(), Client->CurrentBufferVisualizationMode));
			Data->SetNumberField(TEXT("width"), Size.X);
			Data->SetNumberField(TEXT("height"), Size.Y);
			Data->SetBoolField(TEXT("in_pie"), GEditor != nullptr && GEditor->IsPlaySessionInProgress());
			return FAgentBridgeResult::Success(Data);
		}

		static FAgentBridgeResult HandleCapture(const TSharedRef<FJsonObject>& Params)
		{
			if (GEditor == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_EDITOR"), TEXT("GEditor is unavailable."));
			}

			FString FilenamePrefix = TEXT("viewport");
			Params->TryGetStringField(TEXT("filename_prefix"), FilenamePrefix);
			FilenamePrefix = FPaths::MakeValidFileName(FilenamePrefix);
			if (FilenamePrefix.IsEmpty())
			{
				FilenamePrefix = TEXT("viewport");
			}

			bool bIncludeVisibleActors = false;
			Params->TryGetBoolField(TEXT("include_visible_actors"), bIncludeVisibleActors);

			FString FormatStr = TEXT("jpeg");
			Params->TryGetStringField(TEXT("format"), FormatStr);
			const bool bUsePng = FormatStr.Equals(TEXT("png"), ESearchCase::IgnoreCase);
			const EImageFormat ImageFormat = bUsePng ? EImageFormat::PNG : EImageFormat::JPEG;
			const FString FileExt = bUsePng ? TEXT("png") : TEXT("jpg");
			const FString MimeType = bUsePng ? TEXT("image/png") : TEXT("image/jpeg");

			int32 Quality = 85;
			double QualityNum = 85.0;
			if (Params->TryGetNumberField(TEXT("quality"), QualityNum))
			{
				Quality = FMath::Clamp(static_cast<int32>(QualityNum), 1, 100);
			}

			const FString CaptureDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentBridge"), TEXT("Captures")));
			const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));

			// 若正在 PIE，则直接抓取 PIE 视口当前画面
			if (GEditor->IsPlaySessionInProgress())
			{
				FViewport* PieViewport = GEditor->GetPIEViewport();
				if (PieViewport == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("NO_PIE_VIEWPORT"), TEXT("PIE is active but PIE viewport is unavailable."));
				}
				const FString FilePath = FPaths::Combine(CaptureDir, FString::Printf(TEXT("%s_pie_%s.%s"), *FilenamePrefix, *Stamp, *FileExt));
				int32 W = 0, H = 0;
				FString Err;
				if (!CaptureViewportToImageFile(PieViewport, FilePath, ImageFormat, Quality, W, H, Err))
				{
					return FAgentBridgeResult::Fail(TEXT("CAPTURE_FAILED"), Err);
				}
				AgentBridgeImageUtils::PruneCaptureDirectory(CaptureDir);

				TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
				Item->SetStringField(TEXT("artifact_path"), FilePath);
				Item->SetStringField(TEXT("mime_type"), MimeType);
				Item->SetStringField(TEXT("view_mode"), TEXT("PIE"));
				Item->SetNumberField(TEXT("width"), W);
				Item->SetNumberField(TEXT("height"), H);

				TArray<TSharedPtr<FJsonValue>> Captures;
				Captures.Add(MakeShared<FJsonValueObject>(Item));

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetBoolField(TEXT("in_pie"), true);
				Data->SetArrayField(TEXT("captures"), Captures);
				return FAgentBridgeResult::Success(Data);
			}

			FLevelEditorViewportClient* Client = FindActivePerspectiveViewportClient();
			if (Client == nullptr || Client->Viewport == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_VIEWPORT"), TEXT("No active editor viewport found."));
			}

			const EViewModeIndex OrigViewMode = Client->GetViewMode();
			const FName OrigBufferMode = Client->CurrentBufferVisualizationMode;
			const FVector OrigLocation = Client->GetViewLocation();
			const FRotator OrigRotation = Client->GetViewRotation();
			bool bMovedCamera = false;

			if (Params->HasField(TEXT("camera_location")))
			{
				FVector NewLoc;
				if (AgentBridgeJsonUtils::TryReadVector(Params->TryGetField(TEXT("camera_location")), NewLoc))
				{
					Client->SetViewLocation(NewLoc);
					bMovedCamera = true;
				}
			}
			if (Params->HasField(TEXT("camera_rotation")))
			{
				FRotator NewRot;
				if (AgentBridgeJsonUtils::TryReadRotator(Params->TryGetField(TEXT("camera_rotation")), NewRot))
				{
					Client->SetViewRotation(NewRot);
					bMovedCamera = true;
				}
			}

			TArray<FString> RequestedModes;
			const TArray<TSharedPtr<FJsonValue>>* ModesArr = nullptr;
			if (Params->TryGetArrayField(TEXT("view_modes"), ModesArr) && ModesArr != nullptr && ModesArr->Num() > 0)
			{
				for (const TSharedPtr<FJsonValue>& Val : *ModesArr)
				{
					if (Val.IsValid() && Val->Type == EJson::String && !Val->AsString().IsEmpty())
					{
						RequestedModes.Add(Val->AsString());
					}
				}
			}
			if (RequestedModes.Num() == 0)
			{
				RequestedModes.Add(TEXT("Current"));
			}

			TArray<TSharedPtr<FJsonValue>> Captures;
			TArray<FString> Warnings;

			for (const FString& ModeStr : RequestedModes)
			{
				FString ActualModeLabel = ViewModeToString(Client->GetViewMode(), Client->CurrentBufferVisualizationMode);
				if (!ModeStr.Equals(TEXT("Current"), ESearchCase::IgnoreCase))
				{
					if (!ApplyRequestedViewMode(Client, ModeStr))
					{
						Warnings.Add(FString::Printf(TEXT("Unsupported view mode skipped: %s"), *ModeStr));
						continue;
					}
					ActualModeLabel = ModeStr;
				}

				const FString SafeMode = FPaths::MakeValidFileName(ActualModeLabel.ToLower());
				const FString FilePath = FPaths::Combine(CaptureDir, FString::Printf(TEXT("%s_%s_%s.%s"), *FilenamePrefix, *SafeMode, *Stamp, *FileExt));
				int32 W = 0, H = 0;
				FString Err;
				if (!CaptureViewportToImageFile(Client->Viewport, FilePath, ImageFormat, Quality, W, H, Err))
				{
					Warnings.Add(Err);
					continue;
				}

				TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
				Item->SetStringField(TEXT("artifact_path"), FilePath);
				Item->SetStringField(TEXT("mime_type"), MimeType);
				Item->SetStringField(TEXT("view_mode"), ActualModeLabel);
				Item->SetNumberField(TEXT("width"), W);
				Item->SetNumberField(TEXT("height"), H);
				Captures.Add(MakeShared<FJsonValueObject>(Item));
			}

			AgentBridgeImageUtils::PruneCaptureDirectory(CaptureDir);

			const FVector CapturedLoc = Client->GetViewLocation();
			const FRotator CapturedRot = Client->GetViewRotation();

			Client->SetViewMode(OrigViewMode);
			if (OrigViewMode == VMI_VisualizeBuffer && !OrigBufferMode.IsNone())
			{
				Client->ChangeBufferVisualizationMode(OrigBufferMode);
			}
			bool bRestoreCamera = false;
			Params->TryGetBoolField(TEXT("restore_camera"), bRestoreCamera);
			if (bMovedCamera && bRestoreCamera)
			{
				Client->SetViewLocation(OrigLocation);
				Client->SetViewRotation(OrigRotation);
			}
			Client->Invalidate();

			if (Captures.Num() == 0)
			{
				return FAgentBridgeResult::Fail(TEXT("CAPTURE_FAILED"), Warnings.Num() > 0 ? Warnings[0] : TEXT("No screenshots were captured."));
			}

			TSharedRef<FJsonObject> CameraObj = MakeShared<FJsonObject>();
			CameraObj->SetArrayField(TEXT("location"), AgentBridgeJsonUtils::MakeVectorArray(CapturedLoc));
			CameraObj->SetArrayField(TEXT("rotation"), AgentBridgeJsonUtils::MakeRotatorArray(CapturedRot));
			CameraObj->SetNumberField(TEXT("fov"), Client->ViewFOV);

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetBoolField(TEXT("in_pie"), false);
			Data->SetObjectField(TEXT("camera"), CameraObj);
			Data->SetArrayField(TEXT("captures"), Captures);
			if (bIncludeVisibleActors)
			{
				Data->SetArrayField(TEXT("nearby_actors"), CollectNearbyActors(GEditor->GetEditorWorldContext().World(), CapturedLoc, 20));
			}

			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data);
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}

		static FAgentBridgeResult HandleOrbitCapture(const TSharedRef<FJsonObject>& Params)
		{
			if (GEditor == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_EDITOR"), TEXT("GEditor is unavailable."));
			}
			FLevelEditorViewportClient* Client = FindActivePerspectiveViewportClient();
			if (Client == nullptr || Client->Viewport == nullptr)
			{
				return FAgentBridgeResult::Fail(TEXT("NO_VIEWPORT"), TEXT("No active editor viewport found."));
			}

			UWorld* World = GEditor->GetEditorWorldContext().World();
			FVector Center = FVector::ZeroVector;
			float DefaultRadius = 500.0f;
			FString TargetLabel = TEXT("Point");

			FString TargetActorId;
			if (Params->TryGetStringField(TEXT("target_actor"), TargetActorId) && !TargetActorId.IsEmpty())
			{
				FString Err;
				AActor* Target = FindUniqueActorByIdentifier(World, TargetActorId, Err);
				if (Target == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("ACTOR_NOT_FOUND"), Err);
				}
				FVector Origin, Extent;
				Target->GetActorBounds(false, Origin, Extent);
				Center = Origin;
				const float MaxExtent = FMath::Max(Extent.Size(), 80.0f);
				DefaultRadius = FMath::Clamp(MaxExtent * 2.4f, 250.0f, 3000.0f);
				TargetLabel = Target->GetActorLabel();
			}
			else if (Params->HasField(TEXT("center")))
			{
				if (!AgentBridgeJsonUtils::TryReadVector(Params->TryGetField(TEXT("center")), Center))
				{
					return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("center must be [x,y,z] or {x,y,z}."));
				}
			}
			else
			{
				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("Provide target_actor or center."));
			}

			double RadiusNum = DefaultRadius;
			Params->TryGetNumberField(TEXT("radius"), RadiusNum);
			const float Radius = FMath::Clamp(static_cast<float>(RadiusNum), 80.0f, 15000.0f);

			double PitchNum = -20.0;
			Params->TryGetNumberField(TEXT("pitch_deg"), PitchNum);
			const float PitchDeg = FMath::Clamp(static_cast<float>(PitchNum), -85.0f, 85.0f);

			TArray<float> YawAngles;
			const TArray<TSharedPtr<FJsonValue>>* AnglesArr = nullptr;
			if (Params->TryGetArrayField(TEXT("angles_deg"), AnglesArr) && AnglesArr != nullptr && AnglesArr->Num() > 0)
			{
				for (const TSharedPtr<FJsonValue>& Val : *AnglesArr)
				{
					if (Val.IsValid() && Val->Type == EJson::Number && YawAngles.Num() < 8)
					{
						YawAngles.Add(static_cast<float>(Val->AsNumber()));
					}
				}
			}
			else
			{
				double CountNum = 6.0;
				Params->TryGetNumberField(TEXT("count"), CountNum);
				const int32 Count = FMath::Clamp(static_cast<int32>(CountNum), 2, 8);
				for (int32 i = 0; i < Count; ++i)
				{
					YawAngles.Add(360.0f * static_cast<float>(i) / static_cast<float>(Count));
				}
			}

			FString ViewModeStr = TEXT("Lit");
			Params->TryGetStringField(TEXT("view_mode"), ViewModeStr);

			FString FormatStr = TEXT("jpeg");
			Params->TryGetStringField(TEXT("format"), FormatStr);
			const bool bUsePng = FormatStr.Equals(TEXT("png"), ESearchCase::IgnoreCase);
			const EImageFormat ImageFormat = bUsePng ? EImageFormat::PNG : EImageFormat::JPEG;
			const FString FileExt = bUsePng ? TEXT("png") : TEXT("jpg");

			int32 Quality = 85;
			double QualityNum = 85.0;
			if (Params->TryGetNumberField(TEXT("quality"), QualityNum))
			{
				Quality = FMath::Clamp(static_cast<int32>(QualityNum), 1, 100);
			}

			FString Prefix = TEXT("orbit_") + TargetLabel;
			Params->TryGetStringField(TEXT("filename_prefix"), Prefix);
			Prefix = FPaths::MakeValidFileName(Prefix);

			const EViewModeIndex OrigViewMode = Client->GetViewMode();
			const FName OrigBufferMode = Client->CurrentBufferVisualizationMode;
			const FVector OrigLocation = Client->GetViewLocation();
			const FRotator OrigRotation = Client->GetViewRotation();

			ApplyRequestedViewMode(Client, ViewModeStr);

			const int32 TileW = 480;
			int32 TileH = 270;
			TArray<FAgentBridgeImageTile> Tiles;
			TArray<FString> Warnings;

			for (const float YawDeg : YawAngles)
			{
				const FRotator CamRot(PitchDeg, YawDeg, 0.0f);
				const FVector CamLoc = Center - CamRot.Vector() * Radius;
				Client->SetViewLocation(CamLoc);
				Client->SetViewRotation((Center - CamLoc).Rotation());

				TArray<FColor> RawPixels;
				int32 RawW = 0, RawH = 0;
				FString Err;
				if (!AgentBridgeImageUtils::CaptureViewportPixels(Client->Viewport, RawPixels, RawW, RawH, Err, true))
				{
					Warnings.Add(Err);
					continue;
				}

				if (Tiles.Num() == 0 && RawW > 0 && RawH > 0)
				{
					TileH = FMath::Clamp(FMath::RoundToInt(static_cast<float>(TileW) * static_cast<float>(RawH) / static_cast<float>(RawW)), 180, 480);
				}

				FAgentBridgeImageTile& Tile = Tiles.Emplace_GetRef();
				Tile.Width = TileW;
				Tile.Height = TileH;
				Tile.Label = FString::Printf(TEXT("YAW %d | P %d | %s"), FMath::RoundToInt(YawDeg), FMath::RoundToInt(PitchDeg), *ViewModeStr.ToUpper());
				AgentBridgeImageUtils::ResizePixels(RawPixels, RawW, RawH, TileW, TileH, Tile.Pixels);
			}

			// 恢复原始视口相机与渲染模式
			Client->SetViewLocation(OrigLocation);
			Client->SetViewRotation(OrigRotation);
			Client->SetViewMode(OrigViewMode);
			if (OrigViewMode == VMI_VisualizeBuffer && !OrigBufferMode.IsNone())
			{
				Client->ChangeBufferVisualizationMode(OrigBufferMode);
			}
			Client->Invalidate();

			if (Tiles.Num() == 0)
			{
				return FAgentBridgeResult::Fail(TEXT("ORBIT_CAPTURE_FAILED"), Warnings.Num() > 0 ? Warnings[0] : TEXT("No orbit frames captured."));
			}

			const int32 Columns = Tiles.Num() <= 4 ? 2 : (Tiles.Num() <= 6 ? 3 : 4);
			TArray<FColor> SheetPixels;
			int32 SheetW = 0, SheetH = 0;
			if (!AgentBridgeImageUtils::ComposeContactSheet(Tiles, Columns, SheetPixels, SheetW, SheetH))
			{
				return FAgentBridgeResult::Fail(TEXT("COMPOSE_FAILED"), TEXT("Failed to compose orbit contact sheet."));
			}

			const FString CaptureDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentBridge"), TEXT("Captures")));
			const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
			const FString OutputPath = FPaths::Combine(CaptureDir, FString::Printf(TEXT("%s_%s.%s"), *Prefix, *Stamp, *FileExt));
			FString SaveErr;
			if (!AgentBridgeImageUtils::SavePixelsToImage(SheetPixels, SheetW, SheetH, OutputPath, ImageFormat, Quality, SaveErr))
			{
				return FAgentBridgeResult::Fail(TEXT("SAVE_FAILED"), SaveErr);
			}
			AgentBridgeImageUtils::PruneCaptureDirectory(CaptureDir);

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("contact_sheet_path"), OutputPath);
			Data->SetStringField(TEXT("mime_type"), bUsePng ? TEXT("image/png") : TEXT("image/jpeg"));
			Data->SetStringField(TEXT("target"), TargetLabel);
			Data->SetArrayField(TEXT("center"), AgentBridgeJsonUtils::MakeVectorArray(Center));
			Data->SetNumberField(TEXT("radius"), FMath::RoundToDouble(Radius));
			Data->SetNumberField(TEXT("views"), Tiles.Num());
			Data->SetNumberField(TEXT("width"), SheetW);
			Data->SetNumberField(TEXT("height"), SheetH);

			FAgentBridgeResult Res = FAgentBridgeResult::Success(Data);
			Res.Warnings = MoveTemp(Warnings);
			return Res;
		}
	} // namespace Internal

	void RegisterTools(FAgentBridgeRegistry& Registry)
	{
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("viewport.get_camera")),
				TEXT("viewport"),
				TEXT("Get active viewport camera location, rotation, FOV, view mode, and viewport dimensions."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{}}")
			},
			&Internal::HandleGetCamera));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("viewport.capture")),
				TEXT("viewport"),
				TEXT("Capture the active editor or PIE viewport to disk (JPEG default for compact size; PNG for lossless). Supports multi-ViewMode comparison and auto-pruning."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{\"view_modes\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"format\":{\"type\":\"string\",\"enum\":[\"jpeg\",\"png\"],\"default\":\"jpeg\"},\"quality\":{\"type\":\"integer\",\"default\":85,\"minimum\":1,\"maximum\":100},\"camera_location\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"camera_rotation\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"restore_camera\":{\"type\":\"boolean\",\"default\":false},\"filename_prefix\":{\"type\":\"string\",\"default\":\"viewport\"},\"include_visible_actors\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			&Internal::HandleCapture));

		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("viewport.orbit_capture")),
				TEXT("viewport"),
				TEXT("Orbit the editor camera around target_actor or center and save a labeled multi-angle contact sheet image, restoring camera afterward."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"properties\":{\"target_actor\":{\"type\":\"string\"},\"center\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"radius\":{\"type\":\"number\"},\"pitch_deg\":{\"type\":\"number\",\"default\":-20},\"count\":{\"type\":\"integer\",\"default\":6,\"minimum\":2,\"maximum\":8},\"angles_deg\":{\"type\":\"array\",\"items\":{\"type\":\"number\"}},\"view_mode\":{\"type\":\"string\",\"default\":\"Lit\"},\"format\":{\"type\":\"string\",\"enum\":[\"jpeg\",\"png\"],\"default\":\"jpeg\"},\"quality\":{\"type\":\"integer\",\"default\":85},\"filename_prefix\":{\"type\":\"string\"}}}")
			},
			&Internal::HandleOrbitCapture));
	}
}

// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Tools/ViewportTools.h"

#include "Core/AgentBridgeJsonUtils.h"
#include "Core/AgentBridgeRegistry.h"
#include "Editor.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "LevelEditorViewport.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "RenderingThread.h"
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

		static void PruneCaptureDirectory(const FString& CaptureDir, int32 MaxFiles, int64 MaxTotalBytes)
		{
			struct FCaptureFileInfo
			{
				FString FullPath;
				FDateTime ModTime;
				int64 SizeBytes = 0;
			};

			TArray<FCaptureFileInfo> Files;
			IFileManager& FileManager = IFileManager::Get();
			FileManager.IterateDirectory(*CaptureDir, [&Files, &FileManager](const TCHAR* FilenameOrDir, bool bIsDirectory) -> bool
			{
				if (!bIsDirectory)
				{
					FCaptureFileInfo Info;
					Info.FullPath = FilenameOrDir;
					Info.ModTime = FileManager.GetTimeStamp(FilenameOrDir);
					Info.SizeBytes = FileManager.FileSize(FilenameOrDir);
					Files.Add(MoveTemp(Info));
				}
				return true;
			});

			// 新文件排前面，超出数量或总容量上限的旧文件自动删除
			Files.Sort([](const FCaptureFileInfo& A, const FCaptureFileInfo& B)
			{
				return A.ModTime > B.ModTime;
			});

			int32 KeptCount = 0;
			int64 KeptBytes = 0;
			for (int32 i = 0; i < Files.Num(); ++i)
			{
				const bool bMustKeepNewest = (i == 0 && MaxFiles > 0);
				const bool bWithinLimits = (KeptCount + 1 <= MaxFiles) && (KeptBytes + Files[i].SizeBytes <= MaxTotalBytes);
				if (bMustKeepNewest || bWithinLimits)
				{
					++KeptCount;
					KeptBytes += FMath::Max<int64>(0, Files[i].SizeBytes);
				}
				else
				{
					FileManager.Delete(*Files[i].FullPath, false, true, true);
				}
			}
		}

		static bool CaptureViewportToImage(
			FViewport* Viewport,
			const FString& OutputPath,
			EImageFormat ImageFormat,
			int32 Quality,
			int32& OutWidth,
			int32& OutHeight,
			FString& OutError)
		{
			if (Viewport == nullptr)
			{
				OutError = TEXT("Target FViewport is null.");
				return false;
			}

			const FIntPoint Size = Viewport->GetSizeXY();
			if (Size.X <= 0 || Size.Y <= 0)
			{
				OutError = TEXT("Target viewport has zero dimensions.");
				return false;
			}

			Viewport->Draw(true);
			FlushRenderingCommands();

			TArray<FColor> Pixels;
			FReadSurfaceDataFlags ReadFlags(RCM_UNorm, CubeFace_MAX);
			ReadFlags.SetLinearToGamma(false);
			if (!Viewport->ReadPixels(Pixels, ReadFlags) || Pixels.Num() != Size.X * Size.Y)
			{
				OutError = TEXT("FViewport::ReadPixels failed or returned unexpected pixel count.");
				return false;
			}

			// 强制 Alpha=255，避免部分视口或 BufferVisualization 输出透明 PNG
			for (FColor& Pixel : Pixels)
			{
				Pixel.A = 255;
			}

			IImageWrapperModule& ImageWrapperModule = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
			TSharedPtr<IImageWrapper> ImageWrapper = ImageWrapperModule.CreateImageWrapper(ImageFormat);
			if (!ImageWrapper.IsValid() || !ImageWrapper->SetRaw(Pixels.GetData(), Pixels.Num() * sizeof(FColor), Size.X, Size.Y, ERGBFormat::BGRA, 8))
			{
				OutError = TEXT("IImageWrapper::SetRaw failed.");
				return false;
			}

			const int32 CompressionArg = (ImageFormat == EImageFormat::JPEG) ? FMath::Clamp(Quality, 1, 100) : 0;
			const TArray64<uint8>& Compressed = ImageWrapper->GetCompressed(CompressionArg);
			if (Compressed.Num() == 0)
			{
				OutError = TEXT("IImageWrapper::GetCompressed returned empty buffer.");
				return false;
			}

			IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutputPath), true);
			if (!FFileHelper::SaveArrayToFile(Compressed, *OutputPath))
			{
				OutError = FString::Printf(TEXT("Failed to save image file: %s"), *OutputPath);
				return false;
			}

			OutWidth = Size.X;
			OutHeight = Size.Y;
			return true;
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
				if (!CaptureViewportToImage(PieViewport, FilePath, ImageFormat, Quality, W, H, Err))
				{
					return FAgentBridgeResult::Fail(TEXT("CAPTURE_FAILED"), Err);
				}
				PruneCaptureDirectory(CaptureDir, 50, 100LL * 1024LL * 1024LL);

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

			// 记录原始状态以便连拍后恢复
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
				if (!CaptureViewportToImage(Client->Viewport, FilePath, ImageFormat, Quality, W, H, Err))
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

			PruneCaptureDirectory(CaptureDir, 50, 100LL * 1024LL * 1024LL);

			const FVector CapturedLoc = Client->GetViewLocation();
			const FRotator CapturedRot = Client->GetViewRotation();

			// 恢复视口原始 ViewMode（相机若被显式传入且未要求恢复则保留，避免反复瞬移）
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
	}
}

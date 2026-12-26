// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Tools/E2EPreviewTools.h"

#include "Camera/PlayerCameraManager.h"
#include "Containers/Ticker.h"
#include "Core/AgentBridgeImageUtils.h"
#include "Core/AgentBridgeJobManager.h"
#include "Core/AgentBridgeJsonUtils.h"
#include "Core/AgentBridgeRegistry.h"
#include "Editor.h"
#include "Editor/EditorPerformanceSettings.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "IAssetViewport.h"
#include "InputCoreTypes.h"
#include "LevelEditor.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "PlayInEditorDataTypes.h"
#include "UnrealClient.h"

namespace AgentBridgeE2EPreviewTools
{
	namespace Internal
	{
		enum class EPreviewActionType : uint8
		{
			KeyDown,
			KeyUp,
			LookAtActor,
			LookDelta,
			ConsoleCommand
		};

		struct FScheduledPreviewAction
		{
			float TimeSec = 0.0f;
			EPreviewActionType Type = EPreviewActionType::KeyDown;
			FKey Key;
			FString TargetName;
			float YawDelta = 0.0f;
			float PitchDelta = 0.0f;
			bool bExecuted = false;
		};

		struct FCapturedPreviewFrame
		{
			float TimeSec = 0.0f;
			TArray<FColor> TilePixels;
			int32 TileW = 0;
			int32 TileH = 0;
			FString HudLabel;
		};

		static FKey ResolveFriendlyKey(const FString& RawName)
		{
			const FString Trimmed = RawName.TrimStartAndEnd();
			if (Trimmed.Equals(TEXT("Space"), ESearchCase::IgnoreCase)) return EKeys::SpaceBar;
			if (Trimmed.Equals(TEXT("Ctrl"), ESearchCase::IgnoreCase) || Trimmed.Equals(TEXT("LeftCtrl"), ESearchCase::IgnoreCase)) return EKeys::LeftControl;
			if (Trimmed.Equals(TEXT("RightCtrl"), ESearchCase::IgnoreCase)) return EKeys::RightControl;
			if (Trimmed.Equals(TEXT("Shift"), ESearchCase::IgnoreCase)) return EKeys::LeftShift;
			if (Trimmed.Equals(TEXT("LMB"), ESearchCase::IgnoreCase) || Trimmed.Equals(TEXT("LeftClick"), ESearchCase::IgnoreCase) || Trimmed.Equals(TEXT("Fire"), ESearchCase::IgnoreCase)) return EKeys::LeftMouseButton;
			if (Trimmed.Equals(TEXT("RMB"), ESearchCase::IgnoreCase) || Trimmed.Equals(TEXT("RightClick"), ESearchCase::IgnoreCase)) return EKeys::RightMouseButton;
			if (Trimmed.Equals(TEXT("MMB"), ESearchCase::IgnoreCase)) return EKeys::MiddleMouseButton;
			if (Trimmed.Equals(TEXT("1"))) return EKeys::One;
			if (Trimmed.Equals(TEXT("2"))) return EKeys::Two;
			if (Trimmed.Equals(TEXT("3"))) return EKeys::Three;
			if (Trimmed.Equals(TEXT("4"))) return EKeys::Four;
			return FKey(*Trimmed);
		}

		static AActor* FindActorInWorld(UWorld* World, const FString& Identifier)
		{
			if (World == nullptr || World->PersistentLevel == nullptr || Identifier.IsEmpty())
			{
				return nullptr;
			}
			for (AActor* Actor : World->PersistentLevel->Actors)
			{
				if (!IsValid(Actor) || Actor->IsPendingKill())
				{
					continue;
				}
				if (Actor->GetActorLabel().Equals(Identifier, ESearchCase::IgnoreCase) ||
					Actor->GetName().Equals(Identifier, ESearchCase::IgnoreCase))
				{
					return Actor;
				}
				for (const FName& Tag : Actor->Tags)
				{
					if (Tag.ToString().Equals(Identifier, ESearchCase::IgnoreCase) ||
						Tag.ToString().Equals(TEXT("THFPS_Id=") + Identifier, ESearchCase::IgnoreCase))
					{
						return Actor;
					}
				}
			}
			return nullptr;
		}

		class FE2EPreviewSession;
		static TSharedPtr<FE2EPreviewSession> GActiveSession;

		class FE2EPreviewSession : public TSharedFromThis<FE2EPreviewSession>
		{
		public:
			FAgentBridgeJobManager* JobManager = nullptr;
			FString JobId;

			float DurationSec = 1.5f;
			float CaptureFps = 6.0f;
			int32 MaxSheetFrames = 12;
			int32 MaxVideoFrames = 90;
			float TelemetryIntervalSec = 0.025f;
			bool bExportVideoFrames = false;
			bool bAutoStopPie = true;
			bool bStartedPieByUs = false;
			bool bUsePng = false;
			int32 Quality = 85;
			FString FilenamePrefix = TEXT("preview");
			FString InitialLookAtActor;
			TArray<FScheduledPreviewAction> Actions;

			// 运行态
			enum class EPhase : uint8 { WaitingPie, Running, Done };
			EPhase Phase = EPhase::WaitingPie;
			double WaitStartRealTime = 0.0;
			float ElapsedSec = 0.0f;
			float NextCaptureTime = 0.0f;
			float NextTelemetryTime = 0.0f;
			TSet<FKey> HeldKeys;

			// 统计与采样
			bool bHasBaseline = false;
			FVector StartPos = FVector::ZeroVector;
			FVector LastPos = FVector::ZeroVector;
			float TotalDistanceCm = 0.0f;
			float MaxSpeed2D = 0.0f;
			float MinSpeed2D = BIG_NUMBER;
			float BasePitch = 0.0f;
			float BaseFov = 90.0f;
			float MaxAbsPitchDelta = 0.0f;
			float MaxAbsFovDelta = 0.0f;
			TArray<TSharedPtr<FJsonValue>> TelemetrySamples;
			TArray<FCapturedPreviewFrame> CapturedFrames;
			TArray<FString> Warnings;

			FString VideoFramesDir;
			int32 VideoFrameIndex = 0;
			FDelegateHandle TickerHandle;
			bool bModifiedThrottleSetting = false;
			bool bOrigThrottleCPU = true;

			void DisableBackgroundThrottle()
			{
				if (!bModifiedThrottleSetting)
				{
					if (UEditorPerformanceSettings* PerfSettings = GetMutableDefault<UEditorPerformanceSettings>())
					{
						bOrigThrottleCPU = PerfSettings->bThrottleCPUWhenNotForeground;
						if (bOrigThrottleCPU)
						{
							PerfSettings->bThrottleCPUWhenNotForeground = false;
							bModifiedThrottleSetting = true;
						}
					}
				}
			}

			void RestoreBackgroundThrottle()
			{
				if (bModifiedThrottleSetting)
				{
					if (UEditorPerformanceSettings* PerfSettings = GetMutableDefault<UEditorPerformanceSettings>())
					{
						PerfSettings->bThrottleCPUWhenNotForeground = bOrigThrottleCPU;
					}
					bModifiedThrottleSetting = false;
				}
			}

			void Start()
			{
				WaitStartRealTime = FPlatformTime::Seconds();
				if (GEditor == nullptr)
				{
					Fail(TEXT("NO_EDITOR"), TEXT("GEditor is unavailable."));
					return;
				}

				// 临时关闭编辑器后台 3 FPS 限频，保证即使窗口在后台也能全速录制 40Hz 遥测与高帧率预览
				DisableBackgroundThrottle();

				if (!GEditor->IsPlaySessionInProgress())
				{
					bStartedPieByUs = true;
					FRequestPlaySessionParams SessionParams;
					SessionParams.SessionDestination = EPlaySessionDestinationType::InProcess;
					SessionParams.WorldType = EPlaySessionWorldType::PlayInEditor;
					if (FModuleManager::Get().IsModuleLoaded(TEXT("LevelEditor")))
					{
						FLevelEditorModule& LevelEditor = FModuleManager::GetModuleChecked<FLevelEditorModule>(TEXT("LevelEditor"));
						TSharedPtr<IAssetViewport> ActiveViewport = LevelEditor.GetFirstActiveViewport();
						if (ActiveViewport.IsValid())
						{
							SessionParams.DestinationSlateViewport = ActiveViewport;
						}
					}
					GEditor->RequestPlaySession(SessionParams);
				}

				if (bExportVideoFrames)
				{
					VideoFramesDir = FPaths::ConvertRelativePathToFull(
						FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentBridge"), TEXT("Captures"), TEXT("_tmp_") + JobId));
					IFileManager::Get().MakeDirectory(*VideoFramesDir, true);
				}

				TWeakPtr<FE2EPreviewSession> WeakSelf = AsShared();
				TickerHandle = FTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakSelf](float DeltaTime) -> bool
				{
					if (TSharedPtr<FE2EPreviewSession> Pinned = WeakSelf.Pin())
					{
						return Pinned->Tick(DeltaTime);
					}
					return false;
				}), 0.0f);
			}

			void Abort()
			{
				ReleaseAllHeldKeys();
				RestoreBackgroundThrottle();
				if (TickerHandle.IsValid())
				{
					FTicker::GetCoreTicker().RemoveTicker(TickerHandle);
					TickerHandle.Reset();
				}
				Phase = EPhase::Done;
			}

		private:
			void ReleaseAllHeldKeys()
			{
				if (GEditor != nullptr && GEditor->PlayWorld != nullptr)
				{
					if (APlayerController* PC = GEditor->PlayWorld->GetFirstPlayerController())
					{
						for (const FKey& Key : HeldKeys)
						{
							PC->InputKey(Key, IE_Released, 0.0f, false);
						}
					}
				}
				HeldKeys.Empty();
			}

			void AimAtActor(UWorld* PlayWorld, APlayerController* PC, const FString& TargetName)
			{
				AActor* Target = FindActorInWorld(PlayWorld, TargetName);
				if (Target == nullptr)
				{
					Warnings.Add(FString::Printf(TEXT("look_at actor not found in PIE world: %s"), *TargetName));
					return;
				}
				// 仅按碰撞组件计算目标中心，避免瞄准上方浮空 Debug 文字（无碰撞体时回退 Actor 位置）
				FVector Origin = Target->GetActorLocation();
				FVector Extent = FVector::ZeroVector;
				Target->GetActorBounds(true, Origin, Extent);
				if (Extent.IsNearlyZero())
				{
					Origin = Target->GetActorLocation();
				}
				FVector EyeLoc = PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector::ZeroVector;
				if (PC->PlayerCameraManager != nullptr)
				{
					EyeLoc = PC->PlayerCameraManager->GetCameraLocation();
				}
				FRotator AimRot = (Origin - EyeLoc).Rotation();
				AimRot.Roll = 0.0f;
				PC->SetControlRotation(AimRot);
			}

			void RecordTelemetry(APlayerController* PC, float TimeSec, float& OutSpeed2D, float& OutPitch, float& OutFov)
			{
				APawn* Pawn = PC->GetPawn();
				const FVector Pos = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
				const FVector Vel = Pawn ? Pawn->GetVelocity() : FVector::ZeroVector;
				OutSpeed2D = Vel.Size2D();

				FRotator CamRot = PC->GetControlRotation();
				OutFov = 90.0f;
				if (PC->PlayerCameraManager != nullptr)
				{
					CamRot = PC->PlayerCameraManager->GetCameraRotation();
					OutFov = PC->PlayerCameraManager->GetFOVAngle();
				}
				OutPitch = CamRot.Pitch;

				if (!bHasBaseline)
				{
					bHasBaseline = true;
					StartPos = Pos;
					LastPos = Pos;
					BasePitch = OutPitch;
					BaseFov = OutFov;
				}
				else
				{
					TotalDistanceCm += FVector::Dist(LastPos, Pos);
					LastPos = Pos;
				}

				MaxSpeed2D = FMath::Max(MaxSpeed2D, OutSpeed2D);
				MinSpeed2D = FMath::Min(MinSpeed2D, OutSpeed2D);
				const float PitchDelta = FMath::Abs(FRotator::NormalizeAxis(OutPitch - BasePitch));
				const float FovDelta = FMath::Abs(OutFov - BaseFov);
				MaxAbsPitchDelta = FMath::Max(MaxAbsPitchDelta, PitchDelta);
				MaxAbsFovDelta = FMath::Max(MaxAbsFovDelta, FovDelta);

				if (TelemetrySamples.Num() < 240)
				{
					TArray<TSharedPtr<FJsonValue>> Row = {
						MakeShared<FJsonValueNumber>(FMath::RoundToInt(TimeSec * 1000.0f)),
						MakeShared<FJsonValueNumber>(FMath::RoundToDouble(Pos.X)),
						MakeShared<FJsonValueNumber>(FMath::RoundToDouble(Pos.Y)),
						MakeShared<FJsonValueNumber>(FMath::RoundToDouble(Pos.Z)),
						MakeShared<FJsonValueNumber>(FMath::RoundToDouble(OutSpeed2D)),
						MakeShared<FJsonValueNumber>(FMath::RoundToDouble(OutPitch * 100.0) / 100.0),
						MakeShared<FJsonValueNumber>(FMath::RoundToDouble(CamRot.Yaw * 100.0) / 100.0),
						MakeShared<FJsonValueNumber>(FMath::RoundToDouble(OutFov * 100.0) / 100.0)
					};
					TelemetrySamples.Add(MakeShared<FJsonValueArray>(Row));
				}
			}

			void CaptureCurrentFrame(float TimeSec, float Speed2D, float Pitch, float Fov)
			{
				FViewport* PieViewport = GEditor ? GEditor->GetPIEViewport() : nullptr;
				if (PieViewport == nullptr)
				{
					return;
				}

				TArray<FColor> RawPixels;
				int32 RawW = 0, RawH = 0;
				FString Err;
				if (!AgentBridgeImageUtils::CaptureViewportPixels(PieViewport, RawPixels, RawW, RawH, Err, false))
				{
					return;
				}

				const float PitchDelta = FRotator::NormalizeAxis(Pitch - BasePitch);
				const FString Label = FString::Printf(
					TEXT("+%04dms V%d P%+.1f F%.1f"),
					FMath::RoundToInt(TimeSec * 1000.0f),
					FMath::RoundToInt(Speed2D),
					PitchDelta,
					Fov);

				// 若需要导出视频，保存 960px 宽的带水印临时帧供 Python 封 MP4
				if (bExportVideoFrames && VideoFrameIndex < MaxVideoFrames)
				{
					const int32 VidW = FMath::Min(960, RawW);
					const int32 VidH = FMath::Max(2, (FMath::RoundToInt(static_cast<float>(VidW) * static_cast<float>(RawH) / static_cast<float>(RawW)) / 2) * 2);
					TArray<FColor> VidPixels;
					AgentBridgeImageUtils::ResizePixels(RawPixels, RawW, RawH, VidW, VidH, VidPixels);
					AgentBridgeImageUtils::DrawHudLabel(VidPixels, VidW, VidH, 8, 8, Label, 2);
					const FString FramePath = FPaths::Combine(VideoFramesDir, FString::Printf(TEXT("frame_%04d.jpg"), ++VideoFrameIndex));
					FString SaveErr;
					AgentBridgeImageUtils::SavePixelsToImage(VidPixels, VidW, VidH, FramePath, EImageFormat::JPEG, 85, SaveErr);
				}

				// 同时收集 Contact Sheet 候选帧（随后若帧数超过 MaxSheetFrames 则均匀抽样）
				const int32 TileW = 480;
				const int32 TileH = FMath::Clamp(FMath::RoundToInt(static_cast<float>(TileW) * static_cast<float>(RawH) / static_cast<float>(RawW)), 180, 480);
				FCapturedPreviewFrame& Frame = CapturedFrames.Emplace_GetRef();
				Frame.TimeSec = TimeSec;
				Frame.TileW = TileW;
				Frame.TileH = TileH;
				Frame.HudLabel = Label;
				AgentBridgeImageUtils::ResizePixels(RawPixels, RawW, RawH, TileW, TileH, Frame.TilePixels);
			}

			bool Tick(float DeltaTime)
			{
				if (Phase == EPhase::Done)
				{
					return false;
				}
				if (GEditor == nullptr)
				{
					Fail(TEXT("NO_EDITOR"), TEXT("GEditor became unavailable."));
					return false;
				}

				if (Phase == EPhase::WaitingPie)
				{
					UWorld* PlayWorld = GEditor->PlayWorld;
					APlayerController* PC = PlayWorld ? PlayWorld->GetFirstPlayerController() : nullptr;
					if (PlayWorld != nullptr && PC != nullptr && PC->GetPawn() != nullptr && GEditor->GetPIEViewport() != nullptr)
					{
						Phase = EPhase::Running;
						ElapsedSec = 0.0f;
						NextCaptureTime = 0.0f;
						NextTelemetryTime = 0.0f;

						if (!InitialLookAtActor.IsEmpty())
						{
							AimAtActor(PlayWorld, PC, InitialLookAtActor);
						}

						if (JobManager)
						{
							JobManager->UpdateProgress(JobId, 0.1f, TEXT("pie_running"));
						}
						return true;
					}

					if (FPlatformTime::Seconds() - WaitStartRealTime > 10.0)
					{
						Fail(TEXT("PIE_START_TIMEOUT"), TEXT("Timed out waiting for PIE world and PlayerController."));
						return false;
					}
					return true;
				}

				// Running phase
				UWorld* PlayWorld = GEditor->PlayWorld;
				APlayerController* PC = PlayWorld ? PlayWorld->GetFirstPlayerController() : nullptr;
				if (PlayWorld == nullptr || PC == nullptr)
				{
					Fail(TEXT("PIE_ENDED_EARLY"), TEXT("PIE ended before preview duration completed."));
					return false;
				}

				// 触发当前时刻及之前的所有声明式动作
				for (FScheduledPreviewAction& Act : Actions)
				{
					if (Act.bExecuted || Act.TimeSec > ElapsedSec)
					{
						continue;
					}
					Act.bExecuted = true;
					switch (Act.Type)
					{
					case EPreviewActionType::KeyDown:
						if (Act.Key.IsValid())
						{
							PC->InputKey(Act.Key, IE_Pressed, 1.0f, false);
							HeldKeys.Add(Act.Key);
						}
						break;
					case EPreviewActionType::KeyUp:
						if (Act.Key.IsValid())
						{
							PC->InputKey(Act.Key, IE_Released, 0.0f, false);
							HeldKeys.Remove(Act.Key);
						}
						break;
					case EPreviewActionType::LookAtActor:
						AimAtActor(PlayWorld, PC, Act.TargetName);
						break;
					case EPreviewActionType::LookDelta:
					{
						FRotator Rot = PC->GetControlRotation();
						Rot.Pitch = FMath::Clamp(FRotator::NormalizeAxis(Rot.Pitch) + Act.PitchDelta, -89.0f, 89.0f);
						Rot.Yaw += Act.YawDelta;
						PC->SetControlRotation(Rot);
						break;
					}
					case EPreviewActionType::ConsoleCommand:
						if (GEngine != nullptr && !Act.TargetName.IsEmpty())
						{
							GEngine->Exec(PlayWorld, *Act.TargetName);
						}
						break;
					}
				}

				float CurSpeed2D = 0.0f;
				float CurPitch = 0.0f;
				float CurFov = 90.0f;
				const int32 MaxCaptureFrames = bExportVideoFrames ? MaxVideoFrames : MaxSheetFrames;
				const float EffectiveCaptureFps = bExportVideoFrames
					? FMath::Max(1.0f, CaptureFps)
					: FMath::Min(FMath::Max(1.0f, CaptureFps), static_cast<float>(FMath::Max(2, MaxSheetFrames - 1)) / FMath::Max(0.2f, DurationSec));
				const bool bShouldTelemetry = ElapsedSec >= NextTelemetryTime;
				const bool bShouldCapture = (ElapsedSec >= NextCaptureTime) && (CapturedFrames.Num() < MaxCaptureFrames);

				if (bShouldTelemetry || bShouldCapture)
				{
					RecordTelemetry(PC, ElapsedSec, CurSpeed2D, CurPitch, CurFov);
					if (bShouldTelemetry)
					{
						NextTelemetryTime = ElapsedSec + TelemetryIntervalSec;
					}
					if (bShouldCapture)
					{
						CaptureCurrentFrame(ElapsedSec, CurSpeed2D, CurPitch, CurFov);
						NextCaptureTime = ElapsedSec + (1.0f / FMath::Max(0.5f, EffectiveCaptureFps));
					}
				}

				if (JobManager)
				{
					const float Ratio = FMath::Clamp(ElapsedSec / FMath::Max(0.1f, DurationSec), 0.0f, 1.0f);
					JobManager->UpdateProgress(JobId, 0.1f + 0.8f * Ratio, TEXT("capturing"));
				}

				const float StepSec = FMath::Clamp(DeltaTime, 0.001f, 0.1f);
				ElapsedSec += StepSec;

				if (ElapsedSec >= DurationSec)
				{
					Finish();
					return false;
				}
				return true;
			}

			void Finish()
			{
				ReleaseAllHeldKeys();
				RestoreBackgroundThrottle();
				Phase = EPhase::Done;

				// 均匀抽样最多 MaxSheetFrames 帧拼成 1 张高可读 Contact Sheet
				TArray<FAgentBridgeImageTile> SheetTiles;
				if (CapturedFrames.Num() > 0)
				{
					const int32 TargetCount = FMath::Min(CapturedFrames.Num(), MaxSheetFrames);
					for (int32 i = 0; i < TargetCount; ++i)
					{
						const int32 SrcIdx = TargetCount == 1
							? 0
							: FMath::Clamp(FMath::RoundToInt(static_cast<float>(i) * static_cast<float>(CapturedFrames.Num() - 1) / static_cast<float>(TargetCount - 1)), 0, CapturedFrames.Num() - 1);
						const FCapturedPreviewFrame& Src = CapturedFrames[SrcIdx];
						FAgentBridgeImageTile& Tile = SheetTiles.Emplace_GetRef();
						Tile.Pixels = Src.TilePixels;
						Tile.Width = Src.TileW;
						Tile.Height = Src.TileH;
						Tile.Label = Src.HudLabel;
					}
				}

				const FString CaptureDir = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentBridge"), TEXT("Captures")));
				const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
				const FString FileExt = bUsePng ? TEXT("png") : TEXT("jpg");
				const EImageFormat ImageFormat = bUsePng ? EImageFormat::PNG : EImageFormat::JPEG;
				FString ContactSheetPath;
				int32 SheetW = 0, SheetH = 0;

				if (SheetTiles.Num() > 0)
				{
					const int32 Cols = SheetTiles.Num() <= 4 ? 2 : (SheetTiles.Num() <= 6 ? 3 : 4);
					TArray<FColor> SheetPixels;
					if (AgentBridgeImageUtils::ComposeContactSheet(SheetTiles, Cols, SheetPixels, SheetW, SheetH))
					{
						ContactSheetPath = FPaths::Combine(CaptureDir, FString::Printf(TEXT("%s_sheet_%s.%s"), *FilenamePrefix, *Stamp, *FileExt));
						FString SaveErr;
						if (!AgentBridgeImageUtils::SavePixelsToImage(SheetPixels, SheetW, SheetH, ContactSheetPath, ImageFormat, Quality, SaveErr))
						{
							Warnings.Add(SaveErr);
							ContactSheetPath.Empty();
						}
					}
				}
				AgentBridgeImageUtils::PruneCaptureDirectory(CaptureDir);

				if (bStartedPieByUs && bAutoStopPie && GEditor != nullptr && GEditor->IsPlaySessionInProgress())
				{
					GEditor->RequestEndPlayMap();
				}

				TSharedRef<FJsonObject> Summary = MakeShared<FJsonObject>();
				Summary->SetNumberField(TEXT("duration_sec"), FMath::RoundToDouble(ElapsedSec * 1000.0) / 1000.0);
				Summary->SetNumberField(TEXT("captured_frames"), CapturedFrames.Num());
				Summary->SetNumberField(TEXT("sheet_frames"), SheetTiles.Num());
				Summary->SetNumberField(TEXT("telemetry_count"), TelemetrySamples.Num());
				Summary->SetNumberField(TEXT("max_speed_2d"), FMath::RoundToDouble(MaxSpeed2D));
				Summary->SetNumberField(TEXT("min_speed_2d"), MinSpeed2D < BIG_NUMBER ? FMath::RoundToDouble(MinSpeed2D) : 0.0);
				Summary->SetNumberField(TEXT("distance_traveled_cm"), FMath::RoundToDouble(TotalDistanceCm));
				Summary->SetNumberField(TEXT("max_abs_pitch_delta_deg"), FMath::RoundToDouble(MaxAbsPitchDelta * 100.0) / 100.0);
				Summary->SetNumberField(TEXT("max_abs_fov_delta_deg"), FMath::RoundToDouble(MaxAbsFovDelta * 100.0) / 100.0);
				Summary->SetArrayField(TEXT("start_pos"), AgentBridgeJsonUtils::MakeVectorArray(StartPos));
				Summary->SetArrayField(TEXT("end_pos"), AgentBridgeJsonUtils::MakeVectorArray(LastPos));

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				if (!ContactSheetPath.IsEmpty())
				{
					Data->SetStringField(TEXT("contact_sheet_path"), ContactSheetPath);
					Data->SetStringField(TEXT("mime_type"), bUsePng ? TEXT("image/png") : TEXT("image/jpeg"));
					Data->SetNumberField(TEXT("sheet_width"), SheetW);
					Data->SetNumberField(TEXT("sheet_height"), SheetH);
				}
				if (bExportVideoFrames && VideoFrameIndex > 0)
				{
					Data->SetStringField(TEXT("video_frames_dir"), VideoFramesDir);
					Data->SetNumberField(TEXT("video_frame_count"), VideoFrameIndex);
					Data->SetNumberField(TEXT("video_fps"), CaptureFps);
				}
				Data->SetObjectField(TEXT("summary"), Summary);
				Data->SetStringField(TEXT("telemetry_columns"), TEXT("[t_ms,x,y,z,speed_2d,cam_pitch,cam_yaw,cam_fov]"));
				Data->SetArrayField(TEXT("telemetry"), TelemetrySamples);

				FAgentBridgeResult Res = FAgentBridgeResult::Success(Data);
				Res.Warnings = MoveTemp(Warnings);
				if (JobManager)
				{
					JobManager->CompleteJob(JobId, Res);
				}
				if (GActiveSession.Get() == this)
				{
					GActiveSession.Reset();
				}
			}

			void Fail(const FString& Code, const FString& Message)
			{
				Abort();
				if (bStartedPieByUs && bAutoStopPie && GEditor != nullptr && GEditor->IsPlaySessionInProgress())
				{
					GEditor->RequestEndPlayMap();
				}
				if (JobManager)
				{
					JobManager->FailJob(JobId, Code, Message);
				}
				if (GActiveSession.Get() == this)
				{
					GActiveSession.Reset();
				}
			}
		};
	} // namespace Internal

	void ShutdownActiveSessions()
	{
		if (Internal::GActiveSession.IsValid())
		{
			Internal::GActiveSession->Abort();
			Internal::GActiveSession.Reset();
		}
	}

	void RegisterTools(FAgentBridgeRegistry& Registry, FAgentBridgeJobManager& JobManager)
	{
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("e2e.start_preview")),
				TEXT("e2e"),
				TEXT("Start an asynchronous PIE action/camera preview job that injects native inputs, records 40Hz telemetry, and builds a timestamped contact sheet (plus optional video frames)."),
				EAgentBridgePermission::Exec,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{\"duration_sec\":{\"type\":\"number\",\"default\":1.5,\"minimum\":0.2,\"maximum\":15},\"look_at_actor\":{\"type\":\"string\"},\"actions\":{\"type\":\"array\",\"items\":{\"type\":\"object\"}},\"capture_fps\":{\"type\":\"number\",\"default\":6},\"max_sheet_frames\":{\"type\":\"integer\",\"default\":12},\"export_video\":{\"type\":\"boolean\",\"default\":false},\"auto_stop_pie\":{\"type\":\"boolean\",\"default\":true},\"format\":{\"type\":\"string\",\"enum\":[\"jpeg\",\"png\"],\"default\":\"jpeg\"},\"quality\":{\"type\":\"integer\",\"default\":85},\"filename_prefix\":{\"type\":\"string\",\"default\":\"preview\"}}}")
			},
			[&JobManager](const TSharedRef<FJsonObject>& Params) -> FAgentBridgeResult
			{
				if (JobManager.HasRunningJob())
				{
					return FAgentBridgeResult::Fail(TEXT("JOB_BUSY"), TEXT("Another asynchronous preview job is already running."));
				}

				TSharedRef<Internal::FE2EPreviewSession> Session = MakeShared<Internal::FE2EPreviewSession>();
				Session->JobManager = &JobManager;

				double DurationNum = 1.5;
				if (Params->TryGetNumberField(TEXT("duration_sec"), DurationNum))
				{
					Session->DurationSec = FMath::Clamp(static_cast<float>(DurationNum), 0.2f, 15.0f);
				}

				Params->TryGetBoolField(TEXT("export_video"), Session->bExportVideoFrames);
				double CaptureFpsNum = Session->bExportVideoFrames ? 12.0 : 6.0;
				if (Params->TryGetNumberField(TEXT("capture_fps"), CaptureFpsNum))
				{
					Session->CaptureFps = FMath::Clamp(static_cast<float>(CaptureFpsNum), 1.0f, 24.0f);
				}
				else
				{
					Session->CaptureFps = static_cast<float>(CaptureFpsNum);
				}

				double MaxSheetNum = 12.0;
				if (Params->TryGetNumberField(TEXT("max_sheet_frames"), MaxSheetNum))
				{
					Session->MaxSheetFrames = FMath::Clamp(static_cast<int32>(MaxSheetNum), 2, 16);
				}

				Params->TryGetBoolField(TEXT("auto_stop_pie"), Session->bAutoStopPie);
				Params->TryGetStringField(TEXT("look_at_actor"), Session->InitialLookAtActor);

				FString FormatStr = TEXT("jpeg");
				Params->TryGetStringField(TEXT("format"), FormatStr);
				Session->bUsePng = FormatStr.Equals(TEXT("png"), ESearchCase::IgnoreCase);

				double QualityNum = 85.0;
				if (Params->TryGetNumberField(TEXT("quality"), QualityNum))
				{
					Session->Quality = FMath::Clamp(static_cast<int32>(QualityNum), 1, 100);
				}

				FString Prefix = TEXT("preview");
				if (Params->TryGetStringField(TEXT("filename_prefix"), Prefix) && !Prefix.IsEmpty())
				{
					Session->FilenamePrefix = FPaths::MakeValidFileName(Prefix);
				}

				// 解析声明式动作列表
				const TArray<TSharedPtr<FJsonValue>>* ActionsArr = nullptr;
				if (Params->TryGetArrayField(TEXT("actions"), ActionsArr) && ActionsArr != nullptr)
				{
					for (const TSharedPtr<FJsonValue>& Val : *ActionsArr)
					{
						if (!Val.IsValid() || Val->Type != EJson::Object)
						{
							continue;
						}
						const TSharedPtr<FJsonObject>& Obj = Val->AsObject();
						double AtSec = 0.0;
						Obj->TryGetNumberField(TEXT("at"), AtSec);
						FString TypeStr;
						if (!Obj->TryGetStringField(TEXT("type"), TypeStr))
						{
							continue;
						}

						if (TypeStr.Equals(TEXT("key_down"), ESearchCase::IgnoreCase) || TypeStr.Equals(TEXT("key_up"), ESearchCase::IgnoreCase))
						{
							FString KeyName;
							if (Obj->TryGetStringField(TEXT("key"), KeyName))
							{
								Internal::FScheduledPreviewAction Act;
								Act.TimeSec = FMath::Max(0.0f, static_cast<float>(AtSec));
								Act.Type = TypeStr.Equals(TEXT("key_down"), ESearchCase::IgnoreCase) ? Internal::EPreviewActionType::KeyDown : Internal::EPreviewActionType::KeyUp;
								Act.Key = Internal::ResolveFriendlyKey(KeyName);
								Session->Actions.Add(Act);
							}
						}
						else if (TypeStr.Equals(TEXT("key_tap"), ESearchCase::IgnoreCase))
						{
							FString KeyName;
							if (Obj->TryGetStringField(TEXT("key"), KeyName))
							{
								double HoldSec = 0.06;
								Obj->TryGetNumberField(TEXT("hold_sec"), HoldSec);
								const FKey Resolved = Internal::ResolveFriendlyKey(KeyName);

								Internal::FScheduledPreviewAction DownAct;
								DownAct.TimeSec = FMath::Max(0.0f, static_cast<float>(AtSec));
								DownAct.Type = Internal::EPreviewActionType::KeyDown;
								DownAct.Key = Resolved;
								Session->Actions.Add(DownAct);

								Internal::FScheduledPreviewAction UpAct;
								UpAct.TimeSec = DownAct.TimeSec + FMath::Clamp(static_cast<float>(HoldSec), 0.02f, 5.0f);
								UpAct.Type = Internal::EPreviewActionType::KeyUp;
								UpAct.Key = Resolved;
								Session->Actions.Add(UpAct);
							}
						}
						else if (TypeStr.Equals(TEXT("look_at"), ESearchCase::IgnoreCase))
						{
							FString ActorName;
							if (Obj->TryGetStringField(TEXT("actor"), ActorName))
							{
								Internal::FScheduledPreviewAction Act;
								Act.TimeSec = FMath::Max(0.0f, static_cast<float>(AtSec));
								Act.Type = Internal::EPreviewActionType::LookAtActor;
								Act.TargetName = ActorName;
								Session->Actions.Add(Act);
							}
						}
						else if (TypeStr.Equals(TEXT("look_delta"), ESearchCase::IgnoreCase))
						{
							double Yaw = 0.0, Pitch = 0.0;
							Obj->TryGetNumberField(TEXT("yaw"), Yaw);
							Obj->TryGetNumberField(TEXT("pitch"), Pitch);
							Internal::FScheduledPreviewAction Act;
							Act.TimeSec = FMath::Max(0.0f, static_cast<float>(AtSec));
							Act.Type = Internal::EPreviewActionType::LookDelta;
							Act.YawDelta = static_cast<float>(Yaw);
							Act.PitchDelta = static_cast<float>(Pitch);
							Session->Actions.Add(Act);
						}
						else if (TypeStr.Equals(TEXT("console"), ESearchCase::IgnoreCase))
						{
							FString Cmd;
							if (Obj->TryGetStringField(TEXT("command"), Cmd) && !Cmd.IsEmpty())
							{
								Internal::FScheduledPreviewAction Act;
								Act.TimeSec = FMath::Max(0.0f, static_cast<float>(AtSec));
								Act.Type = Internal::EPreviewActionType::ConsoleCommand;
								Act.TargetName = Cmd;
								Session->Actions.Add(Act);
							}
						}
					}
				}

				Session->JobId = JobManager.CreateJob(TEXT("e2e.start_preview"), TEXT("starting_pie"));
				Internal::GActiveSession = Session;
				Session->Start();

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetStringField(TEXT("job_id"), Session->JobId);
				Data->SetStringField(TEXT("status"), TEXT("running"));
				Data->SetNumberField(TEXT("duration_sec"), Session->DurationSec);
				return FAgentBridgeResult::Success(Data);
			}));
	}
}

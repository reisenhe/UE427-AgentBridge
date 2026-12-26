// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Tools/RuntimeTools.h"

#include "Core/AgentBridgeLogCapture.h"
#include "Core/AgentBridgeRegistry.h"
#include "Containers/Ticker.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "HAL/PlatformMisc.h"
#include "IAssetViewport.h"
#include "LevelEditor.h"
#include "Misc/App.h"
#include "Misc/EngineVersion.h"
#include "Misc/OutputDevice.h"
#include "Modules/ModuleManager.h"
#include "PlayInEditorDataTypes.h"

#if PLATFORM_WINDOWS
#include "ILiveCodingModule.h"
#endif

namespace AgentBridgeRuntimeTools
{
	namespace Internal
	{
		/** 捕获单次 Exec 控制台命令输出的小型设备（限制长度以节省 Token）。 */
		class FScopedConsoleOutputCapture final : public FOutputDevice
		{
		public:
			virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
			{
				if (V == nullptr || Output.Len() >= 4000)
				{
					return;
				}
				if (!Output.IsEmpty())
				{
					Output.AppendChar(TEXT('\n'));
				}
				Output.Append(V);
			}

			FString Output;
		};

		static bool IsBlockedConsoleCommand(const FString& Command)
		{
			const FString Trimmed = Command.TrimStartAndEnd().ToLower();
			static const TCHAR* BlockedPrefixes[] = {
				TEXT("quit"),
				TEXT("exit"),
				TEXT("crash"),
				TEXT("debug crash"),
				TEXT("forcecrash"),
				TEXT("killall"),
				TEXT("destroyall")
			};
			for (const TCHAR* Prefix : BlockedPrefixes)
			{
				if (Trimmed.Equals(Prefix) || Trimmed.StartsWith(FString(Prefix) + TEXT(" ")))
				{
					return true;
				}
			}
			return false;
		}
	} // namespace Internal

	void RegisterTools(FAgentBridgeRegistry& Registry, FAgentBridgeLogCapture& LogCapture, TFunction<uint32()> GetPortFn)
	{
		// bridge.get_status
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("bridge.get_status")),
				TEXT("system"),
				TEXT("Get active UE 4.27 editor status, current map, PIE state, listen port, and registered tool names."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{}}")
			},
			[&Registry, GetPortFn](const TSharedRef<FJsonObject>&) -> FAgentBridgeResult
			{
				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetStringField(TEXT("project_name"), FApp::GetProjectName());
				Data->SetStringField(TEXT("engine_version"), FEngineVersion::Current().ToString());
				Data->SetNumberField(TEXT("listen_port"), static_cast<double>(GetPortFn ? GetPortFn() : 0));
				Data->SetBoolField(TEXT("in_pie"), GEditor != nullptr && GEditor->IsPlaySessionInProgress());

				if (GEditor != nullptr)
				{
					if (UWorld* EditorWorld = GEditor->GetEditorWorldContext().World())
					{
						Data->SetStringField(TEXT("map_name"), EditorWorld->GetMapName());
						Data->SetStringField(TEXT("map_package"), EditorWorld->GetOutermost()->GetName());
					}
				}

				TArray<TSharedPtr<FJsonValue>> ToolNames;
				for (const FString& Name : Registry.GetSortedToolNames())
				{
					ToolNames.Add(MakeShared<FJsonValueString>(Name));
				}
				Data->SetArrayField(TEXT("registered_tools"), ToolNames);
				return FAgentBridgeResult::Success(Data);
			}));

		// runtime.pie_control
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("runtime.pie_control")),
				TEXT("runtime"),
				TEXT("Query, start, or stop Play In Editor (PIE)."),
				EAgentBridgePermission::Exec,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"required\":[\"action\"],\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"status\",\"start\",\"stop\"]}}}")
			},
			[](const TSharedRef<FJsonObject>& Params) -> FAgentBridgeResult
			{
				if (GEditor == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("NO_EDITOR"), TEXT("GEditor is unavailable."));
				}

				FString Action;
				if (!Params->TryGetStringField(TEXT("action"), Action) || Action.IsEmpty())
				{
					return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("action (status|start|stop) is required."));
				}

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				if (Action.Equals(TEXT("status"), ESearchCase::IgnoreCase))
				{
					Data->SetBoolField(TEXT("in_pie"), GEditor->IsPlaySessionInProgress());
					Data->SetBoolField(TEXT("has_play_world"), GEditor->PlayWorld != nullptr);
					return FAgentBridgeResult::Success(Data);
				}

				if (Action.Equals(TEXT("start"), ESearchCase::IgnoreCase))
				{
					if (GEditor->IsPlaySessionInProgress())
					{
						Data->SetBoolField(TEXT("in_pie"), true);
						Data->SetStringField(TEXT("message"), TEXT("PIE is already running."));
						return FAgentBridgeResult::Success(Data);
					}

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
					Data->SetBoolField(TEXT("requested"), true);
					Data->SetStringField(TEXT("action"), TEXT("start"));
					return FAgentBridgeResult::Success(Data);
				}

				if (Action.Equals(TEXT("stop"), ESearchCase::IgnoreCase))
				{
					if (!GEditor->IsPlaySessionInProgress())
					{
						Data->SetBoolField(TEXT("in_pie"), false);
						Data->SetStringField(TEXT("message"), TEXT("PIE is not running."));
						return FAgentBridgeResult::Success(Data);
					}
					GEditor->RequestEndPlayMap();
					Data->SetBoolField(TEXT("requested"), true);
					Data->SetStringField(TEXT("action"), TEXT("stop"));
					return FAgentBridgeResult::Success(Data);
				}

				return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), FString::Printf(TEXT("Unsupported action: %s"), *Action));
			}));

		// runtime.exec_console
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("runtime.exec_console")),
				TEXT("runtime"),
				TEXT("Execute a guarded console command in the active PIE or editor world and return captured output."),
				EAgentBridgePermission::Exec,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"required\":[\"command\"],\"properties\":{\"command\":{\"type\":\"string\"},\"target_world\":{\"type\":\"string\",\"enum\":[\"auto\",\"editor\",\"pie\"],\"default\":\"auto\"}}}")
			},
			[](const TSharedRef<FJsonObject>& Params) -> FAgentBridgeResult
			{
				if (GEditor == nullptr || GEngine == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("NO_EDITOR"), TEXT("Editor/Engine unavailable."));
				}

				FString Command;
				if (!Params->TryGetStringField(TEXT("command"), Command) || Command.TrimStartAndEnd().IsEmpty())
				{
					return FAgentBridgeResult::Fail(TEXT("INVALID_ARG"), TEXT("command is required."));
				}
				if (Internal::IsBlockedConsoleCommand(Command))
				{
					return FAgentBridgeResult::Fail(TEXT("BLOCKED_COMMAND"), FString::Printf(TEXT("Blocked destructive console command: %s"), *Command));
				}

				FString TargetWorldMode = TEXT("auto");
				Params->TryGetStringField(TEXT("target_world"), TargetWorldMode);

				UWorld* TargetWorld = nullptr;
				if (TargetWorldMode.Equals(TEXT("pie"), ESearchCase::IgnoreCase))
				{
					TargetWorld = GEditor->PlayWorld;
				}
				else if (TargetWorldMode.Equals(TEXT("editor"), ESearchCase::IgnoreCase))
				{
					TargetWorld = GEditor->GetEditorWorldContext().World();
				}
				else
				{
					TargetWorld = GEditor->PlayWorld != nullptr ? GEditor->PlayWorld : GEditor->GetEditorWorldContext().World();
				}

				if (TargetWorld == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("NO_WORLD"), TEXT("No matching target world is active."));
				}

				Internal::FScopedConsoleOutputCapture Capture;
				const bool bHandled = GEngine->Exec(TargetWorld, *Command, Capture);

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetStringField(TEXT("command"), Command);
				Data->SetBoolField(TEXT("handled"), bHandled);
				Data->SetStringField(TEXT("world"), TargetWorld->GetMapName());
				Data->SetBoolField(TEXT("was_pie_world"), TargetWorld == GEditor->PlayWorld);
				Data->SetStringField(TEXT("output"), Capture.Output);
				return FAgentBridgeResult::Success(Data);
			}));

		// runtime.read_log
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("runtime.read_log")),
				TEXT("runtime"),
				TEXT("Read recent Output Log entries from the in-memory ring buffer with category, verbosity, and keyword filters."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{\"limit\":{\"type\":\"integer\",\"default\":80,\"maximum\":300},\"category\":{\"type\":\"string\"},\"min_verbosity\":{\"type\":\"string\",\"enum\":[\"VeryVerbose\",\"Verbose\",\"Log\",\"Display\",\"Warning\",\"Error\"],\"default\":\"Log\"},\"contains\":{\"type\":\"string\"}}}")
			},
			[&LogCapture](const TSharedRef<FJsonObject>& Params) -> FAgentBridgeResult
			{
				int32 Limit = 80;
				double LimitNum = 80.0;
				if (Params->TryGetNumberField(TEXT("limit"), LimitNum))
				{
					Limit = FMath::Clamp(static_cast<int32>(LimitNum), 1, 300);
				}

				FString CategoryFilter;
				Params->TryGetStringField(TEXT("category"), CategoryFilter);
				FString MinVerbosityStr = TEXT("Log");
				Params->TryGetStringField(TEXT("min_verbosity"), MinVerbosityStr);
				FString ContainsFilter;
				Params->TryGetStringField(TEXT("contains"), ContainsFilter);

				const ELogVerbosity::Type MinVerbosity = FAgentBridgeLogCapture::ParseVerbosity(MinVerbosityStr);
				const TArray<FAgentBridgeLogEntry> Entries = LogCapture.Query(Limit, CategoryFilter, MinVerbosity, ContainsFilter);

				TArray<TSharedPtr<FJsonValue>> Lines;
				Lines.Reserve(Entries.Num());
				for (const FAgentBridgeLogEntry& Entry : Entries)
				{
					Lines.Add(MakeShared<FJsonValueString>(
						FString::Printf(TEXT("[%s][%s][%s] %s"),
							*Entry.Timestamp,
							*Entry.Category.ToString(),
							FAgentBridgeLogCapture::VerbosityToString(Entry.Verbosity),
							*Entry.Message)));
				}

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetNumberField(TEXT("returned"), Lines.Num());
				Data->SetArrayField(TEXT("lines"), Lines);
				return FAgentBridgeResult::Success(Data);
			}));

		// editor.get_dirty_state
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("editor.get_dirty_state")),
				TEXT("system"),
				TEXT("List unsaved dirty maps and content assets in the active UE 4.27 editor."),
				EAgentBridgePermission::Read,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{}}")
			},
			[](const TSharedRef<FJsonObject>&) -> FAgentBridgeResult
			{
				TArray<UPackage*> DirtyWorlds;
				TArray<UPackage*> DirtyContent;
				FEditorFileUtils::GetDirtyWorldPackages(DirtyWorlds);
				FEditorFileUtils::GetDirtyContentPackages(DirtyContent);

				TArray<TSharedPtr<FJsonValue>> MapNames;
				for (UPackage* Pkg : DirtyWorlds)
				{
					if (Pkg != nullptr)
					{
						MapNames.Add(MakeShared<FJsonValueString>(Pkg->GetName()));
					}
				}
				TArray<TSharedPtr<FJsonValue>> AssetNames;
				for (UPackage* Pkg : DirtyContent)
				{
					if (Pkg != nullptr)
					{
						AssetNames.Add(MakeShared<FJsonValueString>(Pkg->GetName()));
					}
				}

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetBoolField(TEXT("has_dirty_packages"), (MapNames.Num() + AssetNames.Num()) > 0);
				Data->SetNumberField(TEXT("dirty_map_count"), MapNames.Num());
				Data->SetNumberField(TEXT("dirty_asset_count"), AssetNames.Num());
				Data->SetArrayField(TEXT("dirty_maps"), MapNames);
				Data->SetArrayField(TEXT("dirty_assets"), AssetNames);
				return FAgentBridgeResult::Success(Data);
			}));

		// editor.request_shutdown
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("editor.request_shutdown")),
				TEXT("system"),
				TEXT("Gracefully close UE4Editor if there are no unsaved dirty packages (or when force=true)."),
				EAgentBridgePermission::Exec,
				EAgentBridgeContext::Any,
				TEXT("{\"type\":\"object\",\"properties\":{\"force\":{\"type\":\"boolean\",\"default\":false}}}")
			},
			[](const TSharedRef<FJsonObject>& Params) -> FAgentBridgeResult
			{
				bool bForce = false;
				Params->TryGetBoolField(TEXT("force"), bForce);

				if (!bForce)
				{
					TArray<UPackage*> DirtyWorlds;
					TArray<UPackage*> DirtyContent;
					FEditorFileUtils::GetDirtyWorldPackages(DirtyWorlds);
					FEditorFileUtils::GetDirtyContentPackages(DirtyContent);
					if (DirtyWorlds.Num() > 0 || DirtyContent.Num() > 0)
					{
						FString List;
						for (UPackage* Pkg : DirtyWorlds) { if (Pkg) { List += Pkg->GetName() + TEXT(", "); } }
						for (UPackage* Pkg : DirtyContent) { if (Pkg) { List += Pkg->GetName() + TEXT(", "); } }
						return FAgentBridgeResult::Fail(
							TEXT("DIRTY_PACKAGES"),
							FString::Printf(TEXT("Refusing shutdown due to %d unsaved dirty package(s): %sSave first or pass force=true."), DirtyWorlds.Num() + DirtyContent.Num(), *List));
					}
				}

				// 延后 150ms 退出，确保当前 HTTP JSON 响应先完整发送回客户端
				FTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float) -> bool
				{
					if (GEditor != nullptr && GEditor->IsPlaySessionInProgress())
					{
						GEditor->RequestEndPlayMap();
					}
					FPlatformMisc::RequestExit(false);
					return false;
				}), 0.15f);

				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetBoolField(TEXT("shutdown_requested"), true);
				Data->SetBoolField(TEXT("forced"), bForce);
				return FAgentBridgeResult::Success(Data);
			}));

		// runtime.live_coding_compile
		Registry.RegisterTool(MakeShared<FFunctionalAgentBridgeTool>(
			FAgentBridgeToolSpec{
				FName(TEXT("runtime.live_coding_compile")),
				TEXT("runtime"),
				TEXT("Trigger in-editor Live Coding hot compile for .cpp implementation changes (requires Live Coding enabled in editor; use ue_cli_safe_restart_editor for header/reflection edits)."),
				EAgentBridgePermission::Exec,
				EAgentBridgeContext::EditorOnly,
				TEXT("{\"type\":\"object\",\"properties\":{}}")
			},
			[](const TSharedRef<FJsonObject>&) -> FAgentBridgeResult
			{
#if PLATFORM_WINDOWS
				ILiveCodingModule* LiveCoding = FModuleManager::GetModulePtr<ILiveCodingModule>(LIVE_CODING_MODULE_NAME);
				if (LiveCoding == nullptr)
				{
					return FAgentBridgeResult::Fail(TEXT("LIVE_CODING_UNAVAILABLE"), TEXT("LiveCoding module is not loaded. Use ue_cli_safe_restart_editor instead."));
				}
				if (!LiveCoding->IsEnabledForSession())
				{
					return FAgentBridgeResult::Fail(TEXT("LIVE_CODING_DISABLED"), TEXT("Live Coding is disabled in this editor session (enable it in Editor Preferences -> Live Coding, or use ue_cli_safe_restart_editor)."));
				}
				if (LiveCoding->IsCompiling())
				{
					return FAgentBridgeResult::Fail(TEXT("LIVE_CODING_BUSY"), TEXT("A Live Coding compile is already in progress."));
				}

				LiveCoding->Compile();
				TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
				Data->SetBoolField(TEXT("started"), true);
				Data->SetStringField(TEXT("note"), TEXT("Live Coding triggered asynchronously; inspect runtime.read_log (category=LogLiveCoding) for completion status."));
				return FAgentBridgeResult::Success(Data);
#else
				return FAgentBridgeResult::Fail(TEXT("UNSUPPORTED_PLATFORM"), TEXT("Live Coding is only supported on Windows."));
#endif
			}));
	}
}

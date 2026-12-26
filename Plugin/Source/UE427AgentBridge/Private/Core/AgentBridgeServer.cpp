// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Core/AgentBridgeServer.h"

#include "Core/AgentBridgeJobManager.h"
#include "Core/AgentBridgeRegistry.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpPath.h"
#include "HttpServerModule.h"
#include "HttpServerRequest.h"
#include "HttpServerResponse.h"
#include "IHttpRouter.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SocketSubsystem.h"
#include "Sockets.h"

DEFINE_LOG_CATEGORY_STATIC(LogAgentBridgeServer, Log, All);

namespace AgentBridgeServerConstants
{
	static const FString ProtocolVersion(TEXT("1.0"));
}

FAgentBridgeServer::FAgentBridgeServer(FAgentBridgeRegistry& InRegistry, FAgentBridgeJobManager& InJobManager)
	: Registry(InRegistry)
	, JobManager(InJobManager)
{
}

FAgentBridgeServer::~FAgentBridgeServer()
{
	Stop();
}

bool FAgentBridgeServer::FindAvailableLoopbackPort(uint32 PortStart, uint32 PortEnd, uint32& OutPort) const
{
	ISocketSubsystem* SocketSubsystem = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	if (SocketSubsystem == nullptr)
	{
		OutPort = PortStart;
		return true;
	}

	for (uint32 Candidate = PortStart; Candidate <= PortEnd; ++Candidate)
	{
		FSocket* ProbeSocket = SocketSubsystem->CreateSocket(NAME_Stream, TEXT("AgentBridgePortProbe"), false);
		if (ProbeSocket == nullptr)
		{
			continue;
		}

		TSharedRef<FInternetAddr> Addr = SocketSubsystem->CreateInternetAddr();
		bool bValidIp = false;
		Addr->SetIp(TEXT("127.0.0.1"), bValidIp);
		Addr->SetPort(static_cast<int32>(Candidate));

		const bool bBound = bValidIp && ProbeSocket->Bind(*Addr);
		ProbeSocket->Close();
		SocketSubsystem->DestroySocket(ProbeSocket);

		if (bBound)
		{
			OutPort = Candidate;
			return true;
		}
	}

	return false;
}

void FAgentBridgeServer::ConfigureLoopbackBindOverride(uint32 Port) const
{
	if (GConfig == nullptr)
	{
		return;
	}

	static const FString Section(TEXT("HTTPServer.Listeners"));
	TArray<FString> Overrides;
	GConfig->GetArray(*Section, TEXT("ListenerOverrides"), Overrides, GEngineIni);

	const FString PortToken = FString::Printf(TEXT("Port=%u"), Port);
	Overrides.RemoveAll([&PortToken](const FString& Item) { return Item.Contains(PortToken); });
	Overrides.Add(FString::Printf(TEXT("(Port=%u,BindAddress=127.0.0.1)"), Port));
	GConfig->SetArray(*Section, TEXT("ListenerOverrides"), Overrides, GEngineIni);
}

FString FAgentBridgeServer::GenerateSessionToken()
{
	return FGuid::NewGuid().ToString(EGuidFormats::Digits) + FGuid::NewGuid().ToString(EGuidFormats::Digits);
}

FString FAgentBridgeServer::SerializeCompactJson(const TSharedRef<FJsonObject>& JsonObject)
{
	FString Output;
	const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Output);
	FJsonSerializer::Serialize(JsonObject, Writer);
	return Output;
}

TSharedRef<FJsonObject> FAgentBridgeServer::BuildEnvelope(const FAgentBridgeResult& Result, const FString& ToolName, double DurationMs)
{
	TSharedRef<FJsonObject> Envelope = MakeShared<FJsonObject>();
	Envelope->SetBoolField(TEXT("ok"), Result.bOk);
	if (Result.Data.IsValid())
	{
		Envelope->SetObjectField(TEXT("data"), Result.Data);
	}
	else
	{
		Envelope->SetField(TEXT("data"), MakeShared<FJsonValueNull>());
	}

	TArray<TSharedPtr<FJsonValue>> WarningValues;
	for (const FString& Warning : Result.Warnings)
	{
		WarningValues.Add(MakeShared<FJsonValueString>(Warning));
	}
	Envelope->SetArrayField(TEXT("warnings"), WarningValues);

	if (!Result.bOk)
	{
		TSharedRef<FJsonObject> ErrorObj = MakeShared<FJsonObject>();
		ErrorObj->SetStringField(TEXT("code"), Result.ErrorCode.IsEmpty() ? TEXT("ERROR") : Result.ErrorCode);
		ErrorObj->SetStringField(TEXT("message"), Result.ErrorMessage);
		Envelope->SetObjectField(TEXT("error"), ErrorObj);
	}
	else
	{
		Envelope->SetField(TEXT("error"), MakeShared<FJsonValueNull>());
	}

	TSharedRef<FJsonObject> MetaObj = MakeShared<FJsonObject>();
	MetaObj->SetStringField(TEXT("tool"), ToolName);
	MetaObj->SetNumberField(TEXT("duration_ms"), FMath::RoundToDouble(DurationMs * 100.0) / 100.0);
	MetaObj->SetStringField(TEXT("protocol_version"), AgentBridgeServerConstants::ProtocolVersion);
	if (!Result.TransactionId.IsEmpty())
	{
		MetaObj->SetStringField(TEXT("transaction_id"), Result.TransactionId);
	}
	Envelope->SetObjectField(TEXT("meta"), MetaObj);
	return Envelope;
}

bool FAgentBridgeServer::ValidateRequestSecurity(
	const FHttpServerRequest& Request,
	bool bRequireToken,
	FString& OutErrorCode,
	FString& OutErrorMessage) const
{
	// 校验 Host 头仅允许本机环回，防止 DNS Rebinding
	for (const TPair<FString, TArray<FString>>& Header : Request.Headers)
	{
		if (Header.Key.Equals(TEXT("host"), ESearchCase::IgnoreCase) && Header.Value.Num() > 0)
		{
			const FString& Host = Header.Value[0];
			const bool bAllowedHost =
				Host.StartsWith(TEXT("127.0.0.1")) ||
				Host.StartsWith(TEXT("localhost")) ||
				Host.StartsWith(TEXT("[::1]"));
			if (!bAllowedHost)
			{
				OutErrorCode = TEXT("FORBIDDEN_HOST");
				OutErrorMessage = TEXT("Only localhost/127.0.0.1 Host headers are permitted.");
				return false;
			}
		}
	}

	if (!bRequireToken)
	{
		return true;
	}

	const FString ExpectedAuth = TEXT("Bearer ") + SessionToken;
	for (const TPair<FString, TArray<FString>>& Header : Request.Headers)
	{
		if (Header.Key.Equals(TEXT("authorization"), ESearchCase::IgnoreCase) && Header.Value.Num() > 0)
		{
			if (Header.Value[0].Equals(ExpectedAuth, ESearchCase::CaseSensitive))
			{
				return true;
			}
		}
	}

	OutErrorCode = TEXT("UNAUTHORIZED");
	OutErrorMessage = TEXT("Missing or invalid Bearer token. Read Saved/AgentBridge/session.json.");
	return false;
}

bool FAgentBridgeServer::WriteSessionFile() const
{
	const FString Dir = FPaths::GetPath(SessionFilePath);
	IFileManager::Get().MakeDirectory(*Dir, true);

	TSharedRef<FJsonObject> SessionObj = MakeShared<FJsonObject>();
	SessionObj->SetNumberField(TEXT("pid"), static_cast<double>(FPlatformProcess::GetCurrentProcessId()));
	SessionObj->SetNumberField(TEXT("port"), static_cast<double>(ListenPort));
	SessionObj->SetStringField(TEXT("token"), SessionToken);
	SessionObj->SetStringField(TEXT("project_name"), FApp::GetProjectName());
	SessionObj->SetStringField(TEXT("project_file"), FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath()));
	SessionObj->SetStringField(TEXT("protocol_version"), AgentBridgeServerConstants::ProtocolVersion);
	SessionObj->SetStringField(TEXT("started_at"), FDateTime::UtcNow().ToIso8601());

	const FString JsonText = SerializeCompactJson(SessionObj);
	return FFileHelper::SaveStringToFile(JsonText, *SessionFilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

void FAgentBridgeServer::RemoveSessionFile() const
{
	if (!SessionFilePath.IsEmpty() && FPaths::FileExists(SessionFilePath))
	{
		IFileManager::Get().Delete(*SessionFilePath, false, true, true);
	}
}

bool FAgentBridgeServer::Start(uint32 PortRangeStart, uint32 PortRangeEnd)
{
	if (bRunning)
	{
		return true;
	}

	if (!FindAvailableLoopbackPort(PortRangeStart, PortRangeEnd, ListenPort))
	{
		UE_LOG(LogAgentBridgeServer, Error, TEXT("No available loopback port found in range %u-%u."), PortRangeStart, PortRangeEnd);
		return false;
	}

	ConfigureLoopbackBindOverride(ListenPort);
	SessionToken = GenerateSessionToken();
	SessionFilePath = FPaths::ConvertRelativePathToFull(FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentBridge"), TEXT("session.json")));

	FHttpServerModule& HttpServerModule = FHttpServerModule::Get();
	HttpRouter = HttpServerModule.GetHttpRouter(ListenPort);
	if (!HttpRouter.IsValid())
	{
		UE_LOG(LogAgentBridgeServer, Error, TEXT("Failed to acquire UE4 HTTPServer router on port %u."), ListenPort);
		return false;
	}

	// GET /v1/health
	RouteHandles.Add(HttpRouter->BindRoute(
		FHttpPath(TEXT("/v1/health")),
		EHttpServerRequestVerbs::VERB_GET,
		[this](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete) -> bool
		{
			FString ErrCode, ErrMsg;
			if (!ValidateRequestSecurity(Request, false, ErrCode, ErrMsg))
			{
				const FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(ErrCode, ErrMsg);
				TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(FailRes, TEXT("health"), 0.0)), TEXT("application/json"));
				Resp->Code = EHttpServerResponseCodes::Denied;
				OnComplete(MoveTemp(Resp));
				return true;
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("status"), TEXT("alive"));
			Data->SetStringField(TEXT("project_name"), FApp::GetProjectName());
			Data->SetBoolField(TEXT("in_pie"), GEditor != nullptr && GEditor->IsPlaySessionInProgress());
			Data->SetStringField(TEXT("protocol_version"), AgentBridgeServerConstants::ProtocolVersion);
			const FAgentBridgeResult Res = FAgentBridgeResult::Success(Data);
			OnComplete(FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(Res, TEXT("health"), 0.0)), TEXT("application/json")));
			return true;
		}));

	// GET /v1/capabilities
	RouteHandles.Add(HttpRouter->BindRoute(
		FHttpPath(TEXT("/v1/capabilities")),
		EHttpServerRequestVerbs::VERB_GET,
		[this](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete) -> bool
		{
			FString ErrCode, ErrMsg;
			if (!ValidateRequestSecurity(Request, true, ErrCode, ErrMsg))
			{
				const FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(ErrCode, ErrMsg);
				TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(FailRes, TEXT("capabilities"), 0.0)), TEXT("application/json"));
				Resp->Code = EHttpServerResponseCodes::Denied;
				OnComplete(MoveTemp(Resp));
				return true;
			}

			TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetStringField(TEXT("project_name"), FApp::GetProjectName());
			Data->SetStringField(TEXT("protocol_version"), AgentBridgeServerConstants::ProtocolVersion);
			Data->SetArrayField(TEXT("tools"), Registry.BuildCapabilitiesJson());
			const FAgentBridgeResult Res = FAgentBridgeResult::Success(Data);
			OnComplete(FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(Res, TEXT("capabilities"), 0.0)), TEXT("application/json")));
			return true;
		}));

	// GET /v1/jobs/:job_id
	RouteHandles.Add(HttpRouter->BindRoute(
		FHttpPath(TEXT("/v1/jobs/:job_id")),
		EHttpServerRequestVerbs::VERB_GET,
		[this](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete) -> bool
		{
			FString ErrCode, ErrMsg;
			if (!ValidateRequestSecurity(Request, true, ErrCode, ErrMsg))
			{
				const FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(ErrCode, ErrMsg);
				TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(FailRes, TEXT("jobs"), 0.0)), TEXT("application/json"));
				Resp->Code = EHttpServerResponseCodes::Denied;
				OnComplete(MoveTemp(Resp));
				return true;
			}

			const FString* JobIdPtr = Request.PathParams.Find(TEXT("job_id"));
			const FString JobId = JobIdPtr ? *JobIdPtr : FString();
			const TSharedPtr<FJsonObject> JobObj = JobManager.BuildJobJson(JobId);
			if (!JobObj.IsValid())
			{
				const FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(TEXT("JOB_NOT_FOUND"), FString::Printf(TEXT("Job not found: %s"), *JobId));
				TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(FailRes, TEXT("jobs"), 0.0)), TEXT("application/json"));
				Resp->Code = EHttpServerResponseCodes::NotFound;
				OnComplete(MoveTemp(Resp));
				return true;
			}

			const FAgentBridgeResult Res = FAgentBridgeResult::Success(JobObj.ToSharedRef());
			OnComplete(FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(Res, TEXT("jobs"), 0.0)), TEXT("application/json")));
			return true;
		}));

	// POST /v1/tools/:tool_name
	RouteHandles.Add(HttpRouter->BindRoute(
		FHttpPath(TEXT("/v1/tools/:tool_name")),
		EHttpServerRequestVerbs::VERB_POST,
		[this](const FHttpServerRequest& Request, const FHttpResultCallback& OnComplete) -> bool
		{
			FString ErrCode, ErrMsg;
			if (!ValidateRequestSecurity(Request, true, ErrCode, ErrMsg))
			{
				const FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(ErrCode, ErrMsg);
				TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(FailRes, TEXT("tools"), 0.0)), TEXT("application/json"));
				Resp->Code = EHttpServerResponseCodes::Denied;
				OnComplete(MoveTemp(Resp));
				return true;
			}

			const FString* ToolNamePtr = Request.PathParams.Find(TEXT("tool_name"));
			const FString ToolName = ToolNamePtr ? *ToolNamePtr : FString();
			if (ToolName.IsEmpty())
			{
				const FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(TEXT("INVALID_PATH"), TEXT("Missing tool_name path parameter."));
				TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(FailRes, TEXT(""), 0.0)), TEXT("application/json"));
				Resp->Code = EHttpServerResponseCodes::BadRequest;
				OnComplete(MoveTemp(Resp));
				return true;
			}

			TSharedPtr<FJsonObject> ParamsObj = MakeShared<FJsonObject>();
			if (Request.Body.Num() > 0)
			{
				FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Request.Body.GetData()), Request.Body.Num());
				const FString BodyStr(Converted.Length(), Converted.Get());
				if (!BodyStr.TrimStartAndEnd().IsEmpty())
				{
					TSharedPtr<FJsonObject> ParsedObj;
					const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(BodyStr);
					if (!FJsonSerializer::Deserialize(Reader, ParsedObj) || !ParsedObj.IsValid())
					{
						const FAgentBridgeResult FailRes = FAgentBridgeResult::Fail(TEXT("INVALID_JSON"), TEXT("Request body must be a valid JSON object."));
						TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(FailRes, ToolName, 0.0)), TEXT("application/json"));
						Resp->Code = EHttpServerResponseCodes::BadRequest;
						OnComplete(MoveTemp(Resp));
						return true;
					}
					ParamsObj = ParsedObj;
				}
			}

			double DurationMs = 0.0;
			const FAgentBridgeResult Result = Registry.ExecuteTool(FName(*ToolName), ParamsObj.ToSharedRef(), DurationMs);
			TUniquePtr<FHttpServerResponse> Resp = FHttpServerResponse::Create(SerializeCompactJson(BuildEnvelope(Result, ToolName, DurationMs)), TEXT("application/json"));
			Resp->Code = Result.bOk ? EHttpServerResponseCodes::Ok : EHttpServerResponseCodes::BadRequest;
			OnComplete(MoveTemp(Resp));
			return true;
		}));

	HttpServerModule.StartAllListeners();
	bRunning = true;
	WriteSessionFile();
	UE_LOG(LogAgentBridgeServer, Log, TEXT("UE427AgentBridge listening on http://127.0.0.1:%u (session: %s)"), ListenPort, *SessionFilePath);
	return true;
}

void FAgentBridgeServer::Stop()
{
	if (!bRunning)
	{
		return;
	}

	if (HttpRouter.IsValid())
	{
		for (const FHttpRouteHandle& Handle : RouteHandles)
		{
			HttpRouter->UnbindRoute(Handle);
		}
		RouteHandles.Empty();
		HttpRouter.Reset();
	}

	RemoveSessionFile();
	ListenPort = 0;
	bRunning = false;
	UE_LOG(LogAgentBridgeServer, Log, TEXT("UE427AgentBridge stopped."));
}

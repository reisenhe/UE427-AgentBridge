// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Core/AgentBridgeJobManager.h"

#include "HAL/PlatformTime.h"
#include "Misc/ScopeLock.h"

namespace AgentBridgeJobInternal
{
	static const TCHAR* StatusToString(EAgentBridgeJobStatus Status)
	{
		switch (Status)
		{
		case EAgentBridgeJobStatus::Running: return TEXT("running");
		case EAgentBridgeJobStatus::Succeeded: return TEXT("succeeded");
		case EAgentBridgeJobStatus::Failed: return TEXT("failed");
		default: return TEXT("running");
		}
	}
}

FString FAgentBridgeJobManager::CreateJob(const FString& ToolName, const FString& InitialMessage)
{
	FScopeLock Lock(&Mutex);
	const FString JobId = FString::Printf(TEXT("job_%04d"), NextSerial++);
	FAgentBridgeJobRecord Record;
	Record.JobId = JobId;
	Record.ToolName = ToolName;
	Record.Status = EAgentBridgeJobStatus::Running;
	Record.Progress = 0.0f;
	Record.Message = InitialMessage;
	Record.StartedSec = FPlatformTime::Seconds();

	Jobs.Add(JobId, MoveTemp(Record));
	CreationOrder.Add(JobId);
	TrimOldCompletedJobs();
	return JobId;
}

void FAgentBridgeJobManager::UpdateProgress(const FString& JobId, float Progress, const FString& Message)
{
	FScopeLock Lock(&Mutex);
	if (FAgentBridgeJobRecord* Rec = Jobs.Find(JobId))
	{
		Rec->Progress = FMath::Clamp(Progress, 0.0f, 1.0f);
		if (!Message.IsEmpty())
		{
			Rec->Message = Message;
		}
	}
}

void FAgentBridgeJobManager::CompleteJob(const FString& JobId, const FAgentBridgeResult& Result)
{
	FScopeLock Lock(&Mutex);
	if (FAgentBridgeJobRecord* Rec = Jobs.Find(JobId))
	{
		Rec->Status = Result.bOk ? EAgentBridgeJobStatus::Succeeded : EAgentBridgeJobStatus::Failed;
		Rec->Progress = 1.0f;
		Rec->Message = Result.bOk ? TEXT("completed") : Result.ErrorMessage;
		Rec->Result = Result;
		Rec->FinishedSec = FPlatformTime::Seconds();
	}
	TrimOldCompletedJobs();
}

void FAgentBridgeJobManager::FailJob(const FString& JobId, const FString& ErrorCode, const FString& ErrorMessage)
{
	CompleteJob(JobId, FAgentBridgeResult::Fail(ErrorCode, ErrorMessage));
}

bool FAgentBridgeJobManager::HasRunningJob() const
{
	FScopeLock Lock(&Mutex);
	for (const TPair<FString, FAgentBridgeJobRecord>& Pair : Jobs)
	{
		if (Pair.Value.Status == EAgentBridgeJobStatus::Running)
		{
			return true;
		}
	}
	return false;
}

TSharedPtr<FJsonObject> FAgentBridgeJobManager::BuildJobJson(const FString& JobId) const
{
	FScopeLock Lock(&Mutex);
	const FAgentBridgeJobRecord* Rec = Jobs.Find(JobId);
	if (Rec == nullptr)
	{
		return nullptr;
	}

	TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetStringField(TEXT("job_id"), Rec->JobId);
	Obj->SetStringField(TEXT("tool"), Rec->ToolName);
	Obj->SetStringField(TEXT("status"), AgentBridgeJobInternal::StatusToString(Rec->Status));
	Obj->SetNumberField(TEXT("progress"), FMath::RoundToDouble(Rec->Progress * 100.0) / 100.0);
	Obj->SetStringField(TEXT("message"), Rec->Message);

	const double EndTime = Rec->FinishedSec > 0.0 ? Rec->FinishedSec : FPlatformTime::Seconds();
	Obj->SetNumberField(TEXT("elapsed_ms"), FMath::RoundToDouble((EndTime - Rec->StartedSec) * 1000.0));

	if (Rec->Status == EAgentBridgeJobStatus::Succeeded && Rec->Result.Data.IsValid())
	{
		Obj->SetObjectField(TEXT("result"), Rec->Result.Data);
	}
	if (Rec->Result.Warnings.Num() > 0)
	{
		TArray<TSharedPtr<FJsonValue>> WarnArr;
		for (const FString& W : Rec->Result.Warnings)
		{
			WarnArr.Add(MakeShared<FJsonValueString>(W));
		}
		Obj->SetArrayField(TEXT("warnings"), WarnArr);
	}
	if (Rec->Status == EAgentBridgeJobStatus::Failed)
	{
		TSharedRef<FJsonObject> ErrObj = MakeShared<FJsonObject>();
		ErrObj->SetStringField(TEXT("code"), Rec->Result.ErrorCode.IsEmpty() ? TEXT("JOB_FAILED") : Rec->Result.ErrorCode);
		ErrObj->SetStringField(TEXT("message"), Rec->Result.ErrorMessage);
		Obj->SetObjectField(TEXT("error"), ErrObj);
	}
	return Obj;
}

void FAgentBridgeJobManager::TrimOldCompletedJobs()
{
	while (CreationOrder.Num() > MaxRetainedJobs)
	{
		bool bRemovedAny = false;
		for (int32 i = 0; i < CreationOrder.Num(); ++i)
		{
			const FAgentBridgeJobRecord* Rec = Jobs.Find(CreationOrder[i]);
			if (Rec == nullptr || Rec->Status != EAgentBridgeJobStatus::Running)
			{
				Jobs.Remove(CreationOrder[i]);
				CreationOrder.RemoveAt(i);
				bRemovedAny = true;
				break;
			}
		}
		if (!bRemovedAny)
		{
			break;
		}
	}
}

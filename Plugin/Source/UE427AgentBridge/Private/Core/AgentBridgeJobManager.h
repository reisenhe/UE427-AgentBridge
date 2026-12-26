// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "AgentBridgeTypes.h"

enum class EAgentBridgeJobStatus : uint8
{
	Running,
	Succeeded,
	Failed
};

struct FAgentBridgeJobRecord
{
	FString JobId;
	FString ToolName;
	EAgentBridgeJobStatus Status = EAgentBridgeJobStatus::Running;
	float Progress = 0.0f;
	FString Message;
	FAgentBridgeResult Result;
	double StartedSec = 0.0;
	double FinishedSec = 0.0;
};

/** 轻量级异步 Job 状态管理器，供多帧 PIE 预览录制与未来长时 E2E / 媒体任务共用。 */
class FAgentBridgeJobManager
{
public:
	FString CreateJob(const FString& ToolName, const FString& InitialMessage = TEXT("running"));
	void UpdateProgress(const FString& JobId, float Progress, const FString& Message);
	void CompleteJob(const FString& JobId, const FAgentBridgeResult& Result);
	void FailJob(const FString& JobId, const FString& ErrorCode, const FString& ErrorMessage);

	/** 将指定 Job 序列化为紧凑状态 JSON；若不存在返回 nullptr。 */
	TSharedPtr<FJsonObject> BuildJobJson(const FString& JobId) const;

	bool HasRunningJob() const;

private:
	void TrimOldCompletedJobs();

	mutable FCriticalSection Mutex;
	TMap<FString, FAgentBridgeJobRecord> Jobs;
	TArray<FString> CreationOrder;
	int32 NextSerial = 1;
	int32 MaxRetainedJobs = 20;
};

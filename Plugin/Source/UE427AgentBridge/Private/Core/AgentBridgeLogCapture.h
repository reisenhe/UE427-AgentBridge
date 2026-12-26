// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Misc/OutputDevice.h"

struct FAgentBridgeLogEntry
{
	FString Timestamp;
	FName Category;
	ELogVerbosity::Type Verbosity = ELogVerbosity::Log;
	FString Message;
};

/** 挂载到 GLog 的环形缓冲采集器，供 runtime.read_log 低开销读取最新日志切片。 */
class FAgentBridgeLogCapture final : public FOutputDevice
{
public:
	explicit FAgentBridgeLogCapture(int32 InCapacity = 2000);
	virtual ~FAgentBridgeLogCapture() override;

	void Attach();
	void Detach();

	virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override;

	/** 按分类、最低日志等级和关键词过滤，返回最新的 Limit 条记录（时间升序）。 */
	TArray<FAgentBridgeLogEntry> Query(int32 Limit, const FString& CategoryFilter, ELogVerbosity::Type MinVerbosity, const FString& ContainsFilter) const;

	static ELogVerbosity::Type ParseVerbosity(const FString& VerbosityName);
	static const TCHAR* VerbosityToString(ELogVerbosity::Type Verbosity);

private:
	int32 Capacity = 2000;
	bool bAttached = false;
	mutable FCriticalSection Mutex;
	TArray<FAgentBridgeLogEntry> Buffer;
	int32 WriteIndex = 0;
	int32 TotalWritten = 0;
};

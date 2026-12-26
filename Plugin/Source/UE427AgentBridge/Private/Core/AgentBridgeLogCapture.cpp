// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Core/AgentBridgeLogCapture.h"

#include "CoreGlobals.h"
#include "Misc/DateTime.h"
#include "Misc/ScopeLock.h"

FAgentBridgeLogCapture::FAgentBridgeLogCapture(int32 InCapacity)
	: Capacity(FMath::Clamp(InCapacity, 100, 10000))
{
	Buffer.SetNum(Capacity);
}

FAgentBridgeLogCapture::~FAgentBridgeLogCapture()
{
	Detach();
}

void FAgentBridgeLogCapture::Attach()
{
	if (!bAttached && GLog != nullptr)
	{
		GLog->AddOutputDevice(this);
		bAttached = true;
	}
}

void FAgentBridgeLogCapture::Detach()
{
	if (bAttached && GLog != nullptr)
	{
		GLog->RemoveOutputDevice(this);
		bAttached = false;
	}
}

void FAgentBridgeLogCapture::Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category)
{
	if (V == nullptr)
	{
		return;
	}

	FScopeLock Lock(&Mutex);
	FAgentBridgeLogEntry& Slot = Buffer[WriteIndex];
	Slot.Timestamp = FDateTime::Now().ToString(TEXT("%H:%M:%S.%s"));
	Slot.Category = Category;
	Slot.Verbosity = Verbosity;
	Slot.Message = V;

	WriteIndex = (WriteIndex + 1) % Capacity;
	++TotalWritten;
}

TArray<FAgentBridgeLogEntry> FAgentBridgeLogCapture::Query(
	int32 Limit,
	const FString& CategoryFilter,
	ELogVerbosity::Type MinVerbosity,
	const FString& ContainsFilter) const
{
	FScopeLock Lock(&Mutex);
	const int32 ClampedLimit = FMath::Clamp(Limit, 1, 300);
	const int32 Available = FMath::Min(TotalWritten, Capacity);
	TArray<FAgentBridgeLogEntry> ReversedMatches;
	ReversedMatches.Reserve(ClampedLimit);

	// 在 UE 中数值越小越严重（Fatal=1, Error=2, Warning=3, Display=4, Log=5, Verbose=6, VeryVerbose=7）
	for (int32 Offset = 0; Offset < Available && ReversedMatches.Num() < ClampedLimit; ++Offset)
	{
		const int32 Index = (WriteIndex - 1 - Offset + Capacity) % Capacity;
		const FAgentBridgeLogEntry& Entry = Buffer[Index];

		if (static_cast<uint8>(Entry.Verbosity) > static_cast<uint8>(MinVerbosity))
		{
			continue;
		}
		if (!CategoryFilter.IsEmpty() && !Entry.Category.ToString().Contains(CategoryFilter, ESearchCase::IgnoreCase))
		{
			continue;
		}
		if (!ContainsFilter.IsEmpty() && !Entry.Message.Contains(ContainsFilter, ESearchCase::IgnoreCase))
		{
			continue;
		}

		ReversedMatches.Add(Entry);
	}

	Algo::Reverse(ReversedMatches);
	return ReversedMatches;
}

ELogVerbosity::Type FAgentBridgeLogCapture::ParseVerbosity(const FString& VerbosityName)
{
	if (VerbosityName.Equals(TEXT("Error"), ESearchCase::IgnoreCase)) return ELogVerbosity::Error;
	if (VerbosityName.Equals(TEXT("Warning"), ESearchCase::IgnoreCase)) return ELogVerbosity::Warning;
	if (VerbosityName.Equals(TEXT("Display"), ESearchCase::IgnoreCase)) return ELogVerbosity::Display;
	if (VerbosityName.Equals(TEXT("Log"), ESearchCase::IgnoreCase)) return ELogVerbosity::Log;
	if (VerbosityName.Equals(TEXT("Verbose"), ESearchCase::IgnoreCase)) return ELogVerbosity::Verbose;
	if (VerbosityName.Equals(TEXT("VeryVerbose"), ESearchCase::IgnoreCase)) return ELogVerbosity::VeryVerbose;
	return ELogVerbosity::Log;
}

const TCHAR* FAgentBridgeLogCapture::VerbosityToString(ELogVerbosity::Type Verbosity)
{
	switch (Verbosity)
	{
	case ELogVerbosity::Fatal: return TEXT("Fatal");
	case ELogVerbosity::Error: return TEXT("Error");
	case ELogVerbosity::Warning: return TEXT("Warning");
	case ELogVerbosity::Display: return TEXT("Display");
	case ELogVerbosity::Log: return TEXT("Log");
	case ELogVerbosity::Verbose: return TEXT("Verbose");
	case ELogVerbosity::VeryVerbose: return TEXT("VeryVerbose");
	default: return TEXT("Log");
	}
}

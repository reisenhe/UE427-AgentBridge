// Copyright UE427-AgentBridge Contributors. MIT License.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class UDataTable;
class UMaterialInstanceConstant;
class UPackage;

/**
 * UE 4.27 反射与 JSON 互转工具集，支持：
 * - UDataAsset / Blueprint CDO / Actor 的属性读取（支持字段投影与默认值过滤）
 * - FRuntimeFloatCurve 紧凑数组 [[t,v],...] 与完整切线格式双向读写
 * - UDataTable 行数据读写与 UMaterialInstanceConstant 参数读写
 * - 显式 UPackage::SavePackage 落盘
 */
namespace AgentBridgeJsonUtils
{
	/** 将 /Game/Path/Asset 或 /Game/Path/Asset.Asset 规范化并加载 UObject。 */
	UObject* LoadAssetOrObject(const FString& AssetPath, FString& OutError);

	/** 根据类路径或短类名查找 UClass（支持 Blueprint 类路径）。 */
	UClass* ResolveClassByPathOrName(const FString& ClassPathOrName, FString& OutError);

	/** 将单个 FProperty 导出为 JSON 值。 */
	TSharedPtr<FJsonValue> PropertyToJsonValue(FProperty* Property, const void* ValuePtr, bool bIncludeTangents);

	/** 将 JSON 值写入单个 FProperty。 */
	bool JsonValueToProperty(FProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& JsonValue, FString& OutError);

	/** 导出任意 UObject 的反射属性（支持字段白名单、跳过默认值、紧凑曲线）。 */
	TSharedRef<FJsonObject> ExportObjectProperties(
		UObject* Object,
		const TSet<FString>& FieldWhitelist,
		bool bExcludeDefaults,
		bool bIncludeTangents);

	/** 导出 UDataTable 的所有行。 */
	TSharedRef<FJsonObject> ExportDataTableRows(UDataTable* DataTable, bool bIncludeTangents);

	/** 导出 UMaterialInstanceConstant 的覆盖参数。 */
	TSharedRef<FJsonObject> ExportMaterialInstanceParameters(UMaterialInstanceConstant* MIC);

	/** 列出 Actor、Blueprint（含 CDO 默认子组件与 SCS 节点）或 UClass 下的子组件精简列表。 */
	TArray<TSharedPtr<FJsonValue>> ListSubComponents(UObject* RootObject);

	/** 按名称查找 Actor / Blueprint / CDO 下的子组件（支持原生 Subobject 与 Blueprint SCS 模板）。 */
	UActorComponent* FindSubComponentByName(UObject* RootObject, const FString& ComponentName, FString& OutError);

	/**
	 * 对目标 UObject（或其 Blueprint CDO）应用 JSON 属性补丁。
	 * 自动调用 Modify / PreEditChange / PostEditChangeProperty；由调用方负责 FScopedTransaction。
	 */
	bool PatchObjectProperties(
		UObject* TargetObject,
		const TSharedRef<FJsonObject>& PatchObject,
		TArray<FString>& OutChangedFields,
		TArray<FString>& OutWarnings,
		FString& OutError);

	/** 安全保存指定 Package 到磁盘。 */
	bool SavePackageToDisk(UPackage* Package, FString& OutSavedFilename, FString& OutError);

	/** 便捷读取 JSON [x,y,z] 数组或 {x,y,z} 对象为 FVector / FRotator。 */
	bool TryReadVector(const TSharedPtr<FJsonValue>& Value, FVector& OutVector);
	bool TryReadRotator(const TSharedPtr<FJsonValue>& Value, FRotator& OutRotator);
	TArray<TSharedPtr<FJsonValue>> MakeVectorArray(const FVector& Vec);
	TArray<TSharedPtr<FJsonValue>> MakeRotatorArray(const FRotator& Rot);

	/** 紧凑 JSON 字符串化。 */
	FString ToCompactJsonString(const TSharedRef<FJsonObject>& Object);
	/** 易读（可 Git Diff）JSON 字符串化。 */
	FString ToPrettyJsonString(const TSharedRef<FJsonObject>& Object);
}

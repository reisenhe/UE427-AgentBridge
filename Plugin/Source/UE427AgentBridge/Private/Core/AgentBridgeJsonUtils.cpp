// Copyright UE427-AgentBridge Contributors. MIT License.

#include "Core/AgentBridgeJsonUtils.h"

#include "Components/ActorComponent.h"
#include "Components/SceneComponent.h"
#include "Curves/CurveFloat.h"
#include "Curves/RichCurve.h"
#include "Engine/Blueprint.h"
#include "Engine/DataTable.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/PackageName.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Policies/PrettyJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/TextProperty.h"
#include "UObject/UnrealType.h"

namespace AgentBridgeJsonUtils
{
	namespace Internal
	{
		/** 消除 float 提升为 double 时的二进制尾数噪点（如 0.3f -> 0.30000001192092896），节省 Token 且改善可读性。 */
		static double CleanFloatToDouble(float Value)
		{
			if (!FMath::IsFinite(Value))
			{
				return 0.0;
			}
			const FString Formatted = FString::Printf(TEXT("%.6g"), static_cast<double>(Value));
			return FCString::Atod(*Formatted);
		}

		static const TCHAR* InterpModeToString(ERichCurveInterpMode Mode)
		{
			switch (Mode)
			{
			case RCIM_Linear: return TEXT("Linear");
			case RCIM_Constant: return TEXT("Constant");
			case RCIM_Cubic: return TEXT("Cubic");
			default: return TEXT("Linear");
			}
		}

		static ERichCurveInterpMode StringToInterpMode(const FString& Str)
		{
			if (Str.Equals(TEXT("Constant"), ESearchCase::IgnoreCase)) return RCIM_Constant;
			if (Str.Equals(TEXT("Cubic"), ESearchCase::IgnoreCase)) return RCIM_Cubic;
			return RCIM_Linear;
		}

		static const TCHAR* TangentModeToString(ERichCurveTangentMode Mode)
		{
			switch (Mode)
			{
			case RCTM_Auto: return TEXT("Auto");
			case RCTM_User: return TEXT("User");
			case RCTM_Break: return TEXT("Break");
			default: return TEXT("Auto");
			}
		}

		static ERichCurveTangentMode StringToTangentMode(const FString& Str)
		{
			if (Str.Equals(TEXT("User"), ESearchCase::IgnoreCase)) return RCTM_User;
			if (Str.Equals(TEXT("Break"), ESearchCase::IgnoreCase)) return RCTM_Break;
			return RCTM_Auto;
		}

		static TSharedPtr<FJsonValue> ExportRuntimeFloatCurve(const FRuntimeFloatCurve& Curve, bool bIncludeTangents)
		{
			const FRichCurve* RichCurve = Curve.GetRichCurveConst();
			TArray<TSharedPtr<FJsonValue>> KeyValues;
			if (RichCurve != nullptr)
			{
				for (const FRichCurveKey& Key : RichCurve->GetConstRefOfKeys())
				{
					if (!bIncludeTangents)
					{
						TArray<TSharedPtr<FJsonValue>> Pair;
						Pair.Add(MakeShared<FJsonValueNumber>(CleanFloatToDouble(Key.Time)));
						Pair.Add(MakeShared<FJsonValueNumber>(CleanFloatToDouble(Key.Value)));
						KeyValues.Add(MakeShared<FJsonValueArray>(Pair));
					}
					else
					{
						TSharedRef<FJsonObject> KeyObj = MakeShared<FJsonObject>();
						KeyObj->SetNumberField(TEXT("t"), CleanFloatToDouble(Key.Time));
						KeyObj->SetNumberField(TEXT("v"), CleanFloatToDouble(Key.Value));
						KeyObj->SetStringField(TEXT("interp"), InterpModeToString(Key.InterpMode));
						KeyObj->SetStringField(TEXT("tangent_mode"), TangentModeToString(Key.TangentMode));
						KeyObj->SetNumberField(TEXT("arrive"), CleanFloatToDouble(Key.ArriveTangent));
						KeyObj->SetNumberField(TEXT("leave"), CleanFloatToDouble(Key.LeaveTangent));
						KeyValues.Add(MakeShared<FJsonValueObject>(KeyObj));
					}
				}
			}

			if (Curve.ExternalCurve != nullptr)
			{
				TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
				Obj->SetStringField(TEXT("external_curve"), Curve.ExternalCurve->GetPathName());
				Obj->SetArrayField(TEXT("keys"), KeyValues);
				return MakeShared<FJsonValueObject>(Obj);
			}

			return MakeShared<FJsonValueArray>(KeyValues);
		}

		static bool ImportRuntimeFloatCurve(FRuntimeFloatCurve& Curve, const TSharedPtr<FJsonValue>& JsonValue, FString& OutError)
		{
			if (!JsonValue.IsValid())
			{
				OutError = TEXT("Null JSON value for FRuntimeFloatCurve.");
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>* KeysArray = nullptr;
			if (JsonValue->Type == EJson::Array)
			{
				KeysArray = &JsonValue->AsArray();
			}
			else if (JsonValue->Type == EJson::Object)
			{
				const TSharedPtr<FJsonObject>& Obj = JsonValue->AsObject();
				FString ExternalPath;
				if (Obj->TryGetStringField(TEXT("external_curve"), ExternalPath))
				{
					if (ExternalPath.IsEmpty())
					{
						Curve.ExternalCurve = nullptr;
					}
					else
					{
						UCurveFloat* Loaded = LoadObject<UCurveFloat>(nullptr, *ExternalPath);
						if (Loaded == nullptr)
						{
							OutError = FString::Printf(TEXT("External UCurveFloat not found: %s"), *ExternalPath);
							return false;
						}
						Curve.ExternalCurve = Loaded;
					}
				}
				Obj->TryGetArrayField(TEXT("keys"), KeysArray);
			}
			else
			{
				OutError = TEXT("FRuntimeFloatCurve expects [[t,v], ...] or {keys:[...], external_curve:...}.");
				return false;
			}

			if (KeysArray != nullptr)
			{
				FRichCurve* TargetRichCurve = Curve.GetRichCurve();
				if (TargetRichCurve == nullptr)
				{
					OutError = TEXT("Unable to obtain editable FRichCurve.");
					return false;
				}

				TargetRichCurve->Reset();
				for (const TSharedPtr<FJsonValue>& Item : *KeysArray)
				{
					if (!Item.IsValid())
					{
						continue;
					}

					if (Item->Type == EJson::Array)
					{
						const TArray<TSharedPtr<FJsonValue>>& Pair = Item->AsArray();
						if (Pair.Num() < 2)
						{
							OutError = TEXT("Compact curve key must have at least [time, value].");
							return false;
						}
						const float Time = static_cast<float>(Pair[0]->AsNumber());
						const float Value = static_cast<float>(Pair[1]->AsNumber());
						const FKeyHandle Handle = TargetRichCurve->AddKey(Time, Value);
						TargetRichCurve->SetKeyInterpMode(Handle, RCIM_Cubic, false);
						TargetRichCurve->SetKeyTangentMode(Handle, RCTM_Auto, false);
					}
					else if (Item->Type == EJson::Object)
					{
						const TSharedPtr<FJsonObject>& KeyObj = Item->AsObject();
						double Time = 0.0;
						double Value = 0.0;
						const bool bHasT = KeyObj->TryGetNumberField(TEXT("t"), Time) || KeyObj->TryGetNumberField(TEXT("time"), Time);
						const bool bHasV = KeyObj->TryGetNumberField(TEXT("v"), Value) || KeyObj->TryGetNumberField(TEXT("value"), Value);
						if (!bHasT || !bHasV)
						{
							OutError = TEXT("Curve key object requires 't'/'time' and 'v'/'value'.");
							return false;
						}

						const FKeyHandle Handle = TargetRichCurve->AddKey(static_cast<float>(Time), static_cast<float>(Value));
						FString InterpStr;
						if (KeyObj->TryGetStringField(TEXT("interp"), InterpStr))
						{
							TargetRichCurve->SetKeyInterpMode(Handle, StringToInterpMode(InterpStr), false);
						}
						FString TangentModeStr;
						if (KeyObj->TryGetStringField(TEXT("tangent_mode"), TangentModeStr))
						{
							TargetRichCurve->SetKeyTangentMode(Handle, StringToTangentMode(TangentModeStr), false);
						}
						double Arrive = 0.0;
						double Leave = 0.0;
						if (KeyObj->TryGetNumberField(TEXT("arrive"), Arrive))
						{
							TargetRichCurve->GetKey(Handle).ArriveTangent = static_cast<float>(Arrive);
						}
						if (KeyObj->TryGetNumberField(TEXT("leave"), Leave))
						{
							TargetRichCurve->GetKey(Handle).LeaveTangent = static_cast<float>(Leave);
						}
					}
				}
				TargetRichCurve->AutoSetTangents();
			}

			return true;
		}

		static bool ShouldExportProperty(const FProperty* Property)
		{
			if (Property == nullptr)
			{
				return false;
			}
			if (Property->HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient))
			{
				return false;
			}
			return Property->HasAnyPropertyFlags(CPF_Edit | CPF_BlueprintVisible | CPF_Config);
		}
	} // namespace Internal

	TArray<TSharedPtr<FJsonValue>> MakeVectorArray(const FVector& Vec)
	{
		return {
			MakeShared<FJsonValueNumber>(Internal::CleanFloatToDouble(Vec.X)),
			MakeShared<FJsonValueNumber>(Internal::CleanFloatToDouble(Vec.Y)),
			MakeShared<FJsonValueNumber>(Internal::CleanFloatToDouble(Vec.Z))
		};
	}

	TArray<TSharedPtr<FJsonValue>> MakeRotatorArray(const FRotator& Rot)
	{
		return {
			MakeShared<FJsonValueNumber>(Internal::CleanFloatToDouble(Rot.Pitch)),
			MakeShared<FJsonValueNumber>(Internal::CleanFloatToDouble(Rot.Yaw)),
			MakeShared<FJsonValueNumber>(Internal::CleanFloatToDouble(Rot.Roll))
		};
	}

	bool TryReadVector(const TSharedPtr<FJsonValue>& Value, FVector& OutVector)
	{
		if (!Value.IsValid())
		{
			return false;
		}
		if (Value->Type == EJson::Array)
		{
			const TArray<TSharedPtr<FJsonValue>>& Arr = Value->AsArray();
			if (Arr.Num() != 3)
			{
				return false;
			}
			OutVector = FVector(static_cast<float>(Arr[0]->AsNumber()), static_cast<float>(Arr[1]->AsNumber()), static_cast<float>(Arr[2]->AsNumber()));
			return true;
		}
		if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject>& Obj = Value->AsObject();
			double X = 0.0, Y = 0.0, Z = 0.0;
			if ((Obj->TryGetNumberField(TEXT("x"), X) || Obj->TryGetNumberField(TEXT("X"), X)) &&
				(Obj->TryGetNumberField(TEXT("y"), Y) || Obj->TryGetNumberField(TEXT("Y"), Y)) &&
				(Obj->TryGetNumberField(TEXT("z"), Z) || Obj->TryGetNumberField(TEXT("Z"), Z)))
			{
				OutVector = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
				return true;
			}
		}
		return false;
	}

	bool TryReadRotator(const TSharedPtr<FJsonValue>& Value, FRotator& OutRotator)
	{
		if (!Value.IsValid())
		{
			return false;
		}
		if (Value->Type == EJson::Array)
		{
			const TArray<TSharedPtr<FJsonValue>>& Arr = Value->AsArray();
			if (Arr.Num() != 3)
			{
				return false;
			}
			OutRotator = FRotator(static_cast<float>(Arr[0]->AsNumber()), static_cast<float>(Arr[1]->AsNumber()), static_cast<float>(Arr[2]->AsNumber()));
			return true;
		}
		if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject>& Obj = Value->AsObject();
			double P = 0.0, Y = 0.0, R = 0.0;
			if ((Obj->TryGetNumberField(TEXT("pitch"), P) || Obj->TryGetNumberField(TEXT("Pitch"), P)) &&
				(Obj->TryGetNumberField(TEXT("yaw"), Y) || Obj->TryGetNumberField(TEXT("Yaw"), Y)) &&
				(Obj->TryGetNumberField(TEXT("roll"), R) || Obj->TryGetNumberField(TEXT("Roll"), R)))
			{
				OutRotator = FRotator(static_cast<float>(P), static_cast<float>(Y), static_cast<float>(R));
				return true;
			}
		}
		return false;
	}

	UObject* LoadAssetOrObject(const FString& AssetPath, FString& OutError)
	{
		if (AssetPath.IsEmpty())
		{
			OutError = TEXT("asset_path is empty.");
			return nullptr;
		}

		FString NormalizedPath = AssetPath;
		if (!NormalizedPath.Contains(TEXT(".")))
		{
			const FString AssetName = FPackageName::GetLongPackageAssetName(NormalizedPath);
			if (!AssetName.IsEmpty())
			{
				NormalizedPath = FString::Printf(TEXT("%s.%s"), *NormalizedPath, *AssetName);
			}
		}

		UObject* Loaded = StaticLoadObject(UObject::StaticClass(), nullptr, *NormalizedPath);
		if (Loaded == nullptr)
		{
			OutError = FString::Printf(TEXT("Failed to load asset: %s"), *NormalizedPath);
		}
		return Loaded;
	}

	UClass* ResolveClassByPathOrName(const FString& ClassPathOrName, FString& OutError)
	{
		if (ClassPathOrName.IsEmpty())
		{
			OutError = TEXT("class_path is empty.");
			return nullptr;
		}

		if (UClass* Direct = FindObject<UClass>(ANY_PACKAGE, *ClassPathOrName))
		{
			return Direct;
		}

		if (UClass* LoadedClass = LoadObject<UClass>(nullptr, *ClassPathOrName))
		{
			return LoadedClass;
		}

		// 支持传入 Blueprint 路径（自动取 GeneratedClass）
		FString LoadErr;
		if (UObject* MaybeBp = LoadAssetOrObject(ClassPathOrName, LoadErr))
		{
			if (UBlueprint* Blueprint = Cast<UBlueprint>(MaybeBp))
			{
				if (Blueprint->GeneratedClass != nullptr)
				{
					return Blueprint->GeneratedClass;
				}
			}
			if (UClass* AsClass = Cast<UClass>(MaybeBp))
			{
				return AsClass;
			}
		}

		OutError = FString::Printf(TEXT("Could not resolve UClass: %s"), *ClassPathOrName);
		return nullptr;
	}

	TSharedPtr<FJsonValue> PropertyToJsonValue(FProperty* Property, const void* ValuePtr, bool bIncludeTangents)
	{
		if (Property == nullptr || ValuePtr == nullptr)
		{
			return MakeShared<FJsonValueNull>();
		}

		if (const FBoolProperty* BoolProp = CastField<FBoolProperty>(Property))
		{
			return MakeShared<FJsonValueBoolean>(BoolProp->GetPropertyValue(ValuePtr));
		}
		if (const FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			const int64 Val = EnumProp->GetUnderlyingProperty()->GetSignedIntPropertyValue(ValuePtr);
			const UEnum* Enum = EnumProp->GetEnum();
			return MakeShared<FJsonValueString>(Enum ? Enum->GetNameStringByValue(Val) : FString::Printf(TEXT("%lld"), Val));
		}
		if (const FNumericProperty* NumProp = CastField<FNumericProperty>(Property))
		{
			if (const UEnum* Enum = NumProp->GetIntPropertyEnum())
			{
				const int64 Val = NumProp->GetSignedIntPropertyValue(ValuePtr);
				return MakeShared<FJsonValueString>(Enum->GetNameStringByValue(Val));
			}
			if (NumProp->IsFloatingPoint())
			{
				if (const FFloatProperty* FloatProp = CastField<FFloatProperty>(NumProp))
				{
					return MakeShared<FJsonValueNumber>(Internal::CleanFloatToDouble(FloatProp->GetPropertyValue(ValuePtr)));
				}
				return MakeShared<FJsonValueNumber>(NumProp->GetFloatingPointPropertyValue(ValuePtr));
			}
			return MakeShared<FJsonValueNumber>(static_cast<double>(NumProp->GetSignedIntPropertyValue(ValuePtr)));
		}
		if (const FStrProperty* StrProp = CastField<FStrProperty>(Property))
		{
			return MakeShared<FJsonValueString>(StrProp->GetPropertyValue(ValuePtr));
		}
		if (const FNameProperty* NameProp = CastField<FNameProperty>(Property))
		{
			return MakeShared<FJsonValueString>(NameProp->GetPropertyValue(ValuePtr).ToString());
		}
		if (const FTextProperty* TextProp = CastField<FTextProperty>(Property))
		{
			return MakeShared<FJsonValueString>(TextProp->GetPropertyValue(ValuePtr).ToString());
		}
		if (const FSoftObjectProperty* SoftObjProp = CastField<FSoftObjectProperty>(Property))
		{
			const FSoftObjectPtr& SoftPtr = SoftObjProp->GetPropertyValue(ValuePtr);
			return MakeShared<FJsonValueString>(SoftPtr.ToSoftObjectPath().ToString());
		}
		if (const FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Property))
		{
			const UObject* Obj = ObjProp->GetObjectPropertyValue(ValuePtr);
			return Obj ? TSharedPtr<FJsonValue>(MakeShared<FJsonValueString>(Obj->GetPathName())) : MakeShared<FJsonValueNull>();
		}
		if (const FArrayProperty* ArrayProp = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper Helper(ArrayProp, ValuePtr);
			TArray<TSharedPtr<FJsonValue>> Arr;
			Arr.Reserve(Helper.Num());
			for (int32 i = 0; i < Helper.Num(); ++i)
			{
				Arr.Add(PropertyToJsonValue(ArrayProp->Inner, Helper.GetRawPtr(i), bIncludeTangents));
			}
			return MakeShared<FJsonValueArray>(Arr);
		}
		if (const FSetProperty* SetProp = CastField<FSetProperty>(Property))
		{
			FScriptSetHelper Helper(SetProp, ValuePtr);
			TArray<TSharedPtr<FJsonValue>> Arr;
			for (int32 i = 0; i < Helper.GetMaxIndex(); ++i)
			{
				if (Helper.IsValidIndex(i))
				{
					Arr.Add(PropertyToJsonValue(SetProp->ElementProp, Helper.GetElementPtr(i), bIncludeTangents));
				}
			}
			return MakeShared<FJsonValueArray>(Arr);
		}
		if (const FMapProperty* MapProp = CastField<FMapProperty>(Property))
		{
			FScriptMapHelper Helper(MapProp, ValuePtr);
			TSharedRef<FJsonObject> MapObj = MakeShared<FJsonObject>();
			for (int32 i = 0; i < Helper.GetMaxIndex(); ++i)
			{
				if (Helper.IsValidIndex(i))
				{
					FString KeyStr;
					MapProp->KeyProp->ExportTextItem(KeyStr, Helper.GetKeyPtr(i), nullptr, nullptr, PPF_None);
					MapObj->SetField(KeyStr, PropertyToJsonValue(MapProp->ValueProp, Helper.GetValuePtr(i), bIncludeTangents));
				}
			}
			return MakeShared<FJsonValueObject>(MapObj);
		}
		if (const FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			if (StructProp->Struct == FRuntimeFloatCurve::StaticStruct())
			{
				return Internal::ExportRuntimeFloatCurve(*static_cast<const FRuntimeFloatCurve*>(ValuePtr), bIncludeTangents);
			}
			if (StructProp->Struct == TBaseStructure<FVector>::Get())
			{
				return MakeShared<FJsonValueArray>(MakeVectorArray(*static_cast<const FVector*>(ValuePtr)));
			}
			if (StructProp->Struct == TBaseStructure<FRotator>::Get())
			{
				return MakeShared<FJsonValueArray>(MakeRotatorArray(*static_cast<const FRotator*>(ValuePtr)));
			}
			if (StructProp->Struct == TBaseStructure<FLinearColor>::Get())
			{
				const FLinearColor& C = *static_cast<const FLinearColor*>(ValuePtr);
				TArray<TSharedPtr<FJsonValue>> Arr = {
					MakeShared<FJsonValueNumber>(C.R), MakeShared<FJsonValueNumber>(C.G),
					MakeShared<FJsonValueNumber>(C.B), MakeShared<FJsonValueNumber>(C.A)
				};
				return MakeShared<FJsonValueArray>(Arr);
			}

			TSharedRef<FJsonObject> StructObj = MakeShared<FJsonObject>();
			for (TFieldIterator<FProperty> It(StructProp->Struct); It; ++It)
			{
				FProperty* SubProp = *It;
				const void* SubVal = SubProp->ContainerPtrToValuePtr<void>(ValuePtr);
				StructObj->SetField(SubProp->GetName(), PropertyToJsonValue(SubProp, SubVal, bIncludeTangents));
			}
			return MakeShared<FJsonValueObject>(StructObj);
		}

		FString Exported;
		Property->ExportTextItem(Exported, ValuePtr, nullptr, nullptr, PPF_None);
		return MakeShared<FJsonValueString>(Exported);
	}

	bool JsonValueToProperty(FProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& JsonValue, FString& OutError)
	{
		if (Property == nullptr || ValuePtr == nullptr || !JsonValue.IsValid())
		{
			OutError = TEXT("Invalid property or null JSON value.");
			return false;
		}

		if (FBoolProperty* BoolProp = CastField<FBoolProperty>(Property))
		{
			bool bVal = false;
			if (!JsonValue->TryGetBool(bVal))
			{
				OutError = FString::Printf(TEXT("Expected boolean for %s."), *Property->GetName());
				return false;
			}
			BoolProp->SetPropertyValue(ValuePtr, bVal);
			return true;
		}
		if (FEnumProperty* EnumProp = CastField<FEnumProperty>(Property))
		{
			const UEnum* Enum = EnumProp->GetEnum();
			int64 EnumVal = INDEX_NONE;
			if (JsonValue->Type == EJson::String && Enum != nullptr)
			{
				EnumVal = Enum->GetValueByNameString(JsonValue->AsString());
			}
			else if (JsonValue->Type == EJson::Number)
			{
				EnumVal = static_cast<int64>(JsonValue->AsNumber());
			}
			if (EnumVal == INDEX_NONE)
			{
				OutError = FString::Printf(TEXT("Invalid enum value for %s."), *Property->GetName());
				return false;
			}
			EnumProp->GetUnderlyingProperty()->SetIntPropertyValue(ValuePtr, EnumVal);
			return true;
		}
		if (FNumericProperty* NumProp = CastField<FNumericProperty>(Property))
		{
			if (const UEnum* Enum = NumProp->GetIntPropertyEnum())
			{
				int64 EnumVal = INDEX_NONE;
				if (JsonValue->Type == EJson::String)
				{
					EnumVal = Enum->GetValueByNameString(JsonValue->AsString());
				}
				else if (JsonValue->Type == EJson::Number)
				{
					EnumVal = static_cast<int64>(JsonValue->AsNumber());
				}
				if (EnumVal == INDEX_NONE)
				{
					OutError = FString::Printf(TEXT("Invalid byte enum value for %s."), *Property->GetName());
					return false;
				}
				NumProp->SetIntPropertyValue(ValuePtr, EnumVal);
				return true;
			}
			double Num = 0.0;
			if (!JsonValue->TryGetNumber(Num))
			{
				OutError = FString::Printf(TEXT("Expected number for %s."), *Property->GetName());
				return false;
			}
			if (NumProp->IsFloatingPoint())
			{
				NumProp->SetFloatingPointPropertyValue(ValuePtr, Num);
			}
			else
			{
				NumProp->SetIntPropertyValue(ValuePtr, static_cast<int64>(Num));
			}
			return true;
		}
		if (FStrProperty* StrProp = CastField<FStrProperty>(Property))
		{
			StrProp->SetPropertyValue(ValuePtr, JsonValue->AsString());
			return true;
		}
		if (FNameProperty* NameProp = CastField<FNameProperty>(Property))
		{
			NameProp->SetPropertyValue(ValuePtr, FName(*JsonValue->AsString()));
			return true;
		}
		if (FTextProperty* TextProp = CastField<FTextProperty>(Property))
		{
			TextProp->SetPropertyValue(ValuePtr, FText::FromString(JsonValue->AsString()));
			return true;
		}
		if (FSoftObjectProperty* SoftObjProp = CastField<FSoftObjectProperty>(Property))
		{
			const FString PathStr = JsonValue->Type == EJson::Null ? FString() : JsonValue->AsString();
			const FSoftObjectPath SoftPath(PathStr);
			const FSoftObjectPtr SoftPtr(SoftPath);
			SoftObjProp->SetPropertyValue(ValuePtr, SoftPtr);
			return true;
		}
		if (FClassProperty* ClassProp = CastField<FClassProperty>(Property))
		{
			if (JsonValue->Type == EJson::Null || JsonValue->AsString().IsEmpty())
			{
				ClassProp->SetObjectPropertyValue(ValuePtr, nullptr);
				return true;
			}
			UClass* Resolved = ResolveClassByPathOrName(JsonValue->AsString(), OutError);
			if (Resolved == nullptr)
			{
				return false;
			}
			if (ClassProp->MetaClass != nullptr && !Resolved->IsChildOf(ClassProp->MetaClass))
			{
				OutError = FString::Printf(TEXT("Class %s is not a child of %s."), *Resolved->GetName(), *ClassProp->MetaClass->GetName());
				return false;
			}
			ClassProp->SetObjectPropertyValue(ValuePtr, Resolved);
			return true;
		}
		if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Property))
		{
			if (JsonValue->Type == EJson::Null || JsonValue->AsString().IsEmpty())
			{
				ObjProp->SetObjectPropertyValue(ValuePtr, nullptr);
				return true;
			}
			UObject* Loaded = LoadAssetOrObject(JsonValue->AsString(), OutError);
			if (Loaded == nullptr)
			{
				return false;
			}
			if (ObjProp->PropertyClass != nullptr && !Loaded->IsA(ObjProp->PropertyClass))
			{
				OutError = FString::Printf(TEXT("Asset %s is not compatible with %s."), *Loaded->GetPathName(), *ObjProp->PropertyClass->GetName());
				return false;
			}
			ObjProp->SetObjectPropertyValue(ValuePtr, Loaded);
			return true;
		}
		if (FArrayProperty* ArrayProp = CastField<FArrayProperty>(Property))
		{
			if (JsonValue->Type != EJson::Array)
			{
				OutError = FString::Printf(TEXT("Expected array for %s."), *Property->GetName());
				return false;
			}
			const TArray<TSharedPtr<FJsonValue>>& SrcArr = JsonValue->AsArray();
			FScriptArrayHelper Helper(ArrayProp, ValuePtr);
			Helper.Resize(SrcArr.Num());
			for (int32 i = 0; i < SrcArr.Num(); ++i)
			{
				if (!JsonValueToProperty(ArrayProp->Inner, Helper.GetRawPtr(i), SrcArr[i], OutError))
				{
					return false;
				}
			}
			return true;
		}
		if (FStructProperty* StructProp = CastField<FStructProperty>(Property))
		{
			if (StructProp->Struct == FRuntimeFloatCurve::StaticStruct())
			{
				return Internal::ImportRuntimeFloatCurve(*static_cast<FRuntimeFloatCurve*>(ValuePtr), JsonValue, OutError);
			}
			if (StructProp->Struct == TBaseStructure<FVector>::Get())
			{
				FVector Vec;
				if (!TryReadVector(JsonValue, Vec))
				{
					OutError = FString::Printf(TEXT("Expected [x,y,z] or {x,y,z} for %s."), *Property->GetName());
					return false;
				}
				*static_cast<FVector*>(ValuePtr) = Vec;
				return true;
			}
			if (StructProp->Struct == TBaseStructure<FRotator>::Get())
			{
				FRotator Rot;
				if (!TryReadRotator(JsonValue, Rot))
				{
					OutError = FString::Printf(TEXT("Expected [pitch,yaw,roll] or {pitch,yaw,roll} for %s."), *Property->GetName());
					return false;
				}
				*static_cast<FRotator*>(ValuePtr) = Rot;
				return true;
			}
			if (StructProp->Struct == TBaseStructure<FLinearColor>::Get() && JsonValue->Type == EJson::Array)
			{
				const TArray<TSharedPtr<FJsonValue>>& Arr = JsonValue->AsArray();
				if (Arr.Num() >= 3)
				{
					const float A = Arr.Num() >= 4 ? static_cast<float>(Arr[3]->AsNumber()) : 1.0f;
					*static_cast<FLinearColor*>(ValuePtr) = FLinearColor(
						static_cast<float>(Arr[0]->AsNumber()),
						static_cast<float>(Arr[1]->AsNumber()),
						static_cast<float>(Arr[2]->AsNumber()),
						A);
					return true;
				}
			}
			if (JsonValue->Type != EJson::Object)
			{
				OutError = FString::Printf(TEXT("Expected object for struct %s."), *Property->GetName());
				return false;
			}
			const TSharedPtr<FJsonObject>& Obj = JsonValue->AsObject();
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Obj->Values)
			{
				FProperty* SubProp = StructProp->Struct->FindPropertyByName(FName(*Pair.Key));
				if (SubProp == nullptr)
				{
					OutError = FString::Printf(TEXT("Unknown field '%s' in struct %s."), *Pair.Key, *StructProp->Struct->GetName());
					return false;
				}
				void* SubPtr = SubProp->ContainerPtrToValuePtr<void>(ValuePtr);
				if (!JsonValueToProperty(SubProp, SubPtr, Pair.Value, OutError))
				{
					return false;
				}
			}
			return true;
		}

		// 兜底使用 UE ImportText
		const FString TextVal = JsonValue->AsString();
		if (Property->ImportText(*TextVal, ValuePtr, PPF_None, nullptr) == nullptr)
		{
			OutError = FString::Printf(TEXT("Failed to import text '%s' into property %s."), *TextVal, *Property->GetName());
			return false;
		}
		return true;
	}

	TSharedRef<FJsonObject> ExportObjectProperties(
		UObject* Object,
		const TSet<FString>& FieldWhitelist,
		bool bExcludeDefaults,
		bool bIncludeTangents)
	{
		TSharedRef<FJsonObject> OutObj = MakeShared<FJsonObject>();
		if (Object == nullptr)
		{
			return OutObj;
		}

		UObject* Target = Object;
		if (UBlueprint* Blueprint = Cast<UBlueprint>(Object))
		{
			if (Blueprint->GeneratedClass != nullptr)
			{
				Target = Blueprint->GeneratedClass->GetDefaultObject();
			}
		}

		const UClass* TargetClass = Target->GetClass();
		const UObject* CDO = TargetClass ? TargetClass->GetDefaultObject() : nullptr;

		TArray<FProperty*> Props;
		for (TFieldIterator<FProperty> It(TargetClass); It; ++It)
		{
			FProperty* Prop = *It;
			if (!Internal::ShouldExportProperty(Prop))
			{
				continue;
			}
			if (FieldWhitelist.Num() > 0 && !FieldWhitelist.Contains(Prop->GetName()))
			{
				continue;
			}
			Props.Add(Prop);
		}

		Props.Sort([](const FProperty& A, const FProperty& B) { return A.GetName() < B.GetName(); });

		for (FProperty* Prop : Props)
		{
			const void* ValPtr = Prop->ContainerPtrToValuePtr<void>(Target);
			if (bExcludeDefaults && CDO != nullptr && CDO != Target)
			{
				const void* DefaultPtr = Prop->ContainerPtrToValuePtr<void>(CDO);
				if (Prop->Identical(ValPtr, DefaultPtr))
				{
					continue;
				}
			}
			OutObj->SetField(Prop->GetName(), PropertyToJsonValue(Prop, ValPtr, bIncludeTangents));
		}

		return OutObj;
	}

	TSharedRef<FJsonObject> ExportDataTableRows(UDataTable* DataTable, bool bIncludeTangents)
	{
		TSharedRef<FJsonObject> RowsObj = MakeShared<FJsonObject>();
		if (DataTable == nullptr || DataTable->GetRowStruct() == nullptr)
		{
			return RowsObj;
		}

		const UScriptStruct* RowStruct = DataTable->GetRowStruct();
		TArray<FName> RowNames = DataTable->GetRowNames();
		RowNames.Sort([](const FName& A, const FName& B) { return A.ToString() < B.ToString(); });

		for (const FName& RowName : RowNames)
		{
			const uint8* RowData = DataTable->FindRowUnchecked(RowName);
			if (RowData == nullptr)
			{
				continue;
			}
			TSharedRef<FJsonObject> RowJson = MakeShared<FJsonObject>();
			for (TFieldIterator<FProperty> It(RowStruct); It; ++It)
			{
				FProperty* Prop = *It;
				RowJson->SetField(Prop->GetName(), PropertyToJsonValue(Prop, Prop->ContainerPtrToValuePtr<void>(RowData), bIncludeTangents));
			}
			RowsObj->SetObjectField(RowName.ToString(), RowJson);
		}
		return RowsObj;
	}

	TSharedRef<FJsonObject> ExportMaterialInstanceParameters(UMaterialInstanceConstant* MIC)
	{
		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		if (MIC == nullptr)
		{
			return Out;
		}

		TSharedRef<FJsonObject> Scalars = MakeShared<FJsonObject>();
		for (const FScalarParameterValue& Param : MIC->ScalarParameterValues)
		{
			Scalars->SetNumberField(Param.ParameterInfo.Name.ToString(), Param.ParameterValue);
		}
		Out->SetObjectField(TEXT("scalar_parameters"), Scalars);

		TSharedRef<FJsonObject> Vectors = MakeShared<FJsonObject>();
		for (const FVectorParameterValue& Param : MIC->VectorParameterValues)
		{
			TArray<TSharedPtr<FJsonValue>> Arr = {
				MakeShared<FJsonValueNumber>(Param.ParameterValue.R),
				MakeShared<FJsonValueNumber>(Param.ParameterValue.G),
				MakeShared<FJsonValueNumber>(Param.ParameterValue.B),
				MakeShared<FJsonValueNumber>(Param.ParameterValue.A)
			};
			Vectors->SetArrayField(Param.ParameterInfo.Name.ToString(), Arr);
		}
		Out->SetObjectField(TEXT("vector_parameters"), Vectors);

		TSharedRef<FJsonObject> Textures = MakeShared<FJsonObject>();
		for (const FTextureParameterValue& Param : MIC->TextureParameterValues)
		{
			Textures->SetStringField(Param.ParameterInfo.Name.ToString(), Param.ParameterValue ? Param.ParameterValue->GetPathName() : FString());
		}
		Out->SetObjectField(TEXT("texture_parameters"), Textures);
		return Out;
	}

	TArray<TSharedPtr<FJsonValue>> ListSubComponents(UObject* RootObject)
	{
		TArray<TSharedPtr<FJsonValue>> Result;
		if (RootObject == nullptr)
		{
			return Result;
		}

		TSet<FString> SeenNames;
		auto AddEntry = [&Result, &SeenNames](const FString& Name, const UActorComponent* Comp, const TCHAR* Source, const FString& AttachParent)
		{
			if (Comp == nullptr || Name.IsEmpty() || SeenNames.Contains(Name))
			{
				return;
			}
			SeenNames.Add(Name);
			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("name"), Name);
			Item->SetStringField(TEXT("class"), Comp->GetClass()->GetName());
			Item->SetStringField(TEXT("source"), Source);
			if (!AttachParent.IsEmpty())
			{
				Item->SetStringField(TEXT("parent"), AttachParent);
			}
			Result.Add(MakeShared<FJsonValueObject>(Item));
		};

		if (AActor* Actor = Cast<AActor>(RootObject))
		{
			TInlineComponentArray<UActorComponent*> Components;
			Actor->GetComponents(Components);
			for (UActorComponent* Comp : Components)
			{
				if (Comp == nullptr)
				{
					continue;
				}
				FString ParentName;
				if (const USceneComponent* SceneComp = Cast<USceneComponent>(Comp))
				{
					if (const USceneComponent* Parent = SceneComp->GetAttachParent())
					{
						ParentName = Parent->GetName();
					}
				}
				AddEntry(Comp->GetName(), Comp, TEXT("instance"), ParentName);
			}
			return Result;
		}

		UObject* CdoObj = nullptr;
		if (UBlueprint* Blueprint = Cast<UBlueprint>(RootObject))
		{
			if (Blueprint->GeneratedClass != nullptr)
			{
				CdoObj = Blueprint->GeneratedClass->GetDefaultObject();
			}
			if (Blueprint->SimpleConstructionScript != nullptr)
			{
				for (USCS_Node* Node : Blueprint->SimpleConstructionScript->GetAllNodes())
				{
					if (Node != nullptr && Node->ComponentTemplate != nullptr)
					{
						const FString VarName = Node->GetVariableName().ToString();
						const FString ParentName = Node->ParentComponentOrVariableName.IsNone() ? FString() : Node->ParentComponentOrVariableName.ToString();
						AddEntry(VarName, Node->ComponentTemplate, TEXT("scs"), ParentName);
					}
				}
			}
		}
		else if (UClass* ClassObj = Cast<UClass>(RootObject))
		{
			CdoObj = ClassObj->GetDefaultObject();
		}

		if (AActor* CdoActor = Cast<AActor>(CdoObj))
		{
			TArray<UObject*> Subobjects;
			CdoActor->GetDefaultSubobjects(Subobjects);
			for (UObject* Sub : Subobjects)
			{
				if (UActorComponent* Comp = Cast<UActorComponent>(Sub))
				{
					FString ParentName;
					if (const USceneComponent* SceneComp = Cast<USceneComponent>(Comp))
					{
						if (const USceneComponent* Parent = SceneComp->GetAttachParent())
						{
							ParentName = Parent->GetName();
						}
					}
					AddEntry(Comp->GetName(), Comp, TEXT("native"), ParentName);
				}
			}
		}

		return Result;
	}

	UActorComponent* FindSubComponentByName(UObject* RootObject, const FString& ComponentName, FString& OutError)
	{
		if (RootObject == nullptr || ComponentName.IsEmpty())
		{
			OutError = TEXT("RootObject or component name is empty.");
			return nullptr;
		}

		auto NameMatches = [&ComponentName](const FString& Candidate) -> bool
		{
			if (Candidate.Equals(ComponentName, ESearchCase::IgnoreCase))
			{
				return true;
			}
			if (Candidate.EndsWith(TEXT("_GEN_VARIABLE"), ESearchCase::IgnoreCase))
			{
				const FString Stripped = Candidate.LeftChop(13);
				if (Stripped.Equals(ComponentName, ESearchCase::IgnoreCase))
				{
					return true;
				}
			}
			return false;
		};

		if (AActor* Actor = Cast<AActor>(RootObject))
		{
			TInlineComponentArray<UActorComponent*> Components;
			Actor->GetComponents(Components);
			for (UActorComponent* Comp : Components)
			{
				if (Comp != nullptr && NameMatches(Comp->GetName()))
				{
					return Comp;
				}
			}
			// 回退支持按 Actor 上指向组件的 UPROPERTY 名查找（如 FirstPersonCamera）
			if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(Actor->GetClass()->FindPropertyByName(FName(*ComponentName))))
			{
				if (UActorComponent* PropComp = Cast<UActorComponent>(ObjProp->GetObjectPropertyValue_InContainer(Actor)))
				{
					return PropComp;
				}
			}
			OutError = FString::Printf(TEXT("Component '%s' not found on actor '%s'."), *ComponentName, *Actor->GetActorLabel());
			return nullptr;
		}

		UObject* CdoObj = nullptr;
		if (UBlueprint* Blueprint = Cast<UBlueprint>(RootObject))
		{
			if (Blueprint->SimpleConstructionScript != nullptr)
			{
				for (USCS_Node* Node : Blueprint->SimpleConstructionScript->GetAllNodes())
				{
					if (Node == nullptr || Node->ComponentTemplate == nullptr)
					{
						continue;
					}
					if (NameMatches(Node->GetVariableName().ToString()) || NameMatches(Node->ComponentTemplate->GetName()))
					{
						return Node->ComponentTemplate;
					}
				}
			}
			if (Blueprint->GeneratedClass != nullptr)
			{
				CdoObj = Blueprint->GeneratedClass->GetDefaultObject();
			}
		}
		else if (UClass* ClassObj = Cast<UClass>(RootObject))
		{
			CdoObj = ClassObj->GetDefaultObject();
		}

		if (AActor* CdoActor = Cast<AActor>(CdoObj))
		{
			TArray<UObject*> Subobjects;
			CdoActor->GetDefaultSubobjects(Subobjects);
			for (UObject* Sub : Subobjects)
			{
				if (UActorComponent* Comp = Cast<UActorComponent>(Sub))
				{
					if (NameMatches(Comp->GetName()))
					{
						return Comp;
					}
				}
			}
			if (FObjectPropertyBase* ObjProp = CastField<FObjectPropertyBase>(CdoActor->GetClass()->FindPropertyByName(FName(*ComponentName))))
			{
				if (UActorComponent* PropComp = Cast<UActorComponent>(ObjProp->GetObjectPropertyValue_InContainer(CdoActor)))
				{
					return PropComp;
				}
			}
		}

		OutError = FString::Printf(TEXT("Component '%s' not found on '%s'."), *ComponentName, *RootObject->GetName());
		return nullptr;
	}

	bool PatchObjectProperties(
		UObject* TargetObject,
		const TSharedRef<FJsonObject>& PatchObject,
		TArray<FString>& OutChangedFields,
		TArray<FString>& OutWarnings,
		FString& OutError)
	{
		if (TargetObject == nullptr)
		{
			OutError = TEXT("TargetObject is null.");
			return false;
		}

		UObject* EditTarget = TargetObject;
		if (UBlueprint* Blueprint = Cast<UBlueprint>(TargetObject))
		{
			if (Blueprint->GeneratedClass == nullptr)
			{
				OutError = TEXT("Blueprint has no valid GeneratedClass.");
				return false;
			}
			EditTarget = Blueprint->GeneratedClass->GetDefaultObject();
		}

		EditTarget->Modify();

		// 特化 UMaterialInstanceConstant 参数热调
		if (UMaterialInstanceConstant* MIC = Cast<UMaterialInstanceConstant>(EditTarget))
		{
			const TSharedPtr<FJsonObject>* Scalars = nullptr;
			if (PatchObject->TryGetObjectField(TEXT("scalar_parameters"), Scalars) && Scalars != nullptr)
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Scalars)->Values)
				{
					MIC->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(FName(*Pair.Key)), static_cast<float>(Pair.Value->AsNumber()));
					OutChangedFields.Add(TEXT("scalar_parameters.") + Pair.Key);
				}
			}
			const TSharedPtr<FJsonObject>* Vectors = nullptr;
			if (PatchObject->TryGetObjectField(TEXT("vector_parameters"), Vectors) && Vectors != nullptr)
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Vectors)->Values)
				{
					if (Pair.Value.IsValid() && Pair.Value->Type == EJson::Array && Pair.Value->AsArray().Num() >= 3)
					{
						const auto& Arr = Pair.Value->AsArray();
						const float A = Arr.Num() >= 4 ? static_cast<float>(Arr[3]->AsNumber()) : 1.0f;
						MIC->SetVectorParameterValueEditorOnly(
							FMaterialParameterInfo(FName(*Pair.Key)),
							FLinearColor(static_cast<float>(Arr[0]->AsNumber()), static_cast<float>(Arr[1]->AsNumber()), static_cast<float>(Arr[2]->AsNumber()), A));
						OutChangedFields.Add(TEXT("vector_parameters.") + Pair.Key);
					}
				}
			}
			const TSharedPtr<FJsonObject>* Textures = nullptr;
			if (PatchObject->TryGetObjectField(TEXT("texture_parameters"), Textures) && Textures != nullptr)
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : (*Textures)->Values)
				{
					UTexture* Tex = nullptr;
					if (Pair.Value.IsValid() && Pair.Value->Type == EJson::String && !Pair.Value->AsString().IsEmpty())
					{
						Tex = Cast<UTexture>(LoadAssetOrObject(Pair.Value->AsString(), OutError));
						if (Tex == nullptr)
						{
							return false;
						}
					}
					MIC->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(FName(*Pair.Key)), Tex);
					OutChangedFields.Add(TEXT("texture_parameters.") + Pair.Key);
				}
			}
			MIC->PostEditChange();
			MIC->MarkPackageDirty();
			return true;
		}

		// 特化 UDataTable 行补丁（"rows": { "RowName": { ... } }）
		if (UDataTable* DataTable = Cast<UDataTable>(EditTarget))
		{
			const TSharedPtr<FJsonObject>* RowsObj = nullptr;
			if (PatchObject->TryGetObjectField(TEXT("rows"), RowsObj) && RowsObj != nullptr)
			{
				const UScriptStruct* RowStruct = DataTable->GetRowStruct();
				if (RowStruct == nullptr)
				{
					OutError = TEXT("DataTable has no RowStruct.");
					return false;
				}
				for (const TPair<FString, TSharedPtr<FJsonValue>>& RowPair : (*RowsObj)->Values)
				{
					if (!RowPair.Value.IsValid() || RowPair.Value->Type != EJson::Object)
					{
						OutError = FString::Printf(TEXT("DataTable row '%s' must be a JSON object."), *RowPair.Key);
						return false;
					}
					uint8* RowPtr = DataTable->FindRowUnchecked(FName(*RowPair.Key));
					if (RowPtr == nullptr)
					{
						TArray<uint8> TempRow;
						TempRow.SetNumZeroed(RowStruct->GetStructureSize());
						RowStruct->InitializeStruct(TempRow.GetData());
						DataTable->AddRow(FName(*RowPair.Key), *reinterpret_cast<const FTableRowBase*>(TempRow.GetData()));
						RowStruct->DestroyStruct(TempRow.GetData());
						RowPtr = DataTable->FindRowUnchecked(FName(*RowPair.Key));
					}
					for (const TPair<FString, TSharedPtr<FJsonValue>>& FieldPair : RowPair.Value->AsObject()->Values)
					{
						FProperty* FieldProp = RowStruct->FindPropertyByName(FName(*FieldPair.Key));
						if (FieldProp == nullptr)
						{
							OutError = FString::Printf(TEXT("Unknown column '%s' in DataTable RowStruct %s."), *FieldPair.Key, *RowStruct->GetName());
							return false;
						}
						if (!JsonValueToProperty(FieldProp, FieldProp->ContainerPtrToValuePtr<void>(RowPtr), FieldPair.Value, OutError))
						{
							return false;
						}
						OutChangedFields.Add(FString::Printf(TEXT("rows.%s.%s"), *RowPair.Key, *FieldPair.Key));
					}
				}
				DataTable->MarkPackageDirty();
				return true;
			}
		}

		// 通用 UObject 属性补丁
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : PatchObject->Values)
		{
			FProperty* Prop = EditTarget->GetClass()->FindPropertyByName(FName(*Pair.Key));
			if (Prop == nullptr)
			{
				OutError = FString::Printf(TEXT("Property '%s' not found on class %s."), *Pair.Key, *EditTarget->GetClass()->GetName());
				return false;
			}
			if (Prop->HasAnyPropertyFlags(CPF_EditConst | CPF_Deprecated))
			{
				OutWarnings.Add(FString::Printf(TEXT("Property '%s' is marked EditConst/Deprecated; patched anyway via reflection."), *Pair.Key));
			}

			EditTarget->PreEditChange(Prop);
			void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(EditTarget);
			if (!JsonValueToProperty(Prop, ValuePtr, Pair.Value, OutError))
			{
				return false;
			}
			FPropertyChangedEvent Event(Prop, EPropertyChangeType::ValueSet);
			EditTarget->PostEditChangeProperty(Event);
			if (USceneComponent* SceneComp = Cast<USceneComponent>(EditTarget))
			{
				if (Pair.Key.Equals(TEXT("RelativeLocation"), ESearchCase::IgnoreCase) ||
					Pair.Key.Equals(TEXT("RelativeRotation"), ESearchCase::IgnoreCase) ||
					Pair.Key.Equals(TEXT("RelativeScale3D"), ESearchCase::IgnoreCase))
				{
					SceneComp->UpdateComponentToWorld();
				}
			}
			OutChangedFields.Add(Pair.Key);
		}

		TargetObject->MarkPackageDirty();
		return true;
	}

	bool SavePackageToDisk(UPackage* Package, FString& OutSavedFilename, FString& OutError)
	{
		if (Package == nullptr)
		{
			OutError = TEXT("Package is null.");
			return false;
		}

		UWorld* World = UWorld::FindWorldInPackage(Package);
		const bool bIsMapPackage = (World != nullptr) || Package->ContainsMap();
		const FString& PackageExt = bIsMapPackage
			? FPackageName::GetMapPackageExtension()
			: FPackageName::GetAssetPackageExtension();

		FString PackageFileName;
		if (!FPackageName::TryConvertLongPackageNameToFilename(Package->GetName(), PackageFileName, PackageExt))
		{
			OutError = FString::Printf(TEXT("Failed to resolve filename for package: %s"), *Package->GetName());
			return false;
		}

		if (World != nullptr)
		{
			// 地图包走 UE 原生 SaveMap，自动处理 PreSaveWorld/PostSaveWorld、关联地图数据及 .umap 扩展名。
			if (!FEditorFileUtils::SaveMap(World, PackageFileName))
			{
				OutError = FString::Printf(TEXT("FEditorFileUtils::SaveMap failed for: %s"), *PackageFileName);
				return false;
			}
		}
		else
		{
			const bool bSaved = UPackage::SavePackage(Package, nullptr, RF_Public | RF_Standalone, *PackageFileName, GError, nullptr, false, true, SAVE_NoError);
			if (!bSaved)
			{
				OutError = FString::Printf(TEXT("UPackage::SavePackage failed for: %s"), *PackageFileName);
				return false;
			}
		}

		OutSavedFilename = FPaths::ConvertRelativePathToFull(PackageFileName);
		return true;
	}

	FString ToCompactJsonString(const TSharedRef<FJsonObject>& Object)
	{
		FString Output;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Output);
		FJsonSerializer::Serialize(Object, Writer);
		return Output;
	}

	FString ToPrettyJsonString(const TSharedRef<FJsonObject>& Object)
	{
		FString Output;
		const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&Output);
		FJsonSerializer::Serialize(Object, Writer);
		return Output;
	}
}

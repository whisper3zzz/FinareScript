#include "Materializer/FinareBlueprintClassMaterializerInternal.h"

namespace UE::Finare::BlueprintClass::Private
{
	bool ReadCanonicalDefault(
		const FString& StateName,
		const FString& TypeKind,
		const FString& MetadataName,
		const FFunctionValueTypeDeclaration* UnrealType,
		const TSharedPtr<FJsonValue>& Value,
		FString& OutDefault,
		FString& OutError)
	{
		if (!Value.IsValid())
		{
			OutError = FString::Printf(
				TEXT("State '%s' is missing its default for '%s'."),
				*StateName,
				*MetadataName);
			return false;
		}

		if (Value->IsNull())
		{
			if ((UnrealType != nullptr && (UnrealType->Kind == EFunctionValueTypeKind::Object ||
				UnrealType->Kind == EFunctionValueTypeKind::Interface)) || MetadataName == TEXT("Finare.Unreal.UnrealObjectHandle") ||
				MetadataName == TEXT("Finare.Unreal.UnrealClassHandle"))
			{
				OutDefault = TEXT("None");
				return true;
			}
			OutError = FString::Printf(
				TEXT("State '%s' requires a non-null default for '%s'."),
				*StateName,
				*MetadataName);
			return false;
		}

		if (MetadataName == TEXT("System.Boolean") && Value->Type == EJson::Boolean)
		{
			OutDefault = Value->AsBool() ? TEXT("true") : TEXT("false");
			return true;
		}
		if (MetadataName == TEXT("System.String") && Value->Type == EJson::String)
		{
			OutDefault = Value->AsString();
			return true;
		}
		if ((MetadataName == TEXT("Finare.Unreal.UnrealName") ||
				MetadataName == TEXT("Finare.Unreal.UnrealText")) &&
			Value->Type == EJson::String)
		{
			OutDefault = Value->AsString();
			return true;
		}
		if ((MetadataName == TEXT("Finare.Unreal.UnrealSoftObjectHandle") ||
				MetadataName == TEXT("Finare.Unreal.UnrealSoftClassHandle")) &&
			Value->Type == EJson::String &&
			(UnrealType == nullptr || UnrealType->Kind == EFunctionValueTypeKind::None))
		{
			const FString PathText = Value->AsString();
			if (FinareSoftObjectPath::IsValid(PathText))
			{
				const FSoftObjectPath Path(PathText);
				if (PathText.IsEmpty() || (Path.IsValid() && Path.ToString() == PathText))
				{
					OutDefault = PathText.IsEmpty()
						             ? TEXT("None")
						             : FString::Printf(TEXT("\"%s\""), *PathText);
					return true;
				}
			}
		}
		if (TypeKind == TEXT("enum") && UnrealType != nullptr &&
			UnrealType->Kind == EFunctionValueTypeKind::Enum && Value->Type == EJson::String)
		{
			int64 EnumValue = 0;
			UEnum* Enum = LoadObject<UEnum>(nullptr, *UnrealType->UnrealTypePath);
			FString EnumName;
			if (Enum != nullptr && Enum->GetPathName() == UnrealType->UnrealTypePath &&
				Enum->GetName() == UnrealType->UnrealNativeName &&
				LexTryParseString(EnumValue, *Value->AsString()) &&
				IsBlueprintEnumValue(EnumValue) &&
				TryCanonicalEnumName(Enum, EnumValue, EnumName))
			{
				OutDefault = MoveTemp(EnumName);
				return true;
			}
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealVector") &&
			Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			double X = 0.0;
			double Y = 0.0;
			double Z = 0.0;
			if (Object.IsValid() && Object->Values.Num() == 3 &&
				Object->TryGetNumberField(TEXT("x"), X) && FMath::IsFinite(X) &&
				Object->TryGetNumberField(TEXT("y"), Y) && FMath::IsFinite(Y) &&
				Object->TryGetNumberField(TEXT("z"), Z) && FMath::IsFinite(Z))
			{
				OutDefault = FString::Printf(
					TEXT("(X=%s,Y=%s,Z=%s)"),
					*LexToString(X),
					*LexToString(Y),
					*LexToString(Z));
				return true;
			}
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealRotator") &&
			Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			double Pitch = 0.0;
			double Yaw = 0.0;
			double Roll = 0.0;
			if (Object.IsValid() && Object->Values.Num() == 3 &&
				Object->TryGetNumberField(TEXT("pitch"), Pitch) && FMath::IsFinite(Pitch) &&
				Object->TryGetNumberField(TEXT("yaw"), Yaw) && FMath::IsFinite(Yaw) &&
				Object->TryGetNumberField(TEXT("roll"), Roll) && FMath::IsFinite(Roll))
			{
				OutDefault = FString::Printf(
					TEXT("(Pitch=%s,Yaw=%s,Roll=%s)"),
					*LexToString(Pitch), *LexToString(Yaw), *LexToString(Roll));
				return true;
			}
		}
		if (MetadataName == TEXT("Finare.Unreal.UnrealTransform") &&
			Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			const TSharedPtr<FJsonObject>* Rotation = nullptr;
			const TSharedPtr<FJsonObject>* Translation = nullptr;
			const TSharedPtr<FJsonObject>* Scale = nullptr;
			double X = 0.0;
			double Y = 0.0;
			double Z = 0.0;
			double W = 0.0;
			double TX = 0.0;
			double TY = 0.0;
			double TZ = 0.0;
			double SX = 0.0;
			double SY = 0.0;
			double SZ = 0.0;
			if (Object.IsValid() && Object->Values.Num() == 3 &&
				Object->TryGetObjectField(TEXT("rotation"), Rotation) &&
				Object->TryGetObjectField(TEXT("translation"), Translation) &&
				Object->TryGetObjectField(TEXT("scale3D"), Scale) &&
				Rotation != nullptr && Translation != nullptr && Scale != nullptr &&
				(*Rotation)->Values.Num() == 4 && (*Translation)->Values.Num() == 3 &&
				(*Scale)->Values.Num() == 3 &&
				(*Rotation)->TryGetNumberField(TEXT("x"), X) && FMath::IsFinite(X) &&
				(*Rotation)->TryGetNumberField(TEXT("y"), Y) && FMath::IsFinite(Y) &&
				(*Rotation)->TryGetNumberField(TEXT("z"), Z) && FMath::IsFinite(Z) &&
				(*Rotation)->TryGetNumberField(TEXT("w"), W) && FMath::IsFinite(W) &&
				(*Translation)->TryGetNumberField(TEXT("x"), TX) && FMath::IsFinite(TX) &&
				(*Translation)->TryGetNumberField(TEXT("y"), TY) && FMath::IsFinite(TY) &&
				(*Translation)->TryGetNumberField(TEXT("z"), TZ) && FMath::IsFinite(TZ) &&
				(*Scale)->TryGetNumberField(TEXT("x"), SX) && FMath::IsFinite(SX) &&
				(*Scale)->TryGetNumberField(TEXT("y"), SY) && FMath::IsFinite(SY) &&
				(*Scale)->TryGetNumberField(TEXT("z"), SZ) && FMath::IsFinite(SZ) &&
				FMath::IsNearlyEqual(X * X + Y * Y + Z * Z + W * W, 1.0, 1e-6))
			{
				// BlueprintEditorUtils parses FTransform defaults through
				// FTransform::InitFromString, whose stable text form is
				// translation|rotator|scale.  Keep quaternion JSON/ABI intact;
				// the editor-facing default uses the engine's required Euler
				// representation and the CDO reader below uses the same form.
				const FRotator Rotator(FQuat(X, Y, Z, W));
				OutDefault = FString::Printf(
					TEXT("%s,%s,%s|%s,%s,%s|%s,%s,%s"),
					*LexToString(TX), *LexToString(TY), *LexToString(TZ),
					*LexToString(Rotator.Pitch), *LexToString(Rotator.Yaw),
					*LexToString(Rotator.Roll), *LexToString(SX),
					*LexToString(SY), *LexToString(SZ));
				return true;
			}
		}
		if (Value->Type != EJson::Number)
		{
			OutError = FString::Printf(
				TEXT("State '%s' has a default incompatible with '%s'."),
				*StateName,
				*MetadataName);
			return false;
		}

		double Number = 0.0;
		if (!ParseJsonDouble(Value, Number))
		{
			OutError = FString::Printf(TEXT("State '%s' has a non-finite default."), *StateName);
			return false;
		}
		if (MetadataName == TEXT("System.Byte"))
		{
			int64 Integer = 0;
			if (!ParseJsonInt64(Value, Integer) || Integer < 0 || Integer > MAX_uint8)
			{
				OutError = FString::Printf(TEXT("State '%s' default is outside System.Byte."), *StateName);
				return false;
			}
			OutDefault = LexToString(static_cast<uint8>(Integer));
			return true;
		}
		if (MetadataName == TEXT("System.Int32"))
		{
			int64 Integer = 0;
			if (!ParseJsonInt64(Value, Integer) || Integer < MIN_int32 || Integer > MAX_int32)
			{
				OutError = FString::Printf(TEXT("State '%s' default is outside System.Int32."), *StateName);
				return false;
			}
			OutDefault = LexToString(static_cast<int32>(Integer));
			return true;
		}
		if (MetadataName == TEXT("System.Int64"))
		{
			int64 Integer = 0;
			if (!ParseJsonInt64(Value, Integer))
			{
				OutError = FString::Printf(TEXT("State '%s' default is outside System.Int64."), *StateName);
				return false;
			}
			OutDefault = LexToString(Integer);
			return true;
		}
		if (MetadataName == TEXT("System.Single"))
		{
			const float Converted = static_cast<float>(Number);
			if (!FMath::IsFinite(Converted))
			{
				OutError = FString::Printf(TEXT("State '%s' default is outside System.Single."), *StateName);
				return false;
			}
			OutDefault = LexToString(Converted);
			return true;
		}
		if (MetadataName == TEXT("System.Double"))
		{
			OutDefault = LexToString(Number);
			return true;
		}

		OutError = FString::Printf(
			TEXT("State '%s' uses unsupported Blueprint state type '%s'."),
			*StateName,
			*MetadataName);
		return false;
	}

	bool ReadRequiredString(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError)
	{
		if (!Object.IsValid() || !Object->TryGetStringField(Field, OutValue))
		{
			OutError = FString::Printf(TEXT("Declaration requires string field '%s'."), Field);
			return false;
		}
		OutValue.TrimStartAndEndInline();
		if (OutValue.IsEmpty())
		{
			OutError = FString::Printf(TEXT("Declaration field '%s' cannot be empty."), Field);
			return false;
		}
		return true;
	}

	bool AppendFunctionValueType(
		const TSharedPtr<FJsonObject>& Object,
		bool bTopLevel,
		TArray<FName>& Prefix,
		FFunctionValueTypeDeclaration& OutType,
		FString& OutError,
		int32 Depth)
	{
		FString Kind;
		FString UnrealTypePath;
		FString UnrealNativeName;
		const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
		if (Depth > 16 || !ReadRequiredString(Object, TEXT("kind"), Kind, OutError))
		{
			OutError = TEXT("Function type nesting exceeds the supported depth or has no kind.");
			return false;
		}
		if (Kind == TEXT("array") || Kind == TEXT("set") || Kind == TEXT("map"))
		{
			const bool bMap = Kind == TEXT("map");
			const FString NativeName = bMap ? TEXT("TMap") : Kind == TEXT("array") ? TEXT("TArray") : TEXT("TSet");
			const TArray<TSharedPtr<FJsonValue>>* Arguments = nullptr;
			if (!Object->TryGetStringField(TEXT("unrealTypePath"), UnrealTypePath) ||
				!UnrealTypePath.IsEmpty() ||
				!ReadRequiredString(Object, TEXT("unrealNativeName"), UnrealNativeName, OutError) ||
				UnrealNativeName != NativeName ||
				!Object->TryGetArrayField(TEXT("fields"), Fields) || !Fields->IsEmpty() ||
				!Object->TryGetArrayField(TEXT("typeArguments"), Arguments) ||
				Arguments->Num() != (bMap ? 2 : 1))
			{
				OutError = TEXT("Container function type has invalid identity or type arguments.");
				return false;
			}
			if (bTopLevel)
			{
				OutType.Kind = bMap
					               ? EFunctionValueTypeKind::Map
					               : Kind == TEXT("array")
					               ? EFunctionValueTypeKind::Array
					               : EFunctionValueTypeKind::Set;
				OutType.UnrealNativeName = NativeName;
			}
			for (int32 Index = 0; Index < Arguments->Num(); ++Index)
			{
				const TSharedPtr<FJsonObject> Argument = (*Arguments)[Index].IsValid()
					                                         ? (*Arguments)[Index]->AsObject()
					                                         : nullptr;
				FString MetadataName;
				FFunctionValueTypeDeclaration Child;
				if (!ReadRequiredString(Argument, TEXT("typeMetadataName"), MetadataName, OutError) ||
					!ParseFunctionValueType(Argument, TEXT("unrealType"), Child, OutError, Depth + 1))
				{
					return false;
				}
				// Reserved segments cannot collide with native reflected field names.
				Prefix.Add(FName(bMap ? (Index == 0 ? TEXT("$key") : TEXT("$value")) : TEXT("$element")));
				OutType.StructFieldPaths.Add(Prefix);
				for (const TArray<FName>& ChildPath : Child.StructFieldPaths)
				{
					TArray<FName> Path = Prefix;
					Path.Append(ChildPath);
					OutType.StructFieldPaths.Add(MoveTemp(Path));
				}
				Prefix.Pop();
				if (bTopLevel)
				{
					OutType.ArgumentMetadataNames.Add(MetadataName);
					OutType.TypeArguments.Add(MoveTemp(Child));
				}
			}
			return true;
		}
		if (
			!ReadRequiredString(Object, TEXT("unrealTypePath"), UnrealTypePath, OutError) ||
			!ReadRequiredString(Object, TEXT("unrealNativeName"), UnrealNativeName, OutError) ||
			!Object->TryGetArrayField(TEXT("fields"), Fields) || Fields == nullptr)
		{
			if (OutError.IsEmpty())
			{
				OutError = TEXT("Function Unreal value type requires a fields array.");
			}
			return false;
		}

		const EFunctionValueTypeKind ParsedKind = Kind == TEXT("enum")
			                                          ? EFunctionValueTypeKind::Enum
			                                          : Kind == TEXT("struct")
			                                          ? EFunctionValueTypeKind::Struct
			                                          : Kind == TEXT("object") ? EFunctionValueTypeKind::Object
			                                          : Kind == TEXT("interface") ? EFunctionValueTypeKind::Interface
			                                          : EFunctionValueTypeKind::None;
		if (ParsedKind == EFunctionValueTypeKind::None ||
			!UnrealTypePath.StartsWith(TEXT("/Script/")) ||
			Object->HasField(TEXT("typeArguments")) ||
			(ParsedKind != EFunctionValueTypeKind::Struct && !Fields->IsEmpty()))
		{
			OutError = FString::Printf(
				TEXT("Function Unreal value type '%s' has an invalid kind, path, or field contract."),
				*UnrealTypePath);
			return false;
		}
		if (bTopLevel)
		{
			OutType.Kind = ParsedKind;
			OutType.UnrealTypePath = UnrealTypePath;
			OutType.UnrealNativeName = UnrealNativeName;
		}

		if (ParsedKind != EFunctionValueTypeKind::Struct)
		{
			return true;
		}
		for (int32 Index = 0; Index < Fields->Num(); ++Index)
		{
			const TSharedPtr<FJsonObject> Field = (*Fields)[Index].IsValid()
				                                      ? (*Fields)[Index]->AsObject()
				                                      : nullptr;
			FString NativeName;
			double DeclaredIndex = -1.0;
			if (!ReadRequiredString(Field, TEXT("nativeName"), NativeName, OutError) ||
				!Field->TryGetNumberField(TEXT("index"), DeclaredIndex) ||
				DeclaredIndex != static_cast<double>(Index))
			{
				if (OutError.IsEmpty())
				{
					OutError = FString::Printf(
						TEXT("Function struct '%s' has invalid field identity at index %d."),
						*UnrealTypePath,
						Index);
				}
				return false;
			}
			Prefix.Add(FName(*NativeName));
			OutType.StructFieldPaths.Add(Prefix);
			const TSharedPtr<FJsonObject>* Nested = nullptr;
			if (Field->HasField(TEXT("unrealType")))
			{
				if (!Field->TryGetObjectField(TEXT("unrealType"), Nested) ||
					Nested == nullptr || !Nested->IsValid() ||
					!AppendFunctionValueType(*Nested, false, Prefix, OutType, OutError, Depth + 1))
				{
					Prefix.Pop();
					return false;
				}
			}
			Prefix.Pop();
		}
		return true;
	}

	bool ParseFunctionValueType(
		const TSharedPtr<FJsonObject>& Owner,
		const TCHAR* Field,
		FFunctionValueTypeDeclaration& OutType,
		FString& OutError,
		int32 Depth)
	{
		OutType = FFunctionValueTypeDeclaration();
		if (!Owner.IsValid() || !Owner->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (!Owner->TryGetObjectField(Field, Object) || Object == nullptr || !Object->IsValid())
		{
			OutError = FString::Printf(TEXT("Function value type field '%s' must be an object."), Field);
			return false;
		}
		TArray<FName> Prefix;
		return AppendFunctionValueType(*Object, true, Prefix, OutType, OutError, Depth);
	}

	FFinareManagedValueTypeBinding MakeRuntimeValueTypeBinding(
		const FFunctionValueTypeDeclaration& Declaration)
	{
		FFinareManagedValueTypeBinding Result;
		// UObject wire cells remain handles. The generated FProperty owns the exact class/interface constraint.
		if (Declaration.Kind != EFunctionValueTypeKind::Object && Declaration.Kind != EFunctionValueTypeKind::Interface)
			Result.UnrealTypePath = Declaration.UnrealTypePath;
		Result.StructFields.Reserve(Declaration.StructFieldPaths.Num());
		for (const TArray<FName>& Path : Declaration.StructFieldPaths)
		{
			FFinareManagedStructFieldPath& Field = Result.StructFields.AddDefaulted_GetRef();
			Field.Segments = Path;
		}
		return Result;
	}

	bool ParseGameplayBindings(
		EFinareClassKind ClassKind,
		const TArray<TSharedPtr<FJsonValue>>& Functions,
		TArray<FInputActionDeclaration>& OutInputBindings,
		TArray<FDelegateBindingDeclaration>& OutDelegateBindings,
		TArray<FInterfaceFunctionDeclaration>& OutInterfaceBindings,
		TMap<FGuid, FName>& OutInterfaceFunctionNames,
		FString& OutError)
	{
		OutInputBindings.Reset();
		OutDelegateBindings.Reset();
		OutInterfaceBindings.Reset();
		OutInterfaceFunctionNames.Reset();
		const bool bGameplayClass = ClassKind == EFinareClassKind::Actor ||
			ClassKind == EFinareClassKind::ActorComponent;
		TSet<FGuid> SeenBindingIds;
		TSet<FString> SeenRoutes;

		for (const TSharedPtr<FJsonValue>& FunctionValue : Functions)
		{
			const TSharedPtr<FJsonObject> Function = FunctionValue.IsValid()
				                                         ? FunctionValue->AsObject()
				                                         : nullptr;
			FString FunctionIdText;
			FString ManagedNameText;
			bool bIsStatic = false;
			bool bIsPublic = false;
			bool bIsEvent = false;
			if (!ReadRequiredString(Function, TEXT("id"), FunctionIdText, OutError) ||
				!ReadRequiredString(Function, TEXT("name"), ManagedNameText, OutError) ||
				!Function->TryGetBoolField(TEXT("isStatic"), bIsStatic) ||
				!Function->TryGetBoolField(TEXT("isPublic"), bIsPublic) ||
				!Function->TryGetBoolField(TEXT("isEvent"), bIsEvent))
			{
				if (OutError.IsEmpty())
				{
					OutError = TEXT("Gameplay bindings require complete function identity and flags.");
				}
				return false;
			}
			FGuid FunctionId;
			const FName ManagedName(*ManagedNameText);
			if (!ParseSemanticId(FunctionIdText, FunctionId) || ManagedName.IsNone())
			{
				OutError = FString::Printf(
					TEXT("Gameplay binding function '%s' has an invalid stable identity."),
					*ManagedNameText);
				return false;
			}

			const TArray<TSharedPtr<FJsonValue>>* InputActions = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* DelegateBindings = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* InterfaceFunctions = nullptr;
			if ((Function->HasField(TEXT("inputActions")) &&
					(!Function->TryGetArrayField(TEXT("inputActions"), InputActions) ||
						InputActions == nullptr)) ||
				(Function->HasField(TEXT("delegateBindings")) &&
					(!Function->TryGetArrayField(TEXT("delegateBindings"), DelegateBindings) ||
						DelegateBindings == nullptr)) ||
				(Function->HasField(TEXT("interfaceFunctions")) &&
					(!Function->TryGetArrayField(TEXT("interfaceFunctions"), InterfaceFunctions) ||
						InterfaceFunctions == nullptr)))
			{
				OutError = FString::Printf(
					TEXT("Gameplay binding arrays for '%s' are invalid."),
					*ManagedNameText);
				return false;
			}
			const bool bHasBindings =
				(InputActions != nullptr && !InputActions->IsEmpty()) ||
				(DelegateBindings != nullptr && !DelegateBindings->IsEmpty()) ||
				(InterfaceFunctions != nullptr && !InterfaceFunctions->IsEmpty());
			if (bHasBindings && !bGameplayClass)
			{
				OutError = FString::Printf(
					TEXT("Only Actor and ActorComponent Script Classes can bind gameplay method '%s'."),
					*ManagedNameText);
				return false;
			}

			if (InputActions != nullptr)
			{
				if (!InputActions->IsEmpty() && (!bIsPublic || bIsStatic || bIsEvent))
				{
					OutError = FString::Printf(
						TEXT("Enhanced Input handler '%s' must be a public instance non-delegate method."),
						*ManagedNameText);
					return false;
				}
				for (const TSharedPtr<FJsonValue>& BindingValue : *InputActions)
				{
					const TSharedPtr<FJsonObject> Binding = BindingValue.IsValid()
						                                        ? BindingValue->AsObject()
						                                        : nullptr;
					FString BindingIdText;
					FString ActionPath;
					FString TriggerEvent;
					FString ValueType;
					bool bConsumeInput = false;
					if (!ReadRequiredString(Binding, TEXT("id"), BindingIdText, OutError) ||
						!ReadRequiredString(Binding, TEXT("actionPath"), ActionPath, OutError) ||
						!ReadRequiredString(Binding, TEXT("triggerEvent"), TriggerEvent, OutError) ||
						!ReadRequiredString(Binding, TEXT("valueType"), ValueType, OutError) ||
						!Binding->TryGetBoolField(TEXT("consumeInput"), bConsumeInput))
					{
						return false;
					}
					FInputActionDeclaration Declaration;
					Declaration.ManagedName = ManagedName;
					Declaration.ActionPath = ActionPath;
					Declaration.bConsumeInput = bConsumeInput;
					if (TriggerEvent == TEXT("started"))
					{
						Declaration.TriggerEvent = EFinareManagedInputTriggerEvent::Started;
					}
					else if (TriggerEvent == TEXT("ongoing"))
					{
						Declaration.TriggerEvent = EFinareManagedInputTriggerEvent::Ongoing;
					}
					else if (TriggerEvent == TEXT("triggered"))
					{
						Declaration.TriggerEvent = EFinareManagedInputTriggerEvent::Triggered;
					}
					else if (TriggerEvent == TEXT("completed"))
					{
						Declaration.TriggerEvent = EFinareManagedInputTriggerEvent::Completed;
					}
					else if (TriggerEvent == TEXT("canceled"))
					{
						Declaration.TriggerEvent = EFinareManagedInputTriggerEvent::Canceled;
					}
					else
					{
						OutError = FString::Printf(
							TEXT("Enhanced Input handler '%s' has unsupported trigger '%s'."),
							*ManagedNameText,
							*TriggerEvent);
						return false;
					}
					if (ValueType == TEXT("boolean"))
					{
						Declaration.ValueType = EFinareManagedInputValueType::Boolean;
					}
					else if (ValueType == TEXT("axis1D"))
					{
						Declaration.ValueType = EFinareManagedInputValueType::Axis1D;
					}
					else if (ValueType == TEXT("axis2D"))
					{
						Declaration.ValueType = EFinareManagedInputValueType::Axis2D;
					}
					else if (ValueType == TEXT("axis3D"))
					{
						Declaration.ValueType = EFinareManagedInputValueType::Axis3D;
					}
					else
					{
						OutError = FString::Printf(
							TEXT("Enhanced Input handler '%s' has unsupported value type '%s'."),
							*ManagedNameText,
							*ValueType);
						return false;
					}
					const FString Route = FString::Printf(
						TEXT("input|%s|%s|%s"),
						*ManagedNameText,
						*ActionPath,
						*TriggerEvent);
					if (!ParseSemanticId(BindingIdText, Declaration.BindingId) ||
						ActionPath.IsEmpty() || SeenBindingIds.Contains(Declaration.BindingId) ||
						SeenRoutes.Contains(Route))
					{
						OutError = FString::Printf(
							TEXT("Enhanced Input handler '%s' has an invalid or duplicate binding."),
							*ManagedNameText);
						return false;
					}
					SeenBindingIds.Add(Declaration.BindingId);
					SeenRoutes.Add(Route);
					OutInputBindings.Add(MoveTemp(Declaration));
				}
			}

			if (DelegateBindings != nullptr)
			{
				if (!DelegateBindings->IsEmpty() && (bIsStatic || !bIsEvent))
				{
					OutError = FString::Printf(
						TEXT("Delegate handler '%s' must be an instance native-event method."),
						*ManagedNameText);
					return false;
				}
				for (const TSharedPtr<FJsonValue>& BindingValue : *DelegateBindings)
				{
					const TSharedPtr<FJsonObject> Binding = BindingValue.IsValid()
						                                        ? BindingValue->AsObject()
						                                        : nullptr;
					FString BindingIdText;
					FString SourceTypePath;
					FString EventPath;
					FString Source;
					if (!ReadRequiredString(Binding, TEXT("id"), BindingIdText, OutError) ||
						!ReadRequiredString(Binding, TEXT("sourceTypePath"), SourceTypePath, OutError) ||
						!ReadRequiredString(Binding, TEXT("eventPath"), EventPath, OutError) ||
						!ReadRequiredString(Binding, TEXT("source"), Source, OutError))
					{
						return false;
					}
					FDelegateBindingDeclaration Declaration;
					Declaration.ManagedName = ManagedName;
					Declaration.SourceTypePath = SourceTypePath;
					Declaration.EventPath = EventPath;
					if (Source == TEXT("target"))
					{
						Declaration.Source = EFinareManagedDelegateSource::Target;
					}
					else if (Source == TEXT("host"))
					{
						Declaration.Source = EFinareManagedDelegateSource::Host;
					}
					else
					{
						OutError = FString::Printf(
							TEXT("Delegate handler '%s' has unsupported source '%s'."),
							*ManagedNameText,
							*Source);
						return false;
					}
					const TSharedPtr<FJsonValue> SourceMember =
						Binding->TryGetField(TEXT("sourceMember"));
					if (SourceMember.IsValid() && !SourceMember->IsNull() &&
						!SourceMember->TryGetString(Declaration.SourceMember))
					{
						OutError = FString::Printf(
							TEXT("Delegate handler '%s' sourceMember must be a string or null."),
							*ManagedNameText);
						return false;
					}
					const FString Route = FString::Printf(
						TEXT("delegate|%s|%s|%s|%s"),
						*ManagedNameText,
						*SourceTypePath,
						*EventPath,
						*Source);
					if (!ParseSemanticId(BindingIdText, Declaration.BindingId) ||
						SourceTypePath.IsEmpty() || EventPath.IsEmpty() ||
						SeenBindingIds.Contains(Declaration.BindingId) ||
						SeenRoutes.Contains(Route))
					{
						OutError = FString::Printf(
							TEXT("Delegate handler '%s' has an invalid or duplicate binding."),
							*ManagedNameText);
						return false;
					}
					SeenBindingIds.Add(Declaration.BindingId);
					SeenRoutes.Add(Route);
					OutDelegateBindings.Add(MoveTemp(Declaration));
				}
			}

			if (InterfaceFunctions != nullptr)
			{
				if (!InterfaceFunctions->IsEmpty() && (!bIsPublic || bIsStatic || bIsEvent))
				{
					OutError = FString::Printf(
						TEXT("Interface implementation '%s' must be a public instance non-delegate method."),
						*ManagedNameText);
					return false;
				}
				for (const TSharedPtr<FJsonValue>& BindingValue : *InterfaceFunctions)
				{
					const TSharedPtr<FJsonObject> Binding = BindingValue.IsValid()
						                                        ? BindingValue->AsObject()
						                                        : nullptr;
					FString BindingIdText;
					FString InterfacePath;
					FString FunctionNameText;
					if (!ReadRequiredString(Binding, TEXT("id"), BindingIdText, OutError) ||
						!ReadRequiredString(Binding, TEXT("interfacePath"), InterfacePath, OutError) ||
						!ReadRequiredString(Binding, TEXT("functionName"), FunctionNameText, OutError))
					{
						return false;
					}
					FInterfaceFunctionDeclaration Declaration;
					Declaration.InterfacePath = InterfacePath;
					Declaration.FunctionName = FName(*FunctionNameText);
					Declaration.ManagedName = ManagedName;
					Declaration.FunctionId = FunctionId;
					const FString Route = FString::Printf(
						TEXT("interface|%s|%s"),
						*InterfacePath,
						*FunctionNameText);
					if (!ParseSemanticId(BindingIdText, Declaration.BindingId) ||
						!InterfacePath.StartsWith(TEXT("/Script/")) ||
						Declaration.FunctionName.IsNone() ||
						SeenBindingIds.Contains(Declaration.BindingId) ||
						SeenRoutes.Contains(Route))
					{
						OutError = FString::Printf(
							TEXT("Interface implementation '%s' has an invalid or duplicate binding."),
							*ManagedNameText);
						return false;
					}
					if (const FName* ExistingName = OutInterfaceFunctionNames.Find(FunctionId);
						ExistingName != nullptr && *ExistingName != Declaration.FunctionName)
					{
						OutError = FString::Printf(
							TEXT("Managed method '%s' cannot implement differently named native interface functions."),
							*ManagedNameText);
						return false;
					}
					OutInterfaceFunctionNames.Add(FunctionId, Declaration.FunctionName);
					SeenBindingIds.Add(Declaration.BindingId);
					SeenRoutes.Add(Route);
					OutInterfaceBindings.Add(MoveTemp(Declaration));
				}
			}
		}
		return true;
	}
}

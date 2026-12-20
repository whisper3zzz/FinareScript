#include "Widgets/AuthoringSurface/SFinareAuthoringSurfaceInternal.h"

#define LOCTEXT_NAMESPACE "FinareAuthoringSurface"

void SFinareAuthoringSurface::LoadNodePalettePreferences()
{
	FavoriteNodePaletteActionIds.Reset();
	RecentNodePaletteActionIds.Reset();
	if (GConfig != nullptr)
	{
		GConfig->GetArray(
			UE::Finare::AuthoringSurface::Slate::Private::NodePaletteConfigSection,
			TEXT("Favorites"),
			FavoriteNodePaletteActionIds,
			GEditorPerProjectIni);
		GConfig->GetArray(
			UE::Finare::AuthoringSurface::Slate::Private::NodePaletteConfigSection,
			TEXT("Recents"),
			RecentNodePaletteActionIds,
			GEditorPerProjectIni);
	}

	const auto NormalizeIds = [](TArray<FString>& Ids, int32 MaxCount)
	{
		TSet<FString> Seen;
		Ids.RemoveAll([&Seen](FString& Id)
		{
			Id.TrimStartAndEndInline();
			if (Id.IsEmpty() || Seen.Contains(Id))
			{
				return true;
			}
			Seen.Add(Id);
			return false;
		});
		if (Ids.Num() > MaxCount)
		{
			Ids.SetNum(MaxCount);
		}
	};
	NormalizeIds(FavoriteNodePaletteActionIds, 128);
	NormalizeIds(
		RecentNodePaletteActionIds,
		FFinareNodePaletteModel::MaxRecentActions);
}

void SFinareAuthoringSurface::SaveNodePalettePreferences() const
{
	if (GConfig == nullptr)
	{
		return;
	}
	GConfig->SetArray(
		UE::Finare::AuthoringSurface::Slate::Private::NodePaletteConfigSection,
		TEXT("Favorites"),
		FavoriteNodePaletteActionIds,
		GEditorPerProjectIni);
	GConfig->SetArray(
		UE::Finare::AuthoringSurface::Slate::Private::NodePaletteConfigSection,
		TEXT("Recents"),
		RecentNodePaletteActionIds,
		GEditorPerProjectIni);
	GConfig->Flush(false, GEditorPerProjectIni);
}

void SFinareAuthoringSurface::LoadCanvasPreferences()
{
	bShowCanvasMinimap = true;
	if (GConfig != nullptr)
	{
		GConfig->GetBool(
			UE::Finare::AuthoringSurface::Slate::Private::CanvasConfigSection,
			TEXT("ShowMinimap"),
			bShowCanvasMinimap,
			GEditorPerProjectIni);
	}
}

void SFinareAuthoringSurface::SaveCanvasPreferences() const
{
	if (GConfig == nullptr)
	{
		return;
	}
	GConfig->SetBool(
		UE::Finare::AuthoringSurface::Slate::Private::CanvasConfigSection,
		TEXT("ShowMinimap"),
		bShowCanvasMinimap,
		GEditorPerProjectIni);
	GConfig->Flush(false, GEditorPerProjectIni);
}

void SFinareAuthoringSurface::RefreshNodePaletteItems()
{
	FilteredNodePaletteItems.Reset();
	if (AuthoringGraph.IsValid())
	{
		TArray<FFinareNodePaletteItem> Items = FFinareNodePaletteModel::Build(
			AuthoringGraph->PaletteActions,
			NodePaletteSearchText,
			FavoriteNodePaletteActionIds,
			RecentNodePaletteActionIds,
			!ActiveBlockRegionId.IsEmpty());
		FilteredNodePaletteItems.Reserve(Items.Num());
		for (FFinareNodePaletteItem& Item : Items)
		{
			FilteredNodePaletteItems.Add(
				MakeShared<FFinareNodePaletteItem>(MoveTemp(Item)));
		}
	}
	if (NodePaletteListView.IsValid())
	{
		NodePaletteListView->RequestListRefresh();
	}
}

void SFinareAuthoringSurface::RecordNodePaletteUsage(const FString& ActionId)
{
	FFinareNodePaletteModel::RecordRecent(RecentNodePaletteActionIds, ActionId);
	SaveNodePalettePreferences();
	RefreshNodePaletteItems();
}

FText SFinareAuthoringSurface::GetNodePaletteContextText() const
{
	if (ActiveFunctionId.IsEmpty())
	{
		return LOCTEXT("NodePaletteNoFunction", "Select a function to discover valid nodes");
	}
	if (ActiveBlockRegionId.IsEmpty())
	{
		return LOCTEXT("NodePaletteFunctionContext", "Function context · events only");
	}
	return FText::Format(
		LOCTEXT("NodePaletteBlockContext", "{0} · active block"),
		FText::FromString(ActiveFunctionSignature));
}

void SFinareAuthoringSurface::RebuildNodePalette(
	const FFinareAuthoringFunction& Function)
{
	if (!AuthoringGraph.IsValid())
	{
		return;
	}
	AuthoringGraph->PaletteActions.Reset();
	const auto HasBoundType = [&Function](const FString& DisplayName)
	{
		return Function.Parameters.ContainsByPredicate(
				[&DisplayName](const FFinareAuthoringParameter& Parameter)
				{
					return Parameter.TypeDisplayName == DisplayName && !Parameter.TypeId.IsEmpty();
				}) ||
			Function.Actions.ContainsByPredicate(
				[&DisplayName](const FFinareAuthoringAction& Action)
				{
					return Action.Ports.ContainsByPredicate(
						[&DisplayName](const FFinareAuthoringPort& Port)
						{
							return !Port.IsControl() && Port.TypeDisplayName == DisplayName &&
								!Port.TypeId.IsEmpty();
						});
				});
	};
	if (HasBoundType(TEXT("int")))
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("local.int"), TEXT("Variables"), TEXT("Integer Local"),
				TEXT("Insert a typed int local initialized to 0."),
				TEXT("variable local integer int number")
			});
	}
	int32 IntParameterCount = 0;
	for (const FFinareAuthoringParameter& Parameter : Function.Parameters)
	{
		if (Parameter.TypeDisplayName == TEXT("int") && !Parameter.TypeId.IsEmpty())
		{
			++IntParameterCount;
		}
	}
	if (IntParameterCount >= 1)
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.switch"), TEXT("Flow Control"), TEXT("Switch on Integer"),
				TEXT("Insert a typed switch with case 0 and default sections."),
				TEXT("switch case select integer branch")
			});
	}
	if (IntParameterCount >= 2)
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("value.add"), TEXT("Math|Integer"), TEXT("Add Expression"),
				TEXT("Insert a typed local containing the sum of two int parameters."),
				TEXT("add plus sum arithmetic math integer")
			});
	}
	if (HasBoundType(TEXT("bool")))
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.branch"), TEXT("Flow Control"), TEXT("Branch"),
				TEXT("Insert a structured C# if block with a true condition."),
				TEXT("if condition boolean bool branch")
			});
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.while"), TEXT("Flow Control"), TEXT("While Loop"),
				TEXT("Insert a structured C# while block with a true condition."),
				TEXT("while loop repeat condition")
			});
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.doWhile"), TEXT("Flow Control"), TEXT("Do While Loop"),
				TEXT("Insert a structured C# do/while block with a true condition."),
				TEXT("do while loop repeat condition")
			});
	}
	if (HasBoundType(TEXT("int")) && HasBoundType(TEXT("bool")))
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.for"), TEXT("Flow Control"), TEXT("For Loop"),
				TEXT("Insert a bounded C# for loop with an editable int index."),
				TEXT("for loop iterate index integer")
			});
	}
	bool bInsideLoop = false;
	bool bInsideSwitch = false;
	for (const FFinareAuthoringRegion* Context = ResolveActiveBlockRegion(Function);
	     Context != nullptr;
	     Context = Context->ParentRegionId.IsEmpty()
		               ? nullptr
		               : Function.FindRegion(Context->ParentRegionId))
	{
		bInsideLoop |= Context->Kind == TEXT("loop");
		bInsideSwitch |= Context->Kind == TEXT("switch");
	}
	if (bInsideLoop || bInsideSwitch)
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.break"), TEXT("Flow Control"), TEXT("Break"),
				TEXT("Exit the nearest selected loop or switch region."),
				TEXT("break exit loop switch")
			});
	}
	if (bInsideLoop)
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.continue"), TEXT("Flow Control"), TEXT("Continue"),
				TEXT("Continue the nearest selected loop region."),
				TEXT("continue next iteration loop")
			});
	}
	if (Function.Actions.ContainsByPredicate(
		[](const FFinareAuthoringAction& Action)
		{
			const FFinareAuthoringPort* ReturnValue =
				Action.GraphKind == TEXT("return")
					? Action.FindPort(TEXT("value"), TEXT("input"))
					: nullptr;
			return ReturnValue != nullptr && !ReturnValue->TypeId.IsEmpty();
		}))
	{
		AuthoringGraph->PaletteActions.Add(
			{
				TEXT("flow.return"), TEXT("Flow Control"), TEXT("Return"),
				TEXT("Insert a typed return default(T) at the end of the selected block."),
				TEXT("return result exit function default")
			});
	}
	ReflectedPaletteActions.Reset();

	FString ConfiguredCatalogPath;
	if (const UFinareAsset* ScriptAsset = LoadedScriptAsset.Get())
	{
		ConfiguredCatalogPath = ScriptAsset->ResolveApiNodeCatalogPath();
	}
	if (ConfiguredCatalogPath.IsEmpty())
	{
		ConfiguredCatalogPath =
			TEXT("{ProjectDir}/../samples/Unreal/FinareRuntime.api-nodes.json");
	}
	const FString ManifestPath = FFinareAuthoringSurfaceReader::ResolveConfiguredPath(
		ConfiguredCatalogPath);
	FString ManifestJson;
	TSharedPtr<FJsonObject> Manifest;
	if (!FFileHelper::LoadFileToString(ManifestJson, *ManifestPath) ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ManifestJson), Manifest) ||
		!Manifest.IsValid())
	{
		RefreshNodePaletteItems();
		return;
	}
	FString CatalogSchema;
	if (!Manifest->TryGetStringField(TEXT("schemaVersion"), CatalogSchema) ||
		CatalogSchema != TEXT("unifiedscript.unreal-api-node-catalog/v0.2") &&
		CatalogSchema != TEXT("unifiedscript.unreal-api-node-catalog/v0.1"))
	{
		RefreshNodePaletteItems();
		return;
	}

	const auto FindGeneratedNode = [](
		const TSharedPtr<FJsonObject>& Type,
		const FString& ActionId) -> TSharedPtr<FJsonObject>
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
		if (!Type.IsValid() || !Type->TryGetArrayField(TEXT("nodes"), Nodes) || Nodes == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& NodeValue : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node =
				NodeValue.IsValid() ? NodeValue->AsObject() : nullptr;
			FString NodeId;
			if (Node.IsValid() && Node->TryGetStringField(TEXT("id"), NodeId) &&
				NodeId == ActionId)
			{
				return Node;
			}
		}
		return nullptr;
	};
	const auto FindGeneratedNodeByMemberPath = [](
		const TSharedPtr<FJsonObject>& Type,
		const FString& MemberPath,
		const FString& Kind) -> TSharedPtr<FJsonObject>
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = nullptr;
		if (!Type.IsValid() || !Type->TryGetArrayField(TEXT("nodes"), Nodes) || Nodes == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& NodeValue : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node =
				NodeValue.IsValid() ? NodeValue->AsObject() : nullptr;
			FString NodeMemberPath;
			FString NodeKind;
			if (Node.IsValid() &&
				Node->TryGetStringField(TEXT("memberPath"), NodeMemberPath) &&
				Node->TryGetStringField(TEXT("kind"), NodeKind) &&
				NodeMemberPath == MemberPath && NodeKind == Kind)
			{
				return Node;
			}
		}
		return nullptr;
	};
	const auto MakeGeneratedPaletteAction = [](
		const TSharedPtr<FJsonObject>& Node,
		const FString& ActionId,
		const FString& FallbackCategory,
		const FString& FallbackTitle,
		const FString& FallbackTooltip,
		const FString& Keywords,
		bool bRequiresBlock) -> FFinareGraphPaletteAction
	{
		FFinareGraphPaletteAction Action;
		Action.ActionId = ActionId;
		Action.Category = FallbackCategory;
		Action.Title = FallbackTitle;
		Action.Tooltip = FallbackTooltip;
		Action.Keywords = Keywords;
		Action.bRequiresBlock = bRequiresBlock;
		if (!Node.IsValid())
		{
			return Action;
		}
		Node->TryGetStringField(TEXT("category"), Action.Category);
		Node->TryGetStringField(TEXT("title"), Action.Title);
		Node->TryGetStringField(TEXT("tooltip"), Action.Tooltip);
		Node->TryGetBoolField(TEXT("deprecated"), Action.bDeprecated);
		Node->TryGetBoolField(TEXT("latent"), Action.bLatent);

		TArray<FString> Restrictions;
		FString LatentInfo;
		if (Action.bLatent)
		{
			Node->TryGetStringField(TEXT("latentInfoParameter"), LatentInfo);
			Restrictions.Add(LatentInfo.IsEmpty()
				                 ? TEXT("Latent")
				                 : FString::Printf(TEXT("Latent (%s)"), *LatentInfo));
		}
		FString ThreadRequirement;
		if (Node->TryGetStringField(TEXT("threadRequirement"), ThreadRequirement))
		{
			Restrictions.Add(ThreadRequirement == TEXT("anyThread")
				                 ? TEXT("Any thread")
				                 : TEXT("Game thread only"));
		}
		FString WorldRequirement;
		FString WorldContextParameter;
		Node->TryGetStringField(TEXT("worldRequirement"), WorldRequirement);
		Node->TryGetStringField(TEXT("worldContextParameter"), WorldContextParameter);
		if (WorldRequirement == TEXT("worldContext"))
		{
			Restrictions.Add(WorldContextParameter.IsEmpty()
				                 ? TEXT("Requires World context")
				                 : FString::Printf(
					                 TEXT("Requires World context (%s)"),
					                 *WorldContextParameter));
		}
		else if (!WorldContextParameter.IsEmpty())
		{
			Restrictions.Add(FString::Printf(
				TEXT("World context optional (%s)"),
				*WorldContextParameter));
		}

		TArray<FString> Defaults;
		const TArray<TSharedPtr<FJsonValue>>* Pins = nullptr;
		if (Node->TryGetArrayField(TEXT("pins"), Pins) && Pins != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& PinValue : *Pins)
			{
				const TSharedPtr<FJsonObject> Pin =
					PinValue.IsValid() ? PinValue->AsObject() : nullptr;
				FString PinName;
				FString DefaultValue;
				if (Pin.IsValid() && Pin->TryGetStringField(TEXT("name"), PinName) &&
					Pin->TryGetStringField(TEXT("defaultValue"), DefaultValue))
				{
					Defaults.Add(PinName + TEXT("=") + DefaultValue);
				}
			}
		}
		if (!Defaults.IsEmpty())
		{
			Restrictions.Add(TEXT("Defaults: ") + FString::Join(Defaults, TEXT(", ")));
		}
		if (Action.bDeprecated)
		{
			FString Message;
			Node->TryGetStringField(TEXT("deprecationMessage"), Message);
			Restrictions.Add(Message.IsEmpty()
				                 ? TEXT("Deprecated")
				                 : TEXT("Deprecated: ") + Message);
		}
		Action.RestrictionSummary = FString::Join(Restrictions, TEXT(" | "));
		if (!Action.RestrictionSummary.IsEmpty())
		{
			Action.Tooltip += TEXT("\n\nContract: ") + Action.RestrictionSummary;
			Action.Keywords += TEXT(" ") + Action.RestrictionSummary;
		}
		return Action;
	};

	const auto TypeDisplayName = [](const TSharedPtr<FJsonObject>& Type) -> FString
	{
		FString Kind;
		if (!Type.IsValid() || !Type->TryGetStringField(TEXT("kind"), Kind))
		{
			return FString();
		}
		if (Kind == TEXT("boolean"))
		{
			return TEXT("bool");
		}
		if (Kind == TEXT("int32"))
		{
			return TEXT("int");
		}
		if (Kind == TEXT("int64"))
		{
			return TEXT("long");
		}
		if (Kind == TEXT("float32"))
		{
			return TEXT("float");
		}
		if (Kind == TEXT("float64"))
		{
			return TEXT("double");
		}
		if (Kind == TEXT("string") || Kind == TEXT("name") || Kind == TEXT("text"))
		{
			return TEXT("string");
		}
		FString TypePath;
		if (Kind == TEXT("object") && Type->TryGetStringField(TEXT("typePath"), TypePath))
		{
			FString Left;
			FString Right;
			return TypePath.Split(TEXT("."), &Left, &Right, ESearchCase::CaseSensitive,
			                      ESearchDir::FromEnd)
				       ? Right
				       : TypePath;
		}
		return FString();
	};
	TFunction<FString(const TSharedPtr<FJsonObject>&)> ManagedEventTypeName;
	ManagedEventTypeName = [&ManagedEventTypeName](
		const TSharedPtr<FJsonObject>& Type) -> FString
		{
			FString Kind;
			if (!Type.IsValid() || !Type->TryGetStringField(TEXT("kind"), Kind))
			{
				return FString();
			}
			if (Kind == TEXT("boolean"))
			{
				return TEXT("bool");
			}
			if (Kind == TEXT("int8"))
			{
				return TEXT("sbyte");
			}
			if (Kind == TEXT("uint8"))
			{
				return TEXT("byte");
			}
			if (Kind == TEXT("int16"))
			{
				return TEXT("short");
			}
			if (Kind == TEXT("uint16"))
			{
				return TEXT("ushort");
			}
			if (Kind == TEXT("int32"))
			{
				return TEXT("int");
			}
			if (Kind == TEXT("uint32"))
			{
				return TEXT("uint");
			}
			if (Kind == TEXT("int64"))
			{
				return TEXT("long");
			}
			if (Kind == TEXT("uint64"))
			{
				return TEXT("ulong");
			}
			if (Kind == TEXT("float32"))
			{
				return TEXT("float");
			}
			if (Kind == TEXT("float64"))
			{
				return TEXT("double");
			}
			if (Kind == TEXT("string"))
			{
				return TEXT("string");
			}
			if (Kind == TEXT("name"))
			{
				return TEXT("global::Finare.Unreal.UnrealName");
			}
			if (Kind == TEXT("text"))
			{
				return TEXT("global::Finare.Unreal.UnrealText");
			}
			if (Kind == TEXT("object"))
			{
				return TEXT("global::Finare.Unreal.UnrealObjectHandle");
			}
			if (Kind == TEXT("class"))
			{
				return TEXT("global::Finare.Unreal.UnrealClassHandle");
			}
			if (Kind == TEXT("enum"))
			{
				return TEXT("global::Finare.Unreal.UnrealEnumValue");
			}
			FString TypePath;
			if (Kind == TEXT("struct") && Type->TryGetStringField(TEXT("typePath"), TypePath))
			{
				if (TypePath == TEXT("/Script/CoreUObject.Vector"))
				{
					return TEXT("global::Finare.Unreal.UnrealVector");
				}
				if (TypePath == TEXT("/Script/CoreUObject.Rotator"))
				{
					return TEXT("global::Finare.Unreal.UnrealRotator");
				}
				if (TypePath == TEXT("/Script/CoreUObject.Transform"))
				{
					return TEXT("global::Finare.Unreal.UnrealTransform");
				}
				return FString();
			}
			const TSharedPtr<FJsonObject>* Element = nullptr;
			if ((Kind == TEXT("array") || Kind == TEXT("set")) &&
				Type->TryGetObjectField(TEXT("elementType"), Element) && Element != nullptr)
			{
				const FString ManagedElement = ManagedEventTypeName(*Element);
				if (ManagedElement.IsEmpty())
				{
					return FString();
				}
				return Kind == TEXT("array")
					       ? FString::Printf(
						       TEXT("global::System.Collections.Generic.IReadOnlyList<%s>"),
						       *ManagedElement)
					       : FString::Printf(
						       TEXT("global::System.Collections.Generic.IReadOnlySet<%s>"),
						       *ManagedElement);
			}
			const TSharedPtr<FJsonObject>* Key = nullptr;
			const TSharedPtr<FJsonObject>* Value = nullptr;
			if (Kind == TEXT("map") && Type->TryGetObjectField(TEXT("keyType"), Key) &&
				Key != nullptr && Type->TryGetObjectField(TEXT("valueType"), Value) &&
				Value != nullptr)
			{
				const FString ManagedKey = ManagedEventTypeName(*Key);
				const FString ManagedValue = ManagedEventTypeName(*Value);
				return ManagedKey.IsEmpty() || ManagedValue.IsEmpty()
					       ? FString()
					       : FString::Printf(
						       TEXT("global::System.Collections.Generic.IReadOnlyDictionary<%s, %s>"),
						       *ManagedKey,
						       *ManagedValue);
			}
			return FString();
		};
	const auto FindBoundTypeId = [&Function](const FString& DisplayName) -> FString
	{
		for (const FFinareAuthoringParameter& Parameter : Function.Parameters)
		{
			if (Parameter.TypeDisplayName == DisplayName && !Parameter.TypeId.IsEmpty())
			{
				return Parameter.TypeId;
			}
		}
		for (const FFinareAuthoringAction& Action : Function.Actions)
		{
			for (const FFinareAuthoringPort& Port : Action.Ports)
			{
				if (Port.TypeDisplayName == DisplayName && !Port.TypeId.IsEmpty())
				{
					return Port.TypeId;
				}
			}
		}
		return FString();
	};

	const TArray<TSharedPtr<FJsonValue>>* Types = nullptr;
	if (!Manifest->TryGetArrayField(TEXT("types"), Types) || Types == nullptr)
	{
		RefreshNodePaletteItems();
		return;
	}
	FString ManagedNamespace = TEXT("Finare.Unreal.Generated");
	Manifest->TryGetStringField(TEXT("managedNamespace"), ManagedNamespace);
	const FFinareAuthoringAsset* ActiveAsset = Document.Assets.FindByPredicate(
		[&Function](const FFinareAuthoringAsset& Asset)
		{
			return Asset.Functions.ContainsByPredicate(
				[&Function](const FFinareAuthoringFunction& Candidate)
				{
					return Candidate.Id == Function.Id;
				});
		});
	for (const TSharedPtr<FJsonValue>& TypeValue : *Types)
	{
		const TSharedPtr<FJsonObject> Type = TypeValue.IsValid() ? TypeValue->AsObject() : nullptr;
		FString TypeName;
		FString ManagedTypeName;
		const TArray<TSharedPtr<FJsonValue>>* Functions = nullptr;
		if (!Type.IsValid() || !Type->TryGetStringField(TEXT("name"), TypeName))
		{
			continue;
		}
		if (!Type->TryGetStringField(TEXT("managedTypeName"), ManagedTypeName))
		{
			ManagedTypeName = TypeName;
		}
		const TArray<TSharedPtr<FJsonValue>>* Delegates = nullptr;
		if (Type->TryGetArrayField(TEXT("delegates"), Delegates) && Delegates != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& DelegateValue : *Delegates)
			{
				const TSharedPtr<FJsonObject> Delegate =
					DelegateValue.IsValid() ? DelegateValue->AsObject() : nullptr;
				FString MemberName;
				FString EventPath;
				const TSharedPtr<FJsonObject>* Traits = nullptr;
				const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
				bool bBlueprintAssignable = false;
				if (!Delegate.IsValid() ||
					!Delegate->TryGetStringField(TEXT("name"), MemberName) ||
					!Delegate->TryGetStringField(TEXT("path"), EventPath) ||
					!Delegate->TryGetObjectField(TEXT("traits"), Traits) || Traits == nullptr ||
					!(*Traits)->TryGetBoolField(
						TEXT("blueprintAssignable"),
						bBlueprintAssignable) || !bBlueprintAssignable ||
					!Delegate->TryGetArrayField(TEXT("parameters"), Parameters) ||
					Parameters == nullptr)
				{
					continue;
				}
				FString HandlerName = MemberName;
				for (int32 Suffix = 2; ActiveAsset != nullptr &&
				     ActiveAsset->Functions.ContainsByPredicate(
					     [&HandlerName](const FFinareAuthoringFunction& Candidate)
					     {
						     return Candidate.Name == HandlerName;
					     }); ++Suffix)
				{
					HandlerName = FString::Printf(TEXT("%s%d"), *MemberName, Suffix);
				}

				TArray<FFinareAuthoringParameter> EventParameters;
				TArray<FString> SignatureParts;
				bool bSupported = true;
				for (const TSharedPtr<FJsonValue>& ParameterValue : *Parameters)
				{
					const TSharedPtr<FJsonObject> Parameter =
						ParameterValue.IsValid() ? ParameterValue->AsObject() : nullptr;
					FString Name;
					FString Direction;
					const TSharedPtr<FJsonObject>* ParameterType = nullptr;
					if (!Parameter.IsValid() ||
						!Parameter->TryGetStringField(TEXT("name"), Name) ||
						!Parameter->TryGetStringField(TEXT("direction"), Direction) ||
						Direction != TEXT("input") ||
						!Parameter->TryGetObjectField(TEXT("type"), ParameterType) ||
						ParameterType == nullptr)
					{
						bSupported = false;
						break;
					}
					const FString ManagedType = ManagedEventTypeName(*ParameterType);
					if (ManagedType.IsEmpty())
					{
						bSupported = false;
						break;
					}
					FFinareAuthoringParameter EventParameter;
					EventParameter.Name = Name;
					EventParameter.TypeMetadataName = ManagedType;
					EventParameter.TypeDisplayName = TypeDisplayName(*ParameterType);
					EventParameters.Add(MoveTemp(EventParameter));
					SignatureParts.Add(ManagedType + TEXT(" ") + Name);
				}
				if (!bSupported)
				{
					continue;
				}

				const FString ActionId = FString::Printf(
					TEXT("ue.event|%s|%s"),
					*ManagedTypeName,
					*MemberName);
				FFinareReflectedPaletteAction EventAction;
				EventAction.bEvent = true;
				EventAction.EventPath = EventPath;
				EventAction.SourceTypeName =
					TEXT("global::") + ManagedNamespace + TEXT(".") + ManagedTypeName;
				EventAction.HandlerName = HandlerName;
				EventAction.EventParameters = MoveTemp(EventParameters);
				ReflectedPaletteActions.Add(ActionId, MoveTemp(EventAction));
				AuthoringGraph->PaletteActions.Add(MakeGeneratedPaletteAction(
					FindGeneratedNode(Type, ActionId),
					ActionId,
					TEXT("Unreal Events|") + TypeName,
					TEXT("Event ") + MemberName,
					FString::Printf(
						TEXT("Create a target-bound visual Event Entry.\n%s(%s)"),
						*MemberName,
						*FString::Join(SignatureParts, TEXT(", "))),
					FString::Printf(
						TEXT("unreal ue event delegate %s %s"),
						*TypeName,
						*MemberName),
					false));
			}
		}
		const FFinareAuthoringParameter* Receiver = Function.Parameters.FindByPredicate(
			[&ManagedTypeName](const FFinareAuthoringParameter& Parameter)
			{
				return !Parameter.TypeId.IsEmpty() &&
				(Parameter.TypeMetadataName == ManagedTypeName ||
					Parameter.TypeMetadataName.EndsWith(TEXT(".") + ManagedTypeName));
			});
		if (Receiver == nullptr)
		{
			continue;
		}
		const TArray<TSharedPtr<FJsonValue>>* Properties = nullptr;
		if (Type->TryGetArrayField(TEXT("properties"), Properties) && Properties != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& PropertyValue : *Properties)
			{
				const TSharedPtr<FJsonObject> Property =
					PropertyValue.IsValid() ? PropertyValue->AsObject() : nullptr;
				FString MemberName;
				const TSharedPtr<FJsonObject>* PropertyType = nullptr;
				const TSharedPtr<FJsonObject>* Access = nullptr;
				bool bReadable = false;
				if (!Property.IsValid() ||
					!Property->TryGetStringField(TEXT("name"), MemberName) ||
					!Property->TryGetObjectField(TEXT("type"), PropertyType) || PropertyType == nullptr ||
					!Property->TryGetObjectField(TEXT("access"), Access) || Access == nullptr ||
					!(*Access)->TryGetBoolField(TEXT("readable"), bReadable) || !bReadable)
				{
					continue;
				}
				const FString ResultTypeName = TypeDisplayName(*PropertyType);
				const FString ResultTypeId = FindBoundTypeId(ResultTypeName);
				if (ResultTypeName.IsEmpty() || ResultTypeId.IsEmpty())
				{
					continue;
				}
				const FString ActionId = FString::Printf(
					TEXT("ue.get|%s|%s"), *ManagedTypeName, *MemberName);
				ReflectedPaletteActions.Add(ActionId,
				                            {false, *Receiver, MemberName, ResultTypeName, ResultTypeId, {}});
				AuthoringGraph->PaletteActions.Add(MakeGeneratedPaletteAction(
					FindGeneratedNode(Type, ActionId),
					ActionId,
					TEXT("Unreal API|") + TypeName + TEXT("|Properties"),
					MemberName,
					FString::Printf(
						TEXT("Read reflected property %s.%s."),
						*TypeName,
						*MemberName),
					FString::Printf(
						TEXT("unreal ue api property get read %s %s"),
						*TypeName,
						*MemberName),
					true));
			}
		}
		if (!Type->TryGetArrayField(TEXT("functions"), Functions) || Functions == nullptr)
		{
			continue;
		}
		for (const TSharedPtr<FJsonValue>& FunctionValue : *Functions)
		{
			const TSharedPtr<FJsonObject> ReflectedFunction =
				FunctionValue.IsValid() ? FunctionValue->AsObject() : nullptr;
			FString MemberName;
			const TSharedPtr<FJsonObject>* ReturnType = nullptr;
			const TSharedPtr<FJsonObject>* Traits = nullptr;
			const TArray<TSharedPtr<FJsonValue>>* Parameters = nullptr;
			FString MemberPath;
			bool bCallable = false;
			if (!ReflectedFunction.IsValid() ||
				!ReflectedFunction->TryGetStringField(TEXT("name"), MemberName) ||
				!ReflectedFunction->TryGetStringField(TEXT("path"), MemberPath) ||
				!ReflectedFunction->TryGetObjectField(TEXT("returnType"), ReturnType) ||
				ReturnType == nullptr ||
				!ReflectedFunction->TryGetObjectField(TEXT("traits"), Traits) || Traits == nullptr ||
				!(*Traits)->TryGetBoolField(TEXT("callable"), bCallable) || !bCallable ||
				!ReflectedFunction->TryGetArrayField(TEXT("parameters"), Parameters) ||
				Parameters == nullptr)
			{
				continue;
			}
			const TSharedPtr<FJsonObject> GeneratedNode = FindGeneratedNodeByMemberPath(
				Type,
				MemberPath,
				TEXT("function"));
			FString ActionId;
			if (!GeneratedNode.IsValid() ||
				!GeneratedNode->TryGetStringField(TEXT("id"), ActionId))
			{
				ActionId = FString::Printf(
					TEXT("ue.call|%s|%s"), *ManagedTypeName, *MemberName);
			}
			const FString ResultTypeName = TypeDisplayName(*ReturnType);
			const FString ResultTypeId = FindBoundTypeId(ResultTypeName);
			FFinareGraphPaletteAction PaletteAction = MakeGeneratedPaletteAction(
				GeneratedNode,
				ActionId,
				TEXT("Unreal API|") + TypeName,
				MemberName,
				FString::Printf(
					TEXT("Insert reflected call %s.%s(...)."),
					*TypeName,
					*MemberName),
				FString::Printf(
					TEXT("unreal ue api function call invoke %s %s"),
					*TypeName,
					*MemberName),
				true);

			TArray<FFinareAuthoringParameter> Arguments;
			bool bAllArgumentsAvailable = true;
			bool bOmittingTrailingDefaults = false;
			FString MissingArgument;
			for (const TSharedPtr<FJsonValue>& ParameterValue : *Parameters)
			{
				const TSharedPtr<FJsonObject> ParameterObject =
					ParameterValue.IsValid() ? ParameterValue->AsObject() : nullptr;
				FString Name;
				FString Direction;
				const TSharedPtr<FJsonObject>* ParameterType = nullptr;
				if (!ParameterObject.IsValid() ||
					!ParameterObject->TryGetStringField(TEXT("name"), Name) ||
					!ParameterObject->TryGetStringField(TEXT("direction"), Direction) ||
					!ParameterObject->TryGetObjectField(TEXT("type"), ParameterType) ||
					ParameterType == nullptr)
				{
					bAllArgumentsAvailable = false;
					break;
				}
				if (Direction != TEXT("input"))
				{
					bAllArgumentsAvailable = false;
					MissingArgument = Name + TEXT(" (") + Direction + TEXT(")");
					break;
				}
				const bool bHasDefault = HasProjectableInputDefault(
					GeneratedNode,
					ParameterObject,
					Name);
				if (bOmittingTrailingDefaults)
				{
					if (!bHasDefault)
					{
						bAllArgumentsAvailable = false;
						MissingArgument = Name;
						break;
					}
					continue;
				}
				const FString DisplayName = TypeDisplayName(*ParameterType);
				const FFinareAuthoringParameter* Argument = Function.Parameters.FindByPredicate(
					[&Name, &DisplayName](const FFinareAuthoringParameter& Parameter)
					{
						return Parameter.Name.Equals(Name, ESearchCase::IgnoreCase) &&
							Parameter.TypeDisplayName == DisplayName &&
							!Parameter.TypeId.IsEmpty();
					});
				if (Argument == nullptr)
				{
					if (bHasDefault)
					{
						bOmittingTrailingDefaults = true;
						continue;
					}
					bAllArgumentsAvailable = false;
					MissingArgument = Name;
					break;
				}
				Arguments.Add(*Argument);
			}

			FString ReturnKind;
			(*ReturnType)->TryGetStringField(TEXT("kind"), ReturnKind);
			if (PaletteAction.bLatent)
			{
				PaletteAction.bEnabled = false;
				PaletteAction.UnavailableReason =
					TEXT("Latent API nodes require continuation authoring and cannot be placed yet.");
			}
			else if (ReturnKind == TEXT("void"))
			{
				PaletteAction.bEnabled = false;
				PaletteAction.UnavailableReason =
					TEXT("Void API calls require execution-statement authoring and cannot be placed yet.");
			}
			else if (ResultTypeName.IsEmpty() || ResultTypeId.IsEmpty())
			{
				PaletteAction.bEnabled = false;
				PaletteAction.UnavailableReason =
					TEXT("The reflected return type is not bound in the active Visual function.");
			}
			else if (!bAllArgumentsAvailable)
			{
				PaletteAction.bEnabled = false;
				FString WorldContextParameter;
				if (GeneratedNode.IsValid())
				{
					GeneratedNode->TryGetStringField(
						TEXT("worldContextParameter"),
						WorldContextParameter);
				}
				PaletteAction.UnavailableReason = MissingArgument == WorldContextParameter
					                                  ? FString::Printf(
						                                  TEXT(
							                                  "Requires World context parameter '%s' in the active function."),
						                                  *MissingArgument)
					                                  : FString::Printf(
						                                  TEXT(
							                                  "Requires compatible input parameter '%s' in the active function."),
						                                  *MissingArgument);
			}
			if (!PaletteAction.UnavailableReason.IsEmpty())
			{
				PaletteAction.Tooltip +=
					TEXT("\n\nUnavailable: ") + PaletteAction.UnavailableReason;
				PaletteAction.RestrictionSummary +=
					(PaletteAction.RestrictionSummary.IsEmpty() ? FString() : TEXT(" | ")) +
					PaletteAction.UnavailableReason;
			}
			if (PaletteAction.bEnabled)
			{
				ReflectedPaletteActions.Add(ActionId,
				                            {
					                            true,
					                            *Receiver,
					                            MemberName,
					                            ResultTypeName,
					                            ResultTypeId,
					                            MoveTemp(Arguments)
				                            });
			}
			AuthoringGraph->PaletteActions.Add(MoveTemp(PaletteAction));
		}
	}
	RefreshNodePaletteItems();
}


#undef LOCTEXT_NAMESPACE

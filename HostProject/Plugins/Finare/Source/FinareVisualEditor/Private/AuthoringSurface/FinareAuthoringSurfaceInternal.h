#pragma once

#include "FinareAuthoringSurface.h"

#include "FinareClassBinding.h"
#include "FinareEditorPaths.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace UE::Finare::AuthoringSurface::Private
{
	inline constexpr TCHAR LegacySchemaVersion[] = TEXT("unifiedscript.authoring-surface/v0.4");
	inline constexpr TCHAR SchemaVersion[] = TEXT("unifiedscript.authoring-surface/v0.5");

	bool IsSemanticId(const FString& Value);
	bool ReadRequiredString(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError);
	bool ReadRequiredId(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError);
	bool ReadOptionalId(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError);
	bool ReadOptionalString(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		FString& OutValue,
		FString& OutError);
	bool ReadDeclarationOwners(
		const TSharedPtr<FJsonObject>& Root,
		TArray<FFinareAuthoringDeclarationOwner>& OutOwners,
		FString& OutError);
	bool CompareRawProjectionWithoutField(
		const TSharedPtr<FJsonObject>& Left,
		const TSharedPtr<FJsonObject>& Right,
		const TCHAR* IgnoredField);
	bool ReadSpan(
		const TSharedPtr<FJsonObject>& Owner,
		FFinareAuthoringSpan& OutSpan,
		FString& OutError);
	bool ReadIdArray(
		const TSharedPtr<FJsonObject>& Object,
		const TCHAR* Field,
		TArray<FString>& OutIds,
		FString& OutError);
	bool JsonScalarToString(
		const TSharedPtr<FJsonValue>& Value,
		FString& OutValue,
		FString& OutError);
	bool ReadState(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringState& OutState,
		FString& OutError);
	bool ReadEdit(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringEdit& OutEdit,
		FString& OutError);
	bool ReadPort(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringPort& OutPort,
		FString& OutError);
	bool ReadEdge(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringEdge& OutEdge,
		FString& OutError);
	bool ReadAction(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringAction& OutAction,
		FString& OutError);
	bool ReadRegion(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringRegion& OutRegion,
		FString& OutError);
	bool ValidateFunction(
		const FFinareAuthoringFunction& Function,
		FString& OutError);
	bool ReadFunction(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringFunction& OutFunction,
		FString& OutError);
	bool ReadAsset(
		const TSharedPtr<FJsonObject>& Object,
		FFinareAuthoringAsset& OutAsset,
		FString& OutError);
}

namespace UE::Finare::AuthoringSurface::Editing::Private
{
	struct FSwitchSectionContext;
	TSharedRef<FJsonObject> LiteralExpression(
		const FString& ValueText,
		const FString& TypeId);
	TSharedRef<FJsonObject> LocalReference(
		const FFinareAuthoringParameter& Parameter);
	int32 FindTopLevelToken(const FString& Text, const FString& Token);
	bool HasWholeOuterParentheses(const FString& Text);
	FString FindBoundTypeId(
		const FFinareAuthoringFunction& Function,
		const FString& TypeName);

	class FSwitchPatternTextParser
	{
	public:
		FSwitchPatternTextParser(
			const FFinareAuthoringFunction& InFunction,
			FString InGoverningTypeId)
			: Function(InFunction), GoverningTypeId(MoveTemp(InGoverningTypeId))
		{
		}

		bool BuildLabel(
			const FString& Input,
			TSharedPtr<FJsonObject>& OutLabel,
			FString& OutError) const
		{
			FString Text = Input;
			Text.TrimStartAndEndInline();
			if (Text.StartsWith(TEXT("case "), ESearchCase::IgnoreCase))
			{
				Text.RightChopInline(5);
				Text.TrimStartAndEndInline();
			}
			if (Text.EndsWith(TEXT(":")))
			{
				Text.LeftChopInline(1);
				Text.TrimStartAndEndInline();
			}
			if (Text.IsEmpty())
			{
				OutError = TEXT("Enter a switch label such as 0, > 10, int value, var value, _, or default.");
				return false;
			}

			if (Text.Equals(TEXT("default"), ESearchCase::IgnoreCase))
			{
				OutLabel = MakeShared<FJsonObject>();
				OutLabel->SetStringField(TEXT("label"), TEXT("default"));
				return true;
			}

			FString PatternText = Text;
			FString GuardText;
			const int32 GuardIndex = FindTopLevelToken(PatternText, TEXT(" when "));
			if (GuardIndex != INDEX_NONE)
			{
				GuardText = PatternText.Mid(GuardIndex + 6);
				PatternText = PatternText.Left(GuardIndex);
				GuardText.TrimStartAndEndInline();
				PatternText.TrimStartAndEndInline();
			}

			TSharedPtr<FJsonObject> Pattern;
			if (!BuildPattern(PatternText, 0, Pattern, OutError))
			{
				return false;
			}
			TSharedPtr<FJsonObject> Guard;
			if (!GuardText.IsEmpty() && !BuildGuard(GuardText, Guard, OutError))
			{
				return false;
			}

			OutLabel = MakeShared<FJsonObject>();
			OutLabel->SetStringField(TEXT("label"), TEXT("pattern"));
			OutLabel->SetObjectField(TEXT("pattern"), Pattern.ToSharedRef());
			if (Guard.IsValid())
			{
				OutLabel->SetObjectField(TEXT("guard"), Guard.ToSharedRef());
			}
			else
			{
				OutLabel->SetField(TEXT("guard"), MakeShared<FJsonValueNull>());
			}
			return true;
		}

	private:
		bool BuildPattern(
			FString Text,
			int32 Depth,
			TSharedPtr<FJsonObject>& OutPattern,
			FString& OutError) const
		{
			Text.TrimStartAndEndInline();
			if (Text.IsEmpty() || Depth > 16)
			{
				OutError = Depth > 16
					           ? TEXT("A switch pattern cannot exceed 16 nested nodes.")
					           : TEXT("A switch pattern cannot be empty.");
				return false;
			}

			if (HasWholeOuterParentheses(Text))
			{
				TSharedPtr<FJsonObject> Inner;
				if (!BuildPattern(Text.Mid(1, Text.Len() - 2), Depth + 1, Inner, OutError))
				{
					return false;
				}
				OutPattern = MakeShared<FJsonObject>();
				OutPattern->SetStringField(TEXT("pattern"), TEXT("parenthesized"));
				OutPattern->SetObjectField(TEXT("inner"), Inner.ToSharedRef());
				return true;
			}

			for (const FString& Operator : {FString(TEXT(" or ")), FString(TEXT(" and "))})
			{
				const int32 OperatorIndex = FindTopLevelToken(Text, Operator);
				if (OperatorIndex != INDEX_NONE)
				{
					TSharedPtr<FJsonObject> Left;
					TSharedPtr<FJsonObject> Right;
					if (!BuildPattern(Text.Left(OperatorIndex), Depth + 1, Left, OutError) ||
						!BuildPattern(
							Text.Mid(OperatorIndex + Operator.Len()),
							Depth + 1,
							Right,
							OutError))
					{
						return false;
					}
					OutPattern = MakeShared<FJsonObject>();
					OutPattern->SetStringField(TEXT("pattern"), TEXT("logical"));
					FString TrimmedOperator = Operator;
					TrimmedOperator.TrimStartAndEndInline();
					OutPattern->SetStringField(TEXT("operator"), TrimmedOperator);
					OutPattern->SetObjectField(TEXT("left"), Left.ToSharedRef());
					OutPattern->SetObjectField(TEXT("right"), Right.ToSharedRef());
					return true;
				}
			}

			if (Text.StartsWith(TEXT("not "), ESearchCase::CaseSensitive))
			{
				TSharedPtr<FJsonObject> Operand;
				if (!BuildPattern(Text.Mid(4), Depth + 1, Operand, OutError))
				{
					return false;
				}
				OutPattern = MakeShared<FJsonObject>();
				OutPattern->SetStringField(TEXT("pattern"), TEXT("not"));
				OutPattern->SetObjectField(TEXT("operand"), Operand.ToSharedRef());
				return true;
			}

			for (const FString& Operator :
			     {FString(TEXT(">=")), FString(TEXT("<=")), FString(TEXT(">")), FString(TEXT("<"))})
			{
				if (Text.StartsWith(Operator))
				{
					FString ValueText = Text.Mid(Operator.Len());
					ValueText.TrimStartAndEndInline();
					if (ValueText.IsEmpty())
					{
						OutError = TEXT("A relational switch pattern requires a typed literal value.");
						return false;
					}
					OutPattern = MakeShared<FJsonObject>();
					OutPattern->SetStringField(TEXT("pattern"), TEXT("relational"));
					OutPattern->SetStringField(TEXT("operator"), Operator);
					OutPattern->SetObjectField(
						TEXT("value"),
						LiteralExpression(ValueText, GoverningTypeId));
					return true;
				}
			}

			if (Text == TEXT("_"))
			{
				OutPattern = MakeShared<FJsonObject>();
				OutPattern->SetStringField(TEXT("pattern"), TEXT("discard"));
				return true;
			}

			if (Text.StartsWith(TEXT("var "), ESearchCase::CaseSensitive))
			{
				FString Designation = Text.Mid(4);
				Designation.TrimStartAndEndInline();
				if (Designation.IsEmpty())
				{
					OutError = TEXT("A var pattern requires a variable name or underscore discard.");
					return false;
				}
				const bool bDiscard = Designation == TEXT("_");
				OutPattern = MakeShared<FJsonObject>();
				OutPattern->SetStringField(TEXT("pattern"), TEXT("var"));
				OutPattern->SetStringField(
					TEXT("variableName"),
					bDiscard ? FString() : Designation);
				OutPattern->SetBoolField(TEXT("isDiscard"), bDiscard);
				return true;
			}

			FString TypeName;
			FString Designation;
			if (Text.Split(TEXT(" "), &TypeName, &Designation))
			{
				TypeName.TrimStartAndEndInline();
				Designation.TrimStartAndEndInline();
				const FString TypeId = FindBoundTypeId(Function, TypeName);
				if (!TypeId.IsEmpty() && !Designation.IsEmpty())
				{
					const bool bDiscard = Designation == TEXT("_");
					OutPattern = MakeShared<FJsonObject>();
					OutPattern->SetStringField(TEXT("pattern"), TEXT("declaration"));
					OutPattern->SetStringField(TEXT("typeName"), TypeName);
					OutPattern->SetStringField(
						TEXT("variableName"),
						bDiscard ? FString() : Designation);
					OutPattern->SetBoolField(TEXT("isDiscard"), bDiscard);
					OutPattern->SetStringField(TEXT("expectedTypeId"), TypeId);
					return true;
				}
			}
			else
			{
				const FString TypeId = FindBoundTypeId(Function, Text);
				if (!TypeId.IsEmpty() && Text != TEXT("true") && Text != TEXT("false") &&
					Text != TEXT("null"))
				{
					OutPattern = MakeShared<FJsonObject>();
					OutPattern->SetStringField(TEXT("pattern"), TEXT("type"));
					OutPattern->SetStringField(TEXT("typeName"), Text);
					OutPattern->SetStringField(TEXT("expectedTypeId"), TypeId);
					return true;
				}
			}

			OutPattern = MakeShared<FJsonObject>();
			OutPattern->SetStringField(TEXT("pattern"), TEXT("constant"));
			OutPattern->SetObjectField(
				TEXT("value"),
				LiteralExpression(Text, GoverningTypeId));
			return true;
		}

		bool BuildGuard(
			FString Text,
			TSharedPtr<FJsonObject>& OutGuard,
			FString& OutError) const
		{
			Text.TrimStartAndEndInline();
			const FString BoolTypeId = FindBoundTypeId(Function, TEXT("bool"));
			if (BoolTypeId.IsEmpty())
			{
				OutError = TEXT("A guarded switch label requires a bound bool type.");
				return false;
			}
			if (Text == TEXT("true") || Text == TEXT("false"))
			{
				OutGuard = LiteralExpression(Text, BoolTypeId);
				return true;
			}
			const FFinareAuthoringParameter* Parameter =
				Function.Parameters.FindByPredicate([&Text, &BoolTypeId](
					const FFinareAuthoringParameter& Candidate)
					{
						return Candidate.Name == Text && Candidate.TypeId == BoolTypeId &&
							!Candidate.Id.IsEmpty();
					});
			if (Parameter == nullptr)
			{
				OutError = TEXT("A switch guard currently accepts true, false, or a bool function parameter.");
				return false;
			}
			OutGuard = LocalReference(*Parameter);
			return true;
		}

		const FFinareAuthoringFunction& Function;
		FString GoverningTypeId;
	};
	struct FSwitchSectionContext
	{
		const FFinareAuthoringRegion* Region = nullptr;
		FString SectionId;
		TArray<const FFinareAuthoringAction*> Labels;
		bool bHasDefault = false;
	};

	bool SerializeRoot(
		const TSharedRef<FJsonObject>& Root,
		FString& OutJson,
		FString& OutError,
		const TCHAR* Description);
	TSharedRef<FJsonObject> MakePatchRoot(
		const FFinareAuthoringSurfaceDocument& Document,
		const TSharedRef<FJsonObject>& Operation);
	TSharedRef<FJsonObject> MakeDeclarationPatchRoot(
		const FFinareAuthoringSurfaceDocument& Document,
		const TSharedRef<FJsonObject>& Operation);
	TSharedRef<FJsonObject> MakeClassBindingDeclarationPatchRoot(
		const FFinareAuthoringSurfaceDocument& Document,
		const TSharedRef<FJsonObject>& Operation);
	bool TryParseJsonValue(
		const FString& ValueText,
		TSharedPtr<FJsonValue>& OutValue,
		FString& OutError);
	TSharedRef<FJsonObject> MakeExposure(const FFinareAuthoringExposure& Exposure);
	bool MakeStateSpec(
		const FString& Name,
		const FString& TypeName,
		const FString& TypeKind,
		const FString& DefaultValueText,
		const FFinareAuthoringExposure& Exposure,
		TSharedPtr<FJsonObject>& OutSpec,
		FString& OutError);
	bool MakeStateExpected(
		const FFinareAuthoringState& State,
		TSharedPtr<FJsonObject>& OutExpected,
		FString& OutError);
	TSharedRef<FJsonObject> MakeFunctionParameters(
		const TArray<FFinareAuthoringParameter>& Parameters,
		bool bMetadataTypes);
	TSharedRef<FJsonObject> MakeFunctionSpec(
		const FString& Name,
		const FString& ReturnTypeName,
		bool bStatic,
		const TArray<FFinareAuthoringParameter>& Parameters);
	TSharedRef<FJsonObject> MakeFunctionExpected(
		const FFinareAuthoringFunction& Function);
	const FFinareAuthoringRegion* FindOwningBlock(
		const FFinareAuthoringFunction& Function,
		const FString& StatementId);
	FString ResolveStatementId(const FFinareAuthoringAction& Action);
	TArray<FString> GetStructuralStatementIds(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Block);
	void GetStructuralSiblingPreconditions(
		const TArray<FString>& StatementIds,
		const FString& StatementId,
		FString& OutPrevious,
		FString& OutNext);
	const FFinareAuthoringAction* FindContainingStatement(
		const FFinareAuthoringFunction& Function,
		const FString& NodeId);
	void GetSiblingPreconditions(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Block,
		const FString& StatementActionId,
		FString& OutPrevious,
		FString& OutNext);
	void SetOptionalId(
		const TSharedRef<FJsonObject>& Object,
		const TCHAR* Field,
		const FString& Value);
	bool GetInsertionGap(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Block,
		FString& OutPrevious,
		FString& OutNext);
	const FFinareAuthoringPort* FindTypePort(
		const FFinareAuthoringFunction& Function,
		const FString& DisplayName);
	bool ResolveSwitchSections(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& SwitchStatement,
		const FFinareAuthoringRegion*& OutSwitchRegion,
		TArray<FSwitchSectionContext>& OutSections,
		FString& OutError);
	bool ResolveSwitchSectionForLabel(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringAction& CaseLabel,
		const FFinareAuthoringAction*& OutSwitchStatement,
		TArray<FSwitchSectionContext>& OutSections,
		int32& OutSectionIndex,
		FString& OutError);
	TArray<TSharedPtr<FJsonValue>> JsonIds(
		const TArray<const FFinareAuthoringAction*>& Labels);
	const FFinareAuthoringRegion* FindNearestEnclosingRegion(
		const FFinareAuthoringFunction& Function,
		const FFinareAuthoringRegion& Start,
		const TArray<FString>& Kinds);
	bool IsSimpleCSharpIdentifier(const FString& Value);
	TSharedRef<FJsonObject> AuthoredDataInputExpression(
		const FString& ValueText,
		const FFinareAuthoringPort& Port);
}

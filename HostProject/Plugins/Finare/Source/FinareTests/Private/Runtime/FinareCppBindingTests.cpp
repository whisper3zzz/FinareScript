#include "Misc/AutomationTest.h"

#include "FinareCppBinding.h"
#include "FinareNativeObjectRegistry.h"
#include "FinareNativeObjectValues.h"

#include <atomic>
#include <string>
#include <vector>

#if WITH_AUTOMATION_TESTS

namespace UE::Finare::Tests::CppBinding
{
	struct FTestBaseWidget
	{
		int32 BaseTag = 10;
		virtual ~FTestBaseWidget() = default;
		int32 GetBaseTag() const { return BaseTag; }
	};

	struct FTestDerivedWidget : public FTestBaseWidget
	{
		int32 Value = 0;
		FString Label;
		std::string StdTag;
		FVector Position = FVector::ZeroVector;
		TArray<float> Samples;
		std::vector<int32> Indices;
		inline static std::atomic<int32> LiveCount{0};

		FTestDerivedWidget() { LiveCount.fetch_add(1, std::memory_order_relaxed); }
		FTestDerivedWidget(int32 InValue, FString InLabel)
			: Value(InValue), Label(MoveTemp(InLabel))
		{
			LiveCount.fetch_add(1, std::memory_order_relaxed);
		}
		~FTestDerivedWidget() override { LiveCount.fetch_sub(1, std::memory_order_relaxed); }

		int32 Add(int32 Delta) { Value += Delta; return Value; }
		int32 Add(int32 A, int32 B) const { return Value + A + B; }
		FString FormatLabel(const FString& Prefix) const { return Prefix + TEXT(":") + Label; }
		int32 ReadBaseTagFrom(const FTestBaseWidget* Other) const { return Other != nullptr ? Other->BaseTag : -1; }
		FTestDerivedWidget* SpawnChild(int32 ChildValue) const
		{
			return new FTestDerivedWidget(ChildValue, TEXT("child"));
		}
		FTestDerivedWidget* BorrowSelf() { return this; }
		static int32 StaticMul(int32 A, int32 B) { return A * B; }
	};
}

FINARE_DECLARE_CPP_TYPE(UE::Finare::Tests::CppBinding::FTestBaseWidget, "/Cpp/Tests/BaseWidget");
FINARE_DECLARE_CPP_TYPE(UE::Finare::Tests::CppBinding::FTestDerivedWidget, "/Cpp/Tests/DerivedWidget");

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareCppBindingTest,
	"Finare.Unit.Runtime.CppBinding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareCppBindingTest::RunTest(const FString& Parameters)
{
	using namespace UE::Finare::CppBinding;
	using namespace UE::Finare::Tests::CppBinding;
	namespace Values = UE::Finare::NativeObjectValues;

	FTestDerivedWidget::LiveCount.store(0, std::memory_order_relaxed);

	const FFinareNativeObjectLibrary BaseLib =
		UE::Finare::DefineCppClass<FTestBaseWidget, "/Cpp/Tests/BaseWidget">()
			.Property<&FTestBaseWidget::BaseTag>("BaseTag")
			.Method<&FTestBaseWidget::GetBaseTag>("GetBaseTag")
			.Build();

	const FFinareNativeObjectLibrary DerivedLib =
		UE::Finare::DefineCppClass<FTestDerivedWidget, "/Cpp/Tests/DerivedWidget">()
			.BaseClass<FTestBaseWidget>()
			.Constructor<>()
			.Constructor<int32, FString>("#ctor_vl")
			.Property<&FTestDerivedWidget::Value>("Value")
			.Property<&FTestDerivedWidget::Label>("Label")
			.Property<&FTestDerivedWidget::StdTag>("StdTag")
			.Property<&FTestDerivedWidget::Position>("Position")
			.MemoryProperty<&FTestDerivedWidget::Samples>("Samples", true)
			.MemoryProperty<&FTestDerivedWidget::Indices>("Indices", true)
			.Method<static_cast<int32 (FTestDerivedWidget::*)(int32)>(&FTestDerivedWidget::Add)>("Add")
			.Method<static_cast<int32 (FTestDerivedWidget::*)(int32, int32) const>(&FTestDerivedWidget::Add)>("Add2")
			.Method<&FTestDerivedWidget::FormatLabel>("FormatLabel")
			.Method<&FTestDerivedWidget::ReadBaseTagFrom>("ReadBaseTagFrom")
			.OwnedMethod<&FTestDerivedWidget::SpawnChild>("SpawnChild")
			.BorrowedMethod<&FTestDerivedWidget::BorrowSelf>("BorrowSelf")
			.StaticMethod<&FTestDerivedWidget::StaticMul>("StaticMul")
			.Build();

	FFinareNativeObjectRegistry Registry;
	uint64 Scope = 0;
	TestEqual(TEXT("OpenScope"), Registry.OpenScope(Scope), EFinareNativeObjectStatus::Success);

	const uint64 DerivedId = HashPath("/Cpp/Tests/DerivedWidget");
	const uint64 BaseId = HashPath("/Cpp/Tests/BaseWidget");

	// 1. Text constructor
	FFinareNativeValue OutVal{};
	FFinareNativeObjectHandle Obj{};
	{
		TArray<uint8> TextInput;
		FFinareNativeValue LabelArg{};
		TestTrue(TEXT("WriteText ctor arg"), Values::WriteText(FString(TEXT("alpha")), TextInput, LabelArg));
		const FFinareNativeValue CtorArgs[] = { Values::Write<int32>(5), LabelArg };
		uint64 Token = 0;
		uint32 Required = 0;
		TestEqual(TEXT("BeginText ctor"),
			Registry.BeginText(Scope, {}, HashMemberPath("/Cpp/Tests/DerivedWidget", "#ctor_vl"), CtorArgs, TextInput, Token, Required),
			EFinareNativeObjectStatus::Success);
		TArray<uint8> TextOut;
		TextOut.SetNumUninitialized(Required);
		TestEqual(TEXT("ReadText ctor"),
			Registry.ReadText(Scope, Token, TextOut.GetData(), Required, Required, OutVal, Obj),
			EFinareNativeObjectStatus::Success);
		TestTrue(TEXT("Constructed handle non-zero"), Obj.Value != 0);
		TestEqual(TEXT("LiveCount after ctor"), FTestDerivedWidget::LiveCount.load(), 1);
	}

	// 2. Fixed property get/set + overloaded methods
	{
		const FFinareNativeValue SetVal[] = { Values::Write<int32>(20) };
		FFinareNativeObjectHandle Unused{};
		TestEqual(TEXT("Set Value"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Value#set"), SetVal, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("Get Value"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Value#get"), {}, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		int32 ReadV = 0;
		TestTrue(TEXT("Decode Value"), Values::Read(OutVal, ReadV));
		TestEqual(TEXT("Value == 20"), ReadV, 20);

		const FFinareNativeValue AddArgs[] = { Values::Write<int32>(7) };
		TestEqual(TEXT("Add(7)"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Add"), AddArgs, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		TestTrue(TEXT("Decode Add"), Values::Read(OutVal, ReadV));
		TestEqual(TEXT("Add == 27"), ReadV, 27);

		const FFinareNativeValue Add2Args[] = { Values::Write<int32>(3), Values::Write<int32>(4) };
		TestEqual(TEXT("Add2(3,4)"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Add2"), Add2Args, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		TestTrue(TEXT("Decode Add2"), Values::Read(OutVal, ReadV));
		TestEqual(TEXT("Add2 == 34"), ReadV, 34);

		// Vector property
		const FFinareNativeValue VecArgs[] = { Values::Write<FVector>(FVector(1.0, 2.0, 3.0)) };
		TestEqual(TEXT("Set Position"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Position#set"), VecArgs, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("Get Position"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Position#get"), {}, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		FVector ReadPos = FVector::ZeroVector;
		TestTrue(TEXT("Decode Position"), Values::Read(OutVal, ReadPos));
		TestEqual(TEXT("Position.Z"), ReadPos.Z, 3.0);
	}

	// 3. Base-class cast & ReadBaseTagFrom
	{
		FFinareNativeValue BaseArg{};
		BaseArg.Kind = EFinareNativeValueKind::NativeObject;
		BaseArg.TypeId = BaseId;
		BaseArg.Payload0 = Obj.Value;
		FFinareNativeObjectHandle Unused{};
		TestEqual(TEXT("ReadBaseTagFrom derived as base"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "ReadBaseTagFrom"),
				TConstArrayView<FFinareNativeValue>(&BaseArg, 1), OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		int32 Tag = 0;
		TestTrue(TEXT("Decode Tag"), Values::Read(OutVal, Tag));
		TestEqual(TEXT("BaseTag == 10"), Tag, 10);
	}

	// 4. Text method & std::string property
	{
		TArray<uint8> TextInput;
		FFinareNativeValue PrefixArg{};
		TestTrue(TEXT("WriteText prefix"), Values::WriteText(FString(TEXT("tag")), TextInput, PrefixArg));
		uint64 Token = 0;
		uint32 Required = 0;
		FFinareNativeObjectHandle Unused{};
		TestEqual(TEXT("BeginText FormatLabel"),
			Registry.BeginText(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "FormatLabel"),
				TConstArrayView<FFinareNativeValue>(&PrefixArg, 1), TextInput, Token, Required),
			EFinareNativeObjectStatus::Success);
		TArray<uint8> TextOut;
		TextOut.SetNumUninitialized(Required);
		TestEqual(TEXT("ReadText FormatLabel"),
			Registry.ReadText(Scope, Token, TextOut.GetData(), Required, Required, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		FString Formatted;
		TestEqual(TEXT("Decode FormatLabel"), Values::ReadText(TextOut, OutVal, Formatted), EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("Formatted == tag:alpha"), Formatted, FString(TEXT("tag:alpha")));
	}

	// 5. Owned & Borrowed children + static method + memory borrow
	{
		const FFinareNativeValue ChildArgs[] = { Values::Write<int32>(88) };
		FFinareNativeObjectHandle Child{};
		TestEqual(TEXT("SpawnChild"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "SpawnChild"), ChildArgs, OutVal, Child),
			EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("LiveCount == 2"), FTestDerivedWidget::LiveCount.load(), 2);

		FFinareNativeObjectHandle Borrowed{};
		TestEqual(TEXT("BorrowSelf"),
			Registry.Invoke(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "BorrowSelf"), {}, OutVal, Borrowed),
			EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("LiveCount still 2"), FTestDerivedWidget::LiveCount.load(), 2);

		const FFinareNativeValue StaticArgs[] = { Values::Write<int32>(6), Values::Write<int32>(7) };
		FFinareNativeObjectHandle Unused{};
		TestEqual(TEXT("StaticMul"),
			Registry.Invoke(Scope, {}, HashMemberPath("/Cpp/Tests/DerivedWidget", "StaticMul"), StaticArgs, OutVal, Unused),
			EFinareNativeObjectStatus::Success);
		int32 Mul = 0;
		TestTrue(TEXT("Decode StaticMul"), Values::Read(OutVal, Mul));
		TestEqual(TEXT("StaticMul == 42"), Mul, 42);

		void* RawSelf = nullptr;
		TestEqual(TEXT("Resolve self"), Registry.Resolve(Scope, Obj, DerivedId, RawSelf), EFinareNativeObjectStatus::Success);
		auto* Self = static_cast<FTestDerivedWidget*>(RawSelf);
		Self->Samples = { 1.5f, 2.5f };
		Self->Indices = { 10, 20, 30 };

		float SumF = 0.0f;
		TestEqual(TEXT("BorrowMemory TArray<float>"),
			Registry.BorrowMemory(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Samples#memory"),
				MemoryKindFloat32, sizeof(float), false,
				[](void* UserData, void* Data, int32 Count)
				{
					auto* Out = static_cast<float*>(UserData);
					const auto* Ptr = static_cast<const float*>(Data);
					for (int32 i = 0; i < Count; ++i) *Out += Ptr[i];
				}, &SumF),
			EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("Samples sum == 4.0"), SumF, 4.0f);

		int32 SumI = 0;
		TestEqual(TEXT("BorrowMemory std::vector<int32>"),
			Registry.BorrowMemory(Scope, Obj, HashMemberPath("/Cpp/Tests/DerivedWidget", "Indices#memory"),
				MemoryKindInt32, sizeof(int32), false,
				[](void* UserData, void* Data, int32 Count)
				{
					auto* Out = static_cast<int32*>(UserData);
					const auto* Ptr = static_cast<const int32*>(Data);
					for (int32 i = 0; i < Count; ++i) *Out += Ptr[i];
				}, &SumI),
			EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("Indices sum == 60"), SumI, 60);
	}

	// 6. CloseScope destroys all owned objects and zero leaks remain
	TestEqual(TEXT("CloseScope"), Registry.CloseScope(Scope), EFinareNativeObjectStatus::Success);
	TestEqual(TEXT("LiveCount == 0 after CloseScope"), FTestDerivedWidget::LiveCount.load(), 0);
	return true;
}

#endif

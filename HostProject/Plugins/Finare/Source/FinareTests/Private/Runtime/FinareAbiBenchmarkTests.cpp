#include "Misc/AutomationTest.h"

#include "Containers/StringConv.h"
#include "FinareCoreClrHost.h"
#include "FinareCppBinding.h"
#include "FinareGeneratedThunkRegistry.h"
#include "FinareHostApi.h"
#include "FinareInvocationBridge.h"
#include "FinareNativeTransport.h"
#include "FinareObjectRegistry.h"
#include "Fixtures/FinareTestObjects.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

#include <algorithm>
#include <array>

#if WITH_AUTOMATION_TESTS

namespace UE::Finare::Tests::Benchmark::Private
{
	double ComputeMedian(std::array<double, 5>& Samples)
	{
		std::sort(Samples.begin(), Samples.end());
		return Samples[Samples.size() / 2];
	}

	struct FBenchCppCounter
	{
		int32 Base = 0;
		int32 Add(int32 A, int32 B) const { return Base + A + B; }
	};

	const uint64 GDirectAddMemberId = FinareMemberId("/Script/FinareTests.FinareTestObject:Add");
	const uint64 GDirectEchoMemberId = FinareMemberId("/Script/FinareTests.FinareTestObject:Echo");

	bool DirectDescribeReadResult(uint64, EFinareValueKind&, uint64&) { return false; }
	bool DirectDescribeInvokeResultCount(uint64 MemberId, uint32& OutCount)
	{
		if (MemberId == GDirectAddMemberId || MemberId == GDirectEchoMemberId)
		{
			OutCount = 1;
			return true;
		}
		return false;
	}
	bool DirectDescribeInvokeResult(uint64 MemberId, uint32 Index, EFinareValueKind& OutKind, uint64& OutTypeId)
	{
		if (Index != 0) return false;
		if (MemberId == GDirectAddMemberId) { OutKind = EFinareValueKind::Int32; OutTypeId = 0; return true; }
		if (MemberId == GDirectEchoMemberId) { OutKind = EFinareValueKind::String; OutTypeId = 0; return true; }
		return false;
	}
	bool DirectDummyRead(UObject*, FFinareObjectRegistry&, uint64, FFinareValue&, FFinareInvocationResult&) { return false; }
	bool DirectDummyWrite(UObject*, FFinareObjectRegistry&, uint64, const FFinareValue&, FFinareInvocationResult&) { return false; }
	bool DirectDummyInvoke(UObject*, FFinareObjectRegistry&, uint64, TConstArrayView<FFinareValue>, FFinareValue&, TArray<FFinareValue>&, FFinareInvocationResult&) { return false; }

	bool DirectInvokeThunk(
		UObject* Target,
		FFinareObjectRegistry&,
		uint64 MemberId,
		FFinareNativeCallFrame& Frame,
		uint32 EntryByteCount,
		bool& bOutHandled,
		bool& bOutBufferTooSmall,
		FFinareValue& OutOverflowReturnValue,
		FFinareInvocationResult& OutResult)
	{
		bOutHandled = false;
		bOutBufferTooSmall = false;
		UFinareTestObject* Typed = Cast<UFinareTestObject>(Target);
		if (Typed == nullptr) return false;
		if (MemberId == GDirectAddMemberId)
		{
			const int32 A = static_cast<int32>(static_cast<int64>(Frame.Arguments[0].Payload0));
			const int32 B = static_cast<int32>(static_cast<int64>(Frame.Arguments[1].Payload0));
			Frame.Results[0] = {};
			Frame.Results[0].Kind = EFinareNativeValueKind::Int32;
			Frame.Results[0].Payload0 = static_cast<uint64>(static_cast<int64>(Typed->Add(A, B)));
			Frame.ResultCount = 1;
			Frame.ByteCount = EntryByteCount;
			OutResult.Error = EFinareInvocationError::None;
			OutResult.HandleError = EFinareObjectHandleError::None;
			bOutHandled = true;
			return true;
		}
		if (MemberId == GDirectEchoMemberId)
		{
			const FFinareNativeValue& Arg = Frame.Arguments[0];
			const FUTF8ToTCHAR Conv(reinterpret_cast<const UTF8CHAR*>(Frame.ByteBuffer + Arg.Payload0), static_cast<int32>(Arg.Payload1));
			const FString Ret = Typed->Echo(FString(Conv.Length(), Conv.Get()));
			const FTCHARToUTF8 Utf8(*Ret);
			const uint32 Len = static_cast<uint32>(Utf8.Length());
			if (EntryByteCount > Frame.ByteCapacity || Len > Frame.ByteCapacity - EntryByteCount)
			{
				OutOverflowReturnValue = FFinareValue::FromString(Ret);
				bOutBufferTooSmall = true;
				bOutHandled = true;
				return true;
			}
			FMemory::Memcpy(Frame.ByteBuffer + EntryByteCount, Utf8.Get(), Len);
			Frame.Results[0] = {};
			Frame.Results[0].Kind = EFinareNativeValueKind::String;
			Frame.Results[0].Flags = EFinareNativeValueFlags::ArenaBacked;
			Frame.Results[0].Payload0 = EntryByteCount;
			Frame.Results[0].Payload1 = Len;
			Frame.ResultCount = 1;
			Frame.ByteCount = EntryByteCount + Len;
			OutResult.Error = EFinareInvocationError::None;
			OutResult.HandleError = EFinareObjectHandleError::None;
			bOutHandled = true;
			return true;
		}
		return false;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareAbiBenchmarkTest,
	"Finare.Benchmark.Abi.DispatchAndManagedEntry",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareAbiBenchmarkTest::RunTest(const FString& Parameters)
{
	const FFinareHostApi* HostApi = Finare_GetHostApi();
	TestNotNull(TEXT("Finare_GetHostApi non-null"), HostApi);
	if (HostApi == nullptr || HostApi->Dispatch == nullptr)
	{
		return false;
	}

	FFinareCoreClrHost& CoreClr = FFinareCoreClrHost::Get();
	if (!CoreClr.Initialize())
	{
		AddError(FString::Printf(TEXT("CoreCLR init failed: %s"), *CoreClr.GetLastError()));
		return false;
	}

	UFinareTestObject* TestObj = NewObject<UFinareTestObject>(GetTransientPackage());
	TestNotNull(TEXT("Created UFinareTestObject"), TestObj);
	if (TestObj == nullptr)
	{
		return false;
	}

	FFinareObjectRegistry Registry(*TestObj);
	FFinareInvocationBridge Bridge(Registry);
	FFinareNativeBridgeContext* Context = new FFinareNativeBridgeContext(Bridge);
	ON_SCOPE_EXIT
	{
		Context->Detach();
		Context->Release();
	};

	FFinareObjectHandleResult HandleResult;
	const FFinareObjectHandle Target = Registry.RegisterObject(TestObj, HandleResult);
	TestTrue(TEXT("Registered UFinareTestObject"), HandleResult.IsSuccess());

	constexpr uint64 BenchWorldId = 0x46494E42454E4348ull;
	FString Error;
	if (!CoreClr.CreateManagedWorld(BenchWorldId, Context, HostApi, Error))
	{
		AddError(Error);
		return false;
	}
	ON_SCOPE_EXIT
	{
		FString DestroyError;
		CoreClr.DestroyManagedWorld(BenchWorldId, DestroyError);
	};

	constexpr int32 WarmupIterations = 4096;
	constexpr int32 SampleIterations = 100000;
	constexpr int32 SampleCount = 5;

	static constexpr ANSICHAR CounterPathAnsi[] = "/Script/FinareTests.FinareTestObject:Counter";
	static constexpr ANSICHAR AddPathAnsi[] = "/Script/FinareTests.FinareTestObject:Add";
	const int32 CounterPathLen = static_cast<int32>(UE_ARRAY_COUNT(CounterPathAnsi) - 1);
	const int32 AddPathLen = static_cast<int32>(UE_ARRAY_COUNT(AddPathAnsi) - 1);
	const uint64 CounterMemberId = FinareMemberId(CounterPathAnsi);
	const uint64 AddMemberId = FinareMemberId(AddPathAnsi);

	auto RunReadProp = [&]() -> bool
	{
		FFinareNativeValue ResultCell{};
		FFinareNativeCallFrame Frame{};
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 1;
		HostApi->Dispatch->ReadPropertyByPath(
			Context,
			Target.Value,
			reinterpret_cast<const uint8*>(CounterPathAnsi),
			CounterPathLen,
			&Frame);
		return Frame.Status == EFinareNativeCallStatus::Success && ResultCell.Kind == EFinareNativeValueKind::Int32;
	};

	auto RunWriteProp = [&](int32 Value) -> bool
	{
		FFinareNativeValue Arg{};
		Arg.Kind = EFinareNativeValueKind::Int32;
		Arg.Payload0 = static_cast<uint64>(static_cast<int64>(Value));
		FFinareNativeCallFrame Frame{};
		Frame.Arguments = &Arg;
		Frame.ArgumentCount = 1;
		HostApi->Dispatch->WritePropertyByPath(
			Context,
			Target.Value,
			reinterpret_cast<const uint8*>(CounterPathAnsi),
			CounterPathLen,
			&Frame);
		return Frame.Status == EFinareNativeCallStatus::Success;
	};

	auto RunInvokeAdd = [&](int32 A, int32 B) -> bool
	{
		FFinareNativeValue Args[2]{};
		Args[0].Kind = EFinareNativeValueKind::Int32;
		Args[0].Payload0 = static_cast<uint64>(static_cast<int64>(A));
		Args[1].Kind = EFinareNativeValueKind::Int32;
		Args[1].Payload0 = static_cast<uint64>(static_cast<int64>(B));
		FFinareNativeValue ResultCell{};
		FFinareNativeCallFrame Frame{};
		Frame.Arguments = Args;
		Frame.ArgumentCount = 2;
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 1;
		HostApi->Dispatch->InvokeByPath(
			Context,
			Target.Value,
			reinterpret_cast<const uint8*>(AddPathAnsi),
			AddPathLen,
			&Frame);
		return Frame.Status == EFinareNativeCallStatus::Success &&
			static_cast<int32>(ResultCell.Payload0) == (A + B);
	};

	auto RunReadPropById = [&]() -> bool
	{
		FFinareNativeValue ResultCell{};
		ResultCell.Kind = EFinareNativeValueKind::Int32;
		FFinareNativeCallFrame Frame{};
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 1;
		HostApi->Dispatch->ReadPropertyById(Context, Target.Value, CounterMemberId, &Frame);
		return Frame.Status == EFinareNativeCallStatus::Success && ResultCell.Kind == EFinareNativeValueKind::Int32;
	};

	auto RunWritePropById = [&](int32 Value) -> bool
	{
		FFinareNativeValue Arg{};
		Arg.Kind = EFinareNativeValueKind::Int32;
		Arg.Payload0 = static_cast<uint64>(static_cast<int64>(Value));
		FFinareNativeCallFrame Frame{};
		Frame.Arguments = &Arg;
		Frame.ArgumentCount = 1;
		HostApi->Dispatch->WritePropertyById(Context, Target.Value, CounterMemberId, &Frame);
		return Frame.Status == EFinareNativeCallStatus::Success;
	};

	auto RunInvokeAddById = [&](int32 A, int32 B) -> bool
	{
		FFinareNativeValue Args[2]{};
		Args[0].Kind = EFinareNativeValueKind::Int32;
		Args[0].Payload0 = static_cast<uint64>(static_cast<int64>(A));
		Args[1].Kind = EFinareNativeValueKind::Int32;
		Args[1].Payload0 = static_cast<uint64>(static_cast<int64>(B));
		FFinareNativeValue ResultCell{};
		ResultCell.Kind = EFinareNativeValueKind::Int32;
		FFinareNativeCallFrame Frame{};
		Frame.Arguments = Args;
		Frame.ArgumentCount = 2;
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 1;
		HostApi->Dispatch->InvokeById(Context, Target.Value, AddMemberId, &Frame);
		return Frame.Status == EFinareNativeCallStatus::Success &&
			static_cast<int32>(ResultCell.Payload0) == (A + B);
	};

	auto RunManagedEntry = [&]() -> bool
	{
		return CoreClr.GetManagedScriptCount(BenchWorldId) == 0;
	};

	// Warmup
	for (int32 i = 0; i < WarmupIterations; ++i)
	{
		if (!RunWriteProp(i) || !RunReadProp() || !RunInvokeAdd(i, 3) ||
			!RunWritePropById(i) || !RunReadPropById() || !RunInvokeAddById(i, 3) ||
			!RunManagedEntry())
		{
			AddError(TEXT("Warmup iteration failed."));
			return false;
		}
	}

	std::array<double, SampleCount> ReadSamples{};
	std::array<double, SampleCount> WriteSamples{};
	std::array<double, SampleCount> InvokeSamples{};
	std::array<double, SampleCount> ReadByIdSamples{};
	std::array<double, SampleCount> WriteByIdSamples{};
	std::array<double, SampleCount> InvokeByIdSamples{};
	std::array<double, SampleCount> ManagedEntrySamples{};

	for (int32 s = 0; s < SampleCount; ++s)
	{
		{
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < SampleIterations; ++i)
			{
				if (!RunReadProp()) { AddError(TEXT("ReadPropertyByPath failed.")); return false; }
			}
			ReadSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
		}
		{
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < SampleIterations; ++i)
			{
				if (!RunWriteProp(i)) { AddError(TEXT("WritePropertyByPath failed.")); return false; }
			}
			WriteSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
		}
		{
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < SampleIterations; ++i)
			{
				if (!RunInvokeAdd(i, 3)) { AddError(TEXT("InvokeByPath(Add) failed.")); return false; }
			}
			InvokeSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
		}
		{
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < SampleIterations; ++i)
			{
				if (!RunReadPropById()) { AddError(TEXT("ReadPropertyById failed.")); return false; }
			}
			ReadByIdSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
		}
		{
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < SampleIterations; ++i)
			{
				if (!RunWritePropById(i)) { AddError(TEXT("WritePropertyById failed.")); return false; }
			}
			WriteByIdSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
		}
		{
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < SampleIterations; ++i)
			{
				if (!RunInvokeAddById(i, 3)) { AddError(TEXT("InvokeById(Add) failed.")); return false; }
			}
			InvokeByIdSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
		}
		{
			const double T0 = FPlatformTime::Seconds();
			for (int32 i = 0; i < SampleIterations; ++i)
			{
				if (!RunManagedEntry()) { AddError(TEXT("GetManagedScriptCount failed.")); return false; }
			}
			ManagedEntrySamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
		}
	}

	TestEqual(TEXT("Counter reflects last WritePropertyById"), TestObj->Counter, SampleIterations - 1);

	const double ReadMedian = UE::Finare::Tests::Benchmark::Private::ComputeMedian(ReadSamples);
	const double WriteMedian = UE::Finare::Tests::Benchmark::Private::ComputeMedian(WriteSamples);
	const double InvokeMedian = UE::Finare::Tests::Benchmark::Private::ComputeMedian(InvokeSamples);
	const double ReadByIdMedian = UE::Finare::Tests::Benchmark::Private::ComputeMedian(ReadByIdSamples);
	const double WriteByIdMedian = UE::Finare::Tests::Benchmark::Private::ComputeMedian(WriteByIdSamples);
	const double InvokeByIdMedian = UE::Finare::Tests::Benchmark::Private::ComputeMedian(InvokeByIdSamples);
	const double ManagedEntryMedian = UE::Finare::Tests::Benchmark::Private::ComputeMedian(ManagedEntrySamples);

	const FString Summary = FString::Printf(
		TEXT("FINARE_ABI_BENCH readPropNs=%.2f writePropNs=%.2f invokeAddNs=%.2f readPropByIdNs=%.2f writePropByIdNs=%.2f invokeAddByIdNs=%.2f managedEntryNs=%.2f samples=%d iters=%d"),
		ReadMedian,
		WriteMedian,
		InvokeMedian,
		ReadByIdMedian,
		WriteByIdMedian,
		InvokeByIdMedian,
		ManagedEntryMedian,
		SampleCount,
		SampleIterations);
	UE_LOG(LogTemp, Display, TEXT("%s"), *Summary);
	AddInfo(Summary);

	// Direct Generated C++ Thunk (bypasses both ProcessEvent and UFunction::Invoke) + DefineCppClass + DirectScalarProperties bench
	{
		using namespace UE::Finare::Tests::Benchmark::Private;
		auto RunScalarFastRead = [&]() -> bool
		{
			FFinareNativeValue Out{};
			return HostApi->Dispatch->TryReadScalarPropertyById(Context, Target.Value, CounterMemberId, &Out) == 1 &&
				Out.Kind == EFinareNativeValueKind::Int32;
		};
		auto RunScalarFastWrite = [&](int32 Value) -> bool
		{
			FFinareNativeValue Val{};
			Val.Kind = EFinareNativeValueKind::Int32;
			Val.Payload0 = static_cast<uint64>(static_cast<int64>(Value));
			return HostApi->Dispatch->TryWriteScalarPropertyById(Context, Target.Value, CounterMemberId, &Val) == 1;
		};
		for (int32 i = 0; i < WarmupIterations; ++i)
		{
			if (!RunScalarFastWrite(i) || !RunScalarFastRead())
			{
				AddError(TEXT("Direct scalar warmup failed."));
				return false;
			}
		}
		std::array<double, SampleCount> ScalarFastReadSamples{};
		std::array<double, SampleCount> ScalarFastWriteSamples{};
		for (int32 s = 0; s < SampleCount; ++s)
		{
			{
				const double T0 = FPlatformTime::Seconds();
				for (int32 i = 0; i < SampleIterations; ++i) { if (!RunScalarFastRead()) return false; }
				ScalarFastReadSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
			}
			{
				const double T0 = FPlatformTime::Seconds();
				for (int32 i = 0; i < SampleIterations; ++i) { if (!RunScalarFastWrite(i)) return false; }
				ScalarFastWriteSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
			}
		}

		FFinareGeneratedThunkTable DirectTable;
		DirectTable.DescribeReadResult = &DirectDescribeReadResult;
		DirectTable.DescribeInvokeResultCount = &DirectDescribeInvokeResultCount;
		DirectTable.DescribeInvokeResult = &DirectDescribeInvokeResult;
		DirectTable.ReadProperty = &DirectDummyRead;
		DirectTable.WriteProperty = &DirectDummyWrite;
		DirectTable.Invoke = &DirectDummyInvoke;
		DirectTable.InvokeDirect = &DirectInvokeThunk;
		const FName BenchOwner(TEXT("FinareBenchDirectThunk"));
		TestTrue(TEXT("Register direct thunk table"), FFinareGeneratedThunkRegistry::RegisterTable(BenchOwner, DirectTable));
		ON_SCOPE_EXIT { FFinareGeneratedThunkRegistry::UnregisterTable(BenchOwner); };

		auto RunDirectEcho = [&]() -> bool
		{
			uint8 Arena[256] = { 'h', 'i' };
			FFinareNativeValue Arg{};
			Arg.Kind = EFinareNativeValueKind::String;
			Arg.Flags = EFinareNativeValueFlags::ArenaBacked;
			Arg.Payload0 = 0;
			Arg.Payload1 = 2;
			FFinareNativeValue Res{};
			Res.Kind = EFinareNativeValueKind::String;
			Res.Flags = EFinareNativeValueFlags::ArenaBacked;
			FFinareNativeCallFrame Frame{};
			Frame.Arguments = &Arg;
			Frame.ArgumentCount = 1;
			Frame.Results = &Res;
			Frame.ResultCapacity = 1;
			Frame.ResultCount = 1;
			Frame.ByteBuffer = Arena;
			Frame.ByteCapacity = sizeof(Arena);
			Frame.ByteCount = 2;
			HostApi->Dispatch->InvokeById(Context, Target.Value, GDirectEchoMemberId, &Frame);
			return Frame.Status == EFinareNativeCallStatus::Success && Res.Payload1 == 7;
		};

		const FFinareNativeObjectLibrary CppLib =
			UE::Finare::DefineCppClass<FBenchCppCounter, "/Cpp/Bench/Counter">()
				.Constructor<>()
				.Method<&FBenchCppCounter::Add>("Add")
				.Build();
		FFinareNativeObjectRegistry NativeReg;
		uint64 NativeScope = 0;
		TestEqual(TEXT("Open bench scope"), NativeReg.OpenScope(NativeScope), EFinareNativeObjectStatus::Success);
		ON_SCOPE_EXIT { NativeReg.CloseScope(NativeScope); };
		FFinareNativeValue UnusedOut{};
		FFinareNativeObjectHandle CppObj{};
		const uint64 CtorId = UE::Finare::CppBinding::HashMemberPath("/Cpp/Bench/Counter", "#ctor");
		const uint64 AddCppId = UE::Finare::CppBinding::HashMemberPath("/Cpp/Bench/Counter", "Add");
		TestEqual(TEXT("Construct FBenchCppCounter"), NativeReg.Invoke(NativeScope, {}, CtorId, {}, UnusedOut, CppObj), EFinareNativeObjectStatus::Success);
		auto RunCppAdd = [&](int32 A, int32 B) -> bool
		{
			const FFinareNativeValue Args[2] = {
				UE::Finare::NativeObjectValues::Write<int32>(A),
				UE::Finare::NativeObjectValues::Write<int32>(B)
			};
			FFinareNativeValue Out{};
			FFinareNativeObjectHandle H{};
			return NativeReg.Invoke(NativeScope, CppObj, AddCppId, Args, Out, H) == EFinareNativeObjectStatus::Success &&
				static_cast<int32>(Out.Payload0) == (A + B);
		};

		for (int32 i = 0; i < WarmupIterations; ++i)
		{
			if (!RunInvokeAddById(i, 3) || !RunDirectEcho() || !RunCppAdd(i, 3))
			{
				AddError(TEXT("Direct/Cpp warmup failed."));
				return false;
			}
		}
		std::array<double, SampleCount> DirectAddSamples{};
		std::array<double, SampleCount> DirectEchoSamples{};
		std::array<double, SampleCount> CppAddSamples{};
		for (int32 s = 0; s < SampleCount; ++s)
		{
			{
				const double T0 = FPlatformTime::Seconds();
				for (int32 i = 0; i < SampleIterations; ++i) { if (!RunInvokeAddById(i, 3)) return false; }
				DirectAddSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
			}
			{
				const double T0 = FPlatformTime::Seconds();
				for (int32 i = 0; i < SampleIterations; ++i) { if (!RunDirectEcho()) return false; }
				DirectEchoSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
			}
			{
				const double T0 = FPlatformTime::Seconds();
				for (int32 i = 0; i < SampleIterations; ++i) { if (!RunCppAdd(i, 3)) return false; }
				CppAddSamples[s] = (FPlatformTime::Seconds() - T0) * 1e9 / SampleIterations;
			}
		}
		const FString DirectSummary = FString::Printf(
			TEXT("FINARE_DIRECT_BENCH directThunkAddNs=%.2f directThunkEchoNs=%.2f cppBindingAddNs=%.2f scalarFastReadNs=%.2f scalarFastWriteNs=%.2f"),
			ComputeMedian(DirectAddSamples),
			ComputeMedian(DirectEchoSamples),
			ComputeMedian(CppAddSamples),
			ComputeMedian(ScalarFastReadSamples),
			ComputeMedian(ScalarFastWriteSamples));
		UE_LOG(LogTemp, Display, TEXT("%s"), *DirectSummary);
		AddInfo(DirectSummary);
	}
	return true;
}

#endif

#include "Misc/AutomationTest.h"

#include "Containers/StringConv.h"
#include "FinareCoreClrHost.h"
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
	return true;
}

#endif

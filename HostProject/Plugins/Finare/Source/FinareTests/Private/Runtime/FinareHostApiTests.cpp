#include "Misc/AutomationTest.h"

#include "Containers/StringConv.h"
#include "Fixtures/FinareTestObjects.h"
#include "FinareGeneratedThunkRegistry.h"
#include "FinareHostApi.h"
#include "FinareInvocationBridge.h"
#include "FinareNativeTransport.h"
#include "FinareObjectRegistry.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

#if WITH_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareHostApiTest,
	"Finare.Unit.Runtime.HostApi",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareHostApiTest::RunTest(const FString& Parameters)
{
	const FFinareHostApi* HostApi = Finare_GetHostApi();
	TestNotNull(TEXT("Finare_GetHostApi returns non-null table"), HostApi);
	if (!HostApi)
	{
		return false;
	}

	TestEqual(TEXT("AbiVersion == 2"), HostApi->AbiVersion, 2u);
	TestEqual(TEXT("HostApi StructSize == 72"), HostApi->StructSize, static_cast<uint32>(sizeof(FFinareHostApi)));
	TestNotNull(TEXT("RetainContext present"), reinterpret_cast<const void*>(HostApi->RetainContext));
	TestNotNull(TEXT("ReleaseContext present"), reinterpret_cast<const void*>(HostApi->ReleaseContext));
	TestNotNull(TEXT("Dispatch sub-table present"), HostApi->Dispatch);
	TestNotNull(TEXT("Objects sub-table present"), HostApi->Objects);
	TestNotNull(TEXT("Callbacks sub-table present"), HostApi->Callbacks);
	TestNotNull(TEXT("Services sub-table present"), HostApi->Services);
	TestEqual(TEXT("Dispatch StructSize == 136"), HostApi->Dispatch->StructSize, 136u);
	TestTrue(
		TEXT("Dispatch advertises DirectScalarProperties"),
		(HostApi->Dispatch->Capabilities & static_cast<uint64>(EFinareNativeCapabilities::DirectScalarProperties)) != 0);
	TestNotNull(
		TEXT("TryReadScalarPropertyById present"),
		reinterpret_cast<const void*>(HostApi->Dispatch->TryReadScalarPropertyById));
	TestNotNull(
		TEXT("TryWriteScalarPropertyById present"),
		reinterpret_cast<const void*>(HostApi->Dispatch->TryWriteScalarPropertyById));
	TestEqual(TEXT("Objects StructSize == 128"), HostApi->Objects->StructSize, 128u);
	TestEqual(TEXT("Callbacks StructSize == 64"), HostApi->Callbacks->StructSize, 64u);
	TestEqual(TEXT("Services StructSize == 32"), HostApi->Services->StructSize, 32u);

	UFinareTestObject* TestObj = NewObject<UFinareTestObject>(GetTransientPackage());
	TestNotNull(TEXT("Created UFinareTestObject"), TestObj);
	if (!TestObj)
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
	TestTrue(TEXT("Registered UFinareTestObject handle"), HandleResult.IsSuccess());

	// 1. WritePropertyByPath & ReadPropertyByPath (Counter)
	{
		const FTCHARToUTF8 CounterPath(TEXT("/Script/FinareTests.FinareTestObject:Counter"));
		FFinareNativeValue Arg{};
		Arg.Kind = EFinareNativeValueKind::Int32;
		Arg.Payload0 = 123;
		FFinareNativeCallFrame Frame{};
		Frame.Arguments = &Arg;
		Frame.ArgumentCount = 1;
		HostApi->Dispatch->WritePropertyByPath(
			Context, Target.Value, reinterpret_cast<const uint8*>(CounterPath.Get()), CounterPath.Length(), &Frame);
		TestEqual(TEXT("WritePropertyByPath succeeds"), Frame.Status, EFinareNativeCallStatus::Success);
		TestEqual(TEXT("UObject Counter updated"), TestObj->Counter, 123);
	}
	{
		const FTCHARToUTF8 CounterPath(TEXT("/Script/FinareTests.FinareTestObject:Counter"));
		FFinareNativeValue ResultCell{};
		FFinareNativeCallFrame Frame{};
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 1;
		HostApi->Dispatch->ReadPropertyByPath(
			Context, Target.Value, reinterpret_cast<const uint8*>(CounterPath.Get()), CounterPath.Length(), &Frame);
		TestEqual(TEXT("ReadPropertyByPath succeeds"), Frame.Status, EFinareNativeCallStatus::Success);
		TestEqual(TEXT("ReadPropertyByPath returns Int32"), ResultCell.Kind, EFinareNativeValueKind::Int32);
		TestEqual(TEXT("ReadPropertyByPath value == 123"), static_cast<int32>(ResultCell.Payload0), 123);
	}

	// 2. BufferTooSmall retry on ReadPropertyByPath (Label) & InvokeByPath (Echo)
	TestObj->Label = TEXT("HostApi-LongLabelPayload-0123456789");
	{
		const FTCHARToUTF8 LabelPath(TEXT("/Script/FinareTests.FinareTestObject:Label"));
		uint8 SmallBuf[4] = {};
		FFinareNativeValue ResultCell{};
		FFinareNativeCallFrame Frame{};
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 1;
		Frame.ByteBuffer = SmallBuf;
		Frame.ByteCapacity = sizeof(SmallBuf);
		HostApi->Dispatch->ReadPropertyByPath(
			Context, Target.Value, reinterpret_cast<const uint8*>(LabelPath.Get()), LabelPath.Length(), &Frame);
		TestEqual(TEXT("Undersized arena returns BufferTooSmall"), Frame.Status, EFinareNativeCallStatus::BufferTooSmall);
		TestTrue(TEXT("RequiredByteCapacity reports full size"), Frame.RequiredByteCapacity > sizeof(SmallBuf));

		TArray<uint8> ExactBuf;
		ExactBuf.SetNumZeroed(Frame.RequiredByteCapacity);
		ResultCell = {};
		Frame = {};
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 1;
		Frame.ByteBuffer = ExactBuf.GetData();
		Frame.ByteCapacity = ExactBuf.Num();
		HostApi->Dispatch->ReadPropertyByPath(
			Context, Target.Value, reinterpret_cast<const uint8*>(LabelPath.Get()), LabelPath.Length(), &Frame);
		TestEqual(TEXT("Retry ReadPropertyByPath succeeds"), Frame.Status, EFinareNativeCallStatus::Success);
		const FUTF8ToTCHAR LabelText(reinterpret_cast<const UTF8CHAR*>(ExactBuf.GetData() + ResultCell.Payload0),
			static_cast<int32>(ResultCell.Payload1));
		const FString Decoded(LabelText.Length(), LabelText.Get());
		TestEqual(TEXT("Decoded Label matches"), Decoded, TestObj->Label);
	}

	// 3. InvokeByPath (Add)
	{
		const FTCHARToUTF8 AddPath(TEXT("/Script/FinareTests.FinareTestObject:Add"));
		FFinareNativeValue Args[2]{};
		Args[0].Kind = EFinareNativeValueKind::Int32;
		Args[0].Payload0 = 15;
		Args[1].Kind = EFinareNativeValueKind::Int32;
		Args[1].Payload0 = 27;
		FFinareNativeValue ResultCell{};
		FFinareNativeCallFrame Frame{};
		Frame.Arguments = Args;
		Frame.ArgumentCount = 2;
		Frame.Results = &ResultCell;
		Frame.ResultCapacity = 1;
		Frame.ResultCount = 0;
		HostApi->Dispatch->InvokeByPath(
			Context, Target.Value, reinterpret_cast<const uint8*>(AddPath.Get()), AddPath.Length(), &Frame);
		TestEqual(TEXT("InvokeByPath(Add) succeeds"), Frame.Status, EFinareNativeCallStatus::Success);
		TestEqual(TEXT("InvokeByPath(Add) result == 42"), static_cast<int32>(ResultCell.Payload0), 42);
	}

	// 4. ReadPropertyById / WritePropertyById + DirectScalarProperties fast path
	{
		const uint64 CounterId = FinareMemberId("/Script/FinareTests.FinareTestObject:Counter");
		const uint64 LabelId = FinareMemberId("/Script/FinareTests.FinareTestObject:Label");

		// Cold cache miss must return 0 without mutating the object.
		{
			FFinareNativeValue ColdRead{};
			TestEqual(
				TEXT("TryReadScalarPropertyById cold miss returns 0"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, Target.Value, CounterId, &ColdRead),
				static_cast<uint8>(0));

			FFinareNativeValue ColdWrite{};
			ColdWrite.Kind = EFinareNativeValueKind::Int32;
			ColdWrite.Payload0 = 999;
			TestEqual(
				TEXT("TryWriteScalarPropertyById cold miss returns 0"),
				HostApi->Dispatch->TryWriteScalarPropertyById(Context, Target.Value, CounterId, &ColdWrite),
				static_cast<uint8>(0));
			TestEqual(TEXT("Counter unchanged on cold miss"), TestObj->Counter, 123);
		}

		FFinareNativeValue WriteArg{};
		WriteArg.Kind = EFinareNativeValueKind::Int32;
		WriteArg.Payload0 = 456;
		FFinareNativeCallFrame WriteFrame{};
		WriteFrame.Arguments = &WriteArg;
		WriteFrame.ArgumentCount = 1;
		HostApi->Dispatch->WritePropertyById(Context, Target.Value, CounterId, &WriteFrame);
		TestEqual(TEXT("WritePropertyById succeeds"), WriteFrame.Status, EFinareNativeCallStatus::Success);
		TestEqual(TEXT("UObject Counter updated by ID"), TestObj->Counter, 456);

		FFinareNativeValue ReadResult{};
		ReadResult.Kind = EFinareNativeValueKind::Int32;
		FFinareNativeCallFrame ReadFrame{};
		ReadFrame.Results = &ReadResult;
		ReadFrame.ResultCapacity = 1;
		ReadFrame.ResultCount = 1;
		HostApi->Dispatch->ReadPropertyById(Context, Target.Value, CounterId, &ReadFrame);
		TestEqual(TEXT("ReadPropertyById succeeds"), ReadFrame.Status, EFinareNativeCallStatus::Success);
		TestEqual(TEXT("ReadPropertyById == 456"), static_cast<int32>(ReadResult.Payload0), 456);

		// Warm cache hits succeed with Void or matching wire kind.
		{
			FFinareNativeValue FastReadVoid{};
			TestEqual(
				TEXT("TryReadScalarPropertyById warm hit (Void) returns 1"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, Target.Value, CounterId, &FastReadVoid),
				static_cast<uint8>(1));
			TestEqual(TEXT("FastReadVoid kind == Int32"), FastReadVoid.Kind, EFinareNativeValueKind::Int32);
			TestEqual(TEXT("FastReadVoid value == 456"), static_cast<int32>(FastReadVoid.Payload0), 456);

			FFinareNativeValue FastWrite{};
			FastWrite.Kind = EFinareNativeValueKind::Int32;
			FastWrite.Payload0 = 789;
			TestEqual(
				TEXT("TryWriteScalarPropertyById warm hit returns 1"),
				HostApi->Dispatch->TryWriteScalarPropertyById(Context, Target.Value, CounterId, &FastWrite),
				static_cast<uint8>(1));
			TestEqual(TEXT("Counter updated to 789"), TestObj->Counter, 789);

			FFinareNativeValue FastReadTyped{};
			FastReadTyped.Kind = EFinareNativeValueKind::Int32;
			TestEqual(
				TEXT("TryReadScalarPropertyById warm hit (Int32) returns 1"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, Target.Value, CounterId, &FastReadTyped),
				static_cast<uint8>(1));
			TestEqual(TEXT("FastReadTyped value == 789"), static_cast<int32>(FastReadTyped.Payload0), 789);

			// Negative / mismatch / invalid handle / non-scalar checks.
			FFinareNativeValue MismatchRead{};
			MismatchRead.Kind = EFinareNativeValueKind::Float32;
			TestEqual(
				TEXT("TryReadScalarPropertyById rejects descriptor mismatch"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, Target.Value, CounterId, &MismatchRead),
				static_cast<uint8>(0));

			FFinareNativeValue MismatchWrite{};
			MismatchWrite.Kind = EFinareNativeValueKind::Float32;
			TestEqual(
				TEXT("TryWriteScalarPropertyById rejects value mismatch"),
				HostApi->Dispatch->TryWriteScalarPropertyById(Context, Target.Value, CounterId, &MismatchWrite),
				static_cast<uint8>(0));
			TestEqual(TEXT("Counter unchanged after mismatch write"), TestObj->Counter, 789);

			FFinareNativeValue HandleProbe{};
			TestEqual(
				TEXT("TryReadScalarPropertyById rejects null handle"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, 0, CounterId, &HandleProbe),
				static_cast<uint8>(0));
			const uint64 BogusHandle = FFinareObjectHandle::Make(999, 1).Value;
			TestEqual(
				TEXT("TryReadScalarPropertyById rejects stale/invalid handle"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, BogusHandle, CounterId, &HandleProbe),
				static_cast<uint8>(0));
			TestEqual(
				TEXT("TryWriteScalarPropertyById rejects stale/invalid handle"),
				HostApi->Dispatch->TryWriteScalarPropertyById(Context, BogusHandle, CounterId, &FastWrite),
				static_cast<uint8>(0));

			// Warm Label (FString) and confirm direct scalar endpoints return 0.
			uint8 LabelArena[128] = {};
			FFinareNativeValue LabelCell{};
			LabelCell.Kind = EFinareNativeValueKind::String;
			LabelCell.Flags = EFinareNativeValueFlags::ArenaBacked;
			FFinareNativeCallFrame LabelFrame{};
			LabelFrame.Results = &LabelCell;
			LabelFrame.ResultCapacity = 1;
			LabelFrame.ResultCount = 1;
			LabelFrame.ByteBuffer = LabelArena;
			LabelFrame.ByteCapacity = sizeof(LabelArena);
			HostApi->Dispatch->ReadPropertyById(Context, Target.Value, LabelId, &LabelFrame);
			TestEqual(TEXT("ReadPropertyById(Label) succeeds"), LabelFrame.Status, EFinareNativeCallStatus::Success);
			FFinareNativeValue LabelProbe{};
			TestEqual(
				TEXT("TryReadScalarPropertyById rejects non-scalar FString"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, Target.Value, LabelId, &LabelProbe),
				static_cast<uint8>(0));

			// External thunk table registered forces fallback (returns 0).
			FFinareGeneratedThunkTable DummyTable;
			DummyTable.DescribeReadResult = [](uint64, EFinareValueKind&, uint64&) { return false; };
			DummyTable.DescribeInvokeResultCount = [](uint64, uint32&) { return false; };
			DummyTable.DescribeInvokeResult = [](uint64, uint32, EFinareValueKind&, uint64&) { return false; };
			DummyTable.ReadProperty = [](UObject*, FFinareObjectRegistry&, uint64, FFinareValue&, FFinareInvocationResult&) { return false; };
			DummyTable.WriteProperty = [](UObject*, FFinareObjectRegistry&, uint64, const FFinareValue&, FFinareInvocationResult&) { return false; };
			DummyTable.Invoke = [](UObject*, FFinareObjectRegistry&, uint64, TConstArrayView<FFinareValue>, FFinareValue&, TArray<FFinareValue>&, FFinareInvocationResult&) { return false; };
			const FName DummyOwner(TEXT("FinareHostApiTestExternalThunk"));
			TestTrue(TEXT("Register external thunk table"), FFinareGeneratedThunkRegistry::RegisterTable(DummyOwner, DummyTable));
			TestEqual(
				TEXT("TryReadScalarPropertyById returns 0 when external thunk present"),
				HostApi->Dispatch->TryReadScalarPropertyById(Context, Target.Value, CounterId, &HandleProbe),
				static_cast<uint8>(0));
			TestEqual(
				TEXT("TryWriteScalarPropertyById returns 0 when external thunk present"),
				HostApi->Dispatch->TryWriteScalarPropertyById(Context, Target.Value, CounterId, &FastWrite),
				static_cast<uint8>(0));
			FFinareGeneratedThunkRegistry::UnregisterTable(DummyOwner);
		}
	}

	// 5. Objects & Callbacks scopes
	{
		uint64 UObjScope = 0;
		TestEqual(TEXT("OpenUObjectScope"), HostApi->Objects->OpenUObjectScope(Context, &UObjScope), EFinareUObjectReferenceStatus::Success);
		TestEqual(TEXT("RetainUObject"), HostApi->Objects->RetainUObject(Context, UObjScope, Target.Value), EFinareUObjectReferenceStatus::Success);
		TestEqual(TEXT("ReleaseUObject"), HostApi->Objects->ReleaseUObject(Context, UObjScope, Target.Value), EFinareUObjectReferenceStatus::Success);
		TestEqual(TEXT("CloseUObjectScope"), HostApi->Objects->CloseUObjectScope(Context, UObjScope), EFinareUObjectReferenceStatus::Success);

		uint64 NativeScope = 0;
		TestEqual(TEXT("OpenNativeScope"), HostApi->Objects->OpenNativeScope(Context, &NativeScope), EFinareNativeObjectStatus::Success);
		TestEqual(TEXT("CloseNativeScope"), HostApi->Objects->CloseNativeScope(Context, NativeScope), EFinareNativeObjectStatus::Success);

		uint64 CbScope = 0;
		TestEqual(TEXT("OpenCallbackScope"), HostApi->Callbacks->OpenCallbackScope(Context, &CbScope), EFinareCallbackStatus::Success);
		TestEqual(TEXT("CloseCallbackScope"), HostApi->Callbacks->CloseCallbackScope(Context, CbScope), EFinareCallbackStatus::Success);
	}

	return true;
}

#endif

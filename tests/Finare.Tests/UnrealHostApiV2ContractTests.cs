using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed unsafe class UnrealHostApiV2ContractTests
{
    private static int _retainCount;
    private static int _releaseCount;
    private static ulong _lastWriteTarget;
    private static int _lastWriteCounter;
    private static int _readStringCallCount;
    private static int _lastByIdCount;

    [Fact]
    public void StructLayoutsMatchNativeAbiV2Contract()
    {
        Assert.Equal(UnrealHostAbiV2.DispatchApiSize, Marshal.SizeOf<UnrealDispatchApiV2>());
        Assert.Equal(16, OffsetOf<UnrealDispatchApiV2>(nameof(UnrealDispatchApiV2.Capabilities)));
        Assert.Equal(24, OffsetOf<UnrealDispatchApiV2>(nameof(UnrealDispatchApiV2.ReadPropertyByPath)));
        Assert.Equal(48, OffsetOf<UnrealDispatchApiV2>(nameof(UnrealDispatchApiV2.ReadPropertyById)));
        Assert.Equal(104, OffsetOf<UnrealDispatchApiV2>(nameof(UnrealDispatchApiV2.ExecuteNativeData)));
        Assert.Equal(112, OffsetOf<UnrealDispatchApiV2>(nameof(UnrealDispatchApiV2.BorrowNativeData)));

        Assert.Equal(UnrealHostAbiV2.ObjectApiSize, Marshal.SizeOf<UnrealObjectApiV2>());
        Assert.Equal(8, OffsetOf<UnrealObjectApiV2>(nameof(UnrealObjectApiV2.NativeObjectCapabilities)));
        Assert.Equal(16, OffsetOf<UnrealObjectApiV2>(nameof(UnrealObjectApiV2.OpenUObjectScope)));
        Assert.Equal(48, OffsetOf<UnrealObjectApiV2>(nameof(UnrealObjectApiV2.OpenNativeScope)));
        Assert.Equal(88, OffsetOf<UnrealObjectApiV2>(nameof(UnrealObjectApiV2.MaxTextInputBytes)));
        Assert.Equal(104, OffsetOf<UnrealObjectApiV2>(nameof(UnrealObjectApiV2.BeginNativeText)));

        Assert.Equal(UnrealHostAbiV2.CallbackApiSize, Marshal.SizeOf<UnrealCallbackApiV2>());
        Assert.Equal(16, OffsetOf<UnrealCallbackApiV2>(nameof(UnrealCallbackApiV2.SubscribeEvent)));
        Assert.Equal(32, OffsetOf<UnrealCallbackApiV2>(nameof(UnrealCallbackApiV2.OpenCallbackScope)));

        Assert.Equal(UnrealHostAbiV2.ServiceApiSize, Marshal.SizeOf<UnrealServiceApiV2>());
        Assert.Equal(8, OffsetOf<UnrealServiceApiV2>(nameof(UnrealServiceApiV2.SharedData)));
        Assert.Equal(24, OffsetOf<UnrealServiceApiV2>(nameof(UnrealServiceApiV2.Async)));

        Assert.Equal(UnrealHostAbiV2.ManagedEntryApiSize, Marshal.SizeOf<UnrealManagedEntryApiV2>());
        Assert.Equal(16, OffsetOf<UnrealManagedEntryApiV2>(nameof(UnrealManagedEntryApiV2.CreateWorld)));
        Assert.Equal(152, OffsetOf<UnrealManagedEntryApiV2>(nameof(UnrealManagedEntryApiV2.InvokeScriptFunctionV2)));
        Assert.Equal(272, OffsetOf<UnrealManagedEntryApiV2>(nameof(UnrealManagedEntryApiV2.ConstructScript)));

        Assert.Equal(UnrealHostAbiV2.HostApiSize, Marshal.SizeOf<UnrealHostApiV2>());
        Assert.Equal(8, OffsetOf<UnrealHostApiV2>(nameof(UnrealHostApiV2.Capabilities)));
        Assert.Equal(16, OffsetOf<UnrealHostApiV2>(nameof(UnrealHostApiV2.RetainContext)));
        Assert.Equal(32, OffsetOf<UnrealHostApiV2>(nameof(UnrealHostApiV2.Dispatch)));
        Assert.Equal(64, OffsetOf<UnrealHostApiV2>(nameof(UnrealHostApiV2.ManagedEntry)));
    }

    [Fact]
    public void GetManagedEntryApiV2PopulatesAll33EntryPoints()
    {
        UnrealManagedEntryApiV2 api = default;
        delegate* unmanaged[Cdecl]<UnrealManagedEntryApiV2*, int> bootstrap =
            &UnrealWorldManagedEntryPoint.GetManagedEntryApiV2;
        int status = bootstrap(&api);
        Assert.Equal((int)UnrealWorldManagedEntryStatus.Success, status);
        Assert.Equal(UnrealHostAbiV2.Version, api.AbiVersion);
        Assert.Equal((uint)UnrealHostAbiV2.ManagedEntryApiSize, api.StructSize);
        Assert.Equal((uint)UnrealHostAbiV2.ValueSize, api.ValueSize);
        Assert.Equal((uint)UnrealHostAbiV2.CallFrameSize, api.CallFrameSize);

        nint[] pointers =
        [
            api.CreateWorld, api.DestroyWorld, api.GetWorldCount, api.CollectRetiredLoadContexts,
            api.CreateScript, api.CreateScriptWithBlueprintContract, api.TickScript,
            api.ConfigureScriptDebug, api.BeginScriptDebugTick, api.GetScriptDebugState,
            api.GetScriptReloadState, api.SetScriptProfilerEnabled, api.GetScriptProfilerTrace,
            api.ControlScriptDebug, api.DisableScriptDebug, api.IsScriptDebugActive,
            api.DispatchEvent, api.InvokeScriptFunctionV2, api.ReloadScript,
            api.PrepareScriptReload, api.CommitScriptReload, api.AbortScriptReload, api.FinalizeScriptReload,
            api.PrepareStaticLibraryReload, api.CommitStaticLibraryReload,
            api.AbortStaticLibraryReload, api.FinalizeStaticLibraryReload,
            api.DestroyScript, api.GetScriptCount, api.GetInvocationMetrics, api.GetLastError,
            api.HasConstruction, api.ConstructScript,
        ];
        Assert.Equal(33, pointers.Length);
        Assert.All(pointers, ptr => Assert.NotEqual(nint.Zero, ptr));
    }

    [Fact]
    public void InProcessTransportRoundTripsHostApiV2AndRetriesBufferTooSmall()
    {
        _retainCount = 0;
        _releaseCount = 0;
        _lastWriteTarget = 0;
        _lastWriteCounter = 0;
        _readStringCallCount = 0;
        _lastByIdCount = 0;

        var dispatch = new UnrealDispatchApiV2
        {
            StructSize = (uint)UnrealHostAbiV2.DispatchApiSize,
            ValueSize = (uint)UnrealHostAbiV2.ValueSize,
            CallFrameSize = (uint)UnrealHostAbiV2.CallFrameSize,
            Capabilities = UnrealNativeCapabilitiesV3.Utf8Text,
            ReadPropertyByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrameV3*, void>)&StubReadPropertyByPath,
            WritePropertyByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrameV3*, void>)&StubWritePropertyByPath,
            InvokeByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrameV3*, void>)&StubInvokeByPath,
            ReadPropertyById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrameV3*, void>)&StubById,
            WritePropertyById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrameV3*, void>)&StubById,
            InvokeById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrameV3*, void>)&StubById,
        };
        var objects = new UnrealObjectApiV2
        {
            StructSize = (uint)UnrealHostAbiV2.ObjectApiSize,
            ValueSize = (uint)UnrealHostAbiV2.ValueSize,
            OpenUObjectScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong*, UnrealObjectReferenceStatus>)&StubOpenUObjectScope,
            CloseUObjectScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, UnrealObjectReferenceStatus>)&StubCloseUObjectScope,
            RetainUObject = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealObjectReferenceStatus>)&StubUObjectRefOp,
            ReleaseUObject = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealObjectReferenceStatus>)&StubUObjectRefOp,
        };
        var callbacks = new UnrealCallbackApiV2
        {
            StructSize = (uint)UnrealHostAbiV2.CallbackApiSize,
            EventFrameSize = 64,
            CallbackRequestSize = 64,
            CallbackResponseSize = 56,
            OpenCallbackScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong*, UnrealCallbackStatus>)&StubOpenCallbackScope,
            CloseCallbackScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, UnrealCallbackStatus>)&StubCloseCallbackScope,
            RegisterCallback = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, byte*, uint, nint, nint, ulong*, UnrealCallbackStatus>)&StubRegisterCallback,
            ReleaseCallback = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealCallbackStatus>)&StubReleaseCallback,
        };
        var services = new UnrealServiceApiV2
        {
            StructSize = (uint)UnrealHostAbiV2.ServiceApiSize,
        };
        var hostApi = new UnrealHostApiV2
        {
            AbiVersion = UnrealHostAbiV2.Version,
            StructSize = (uint)UnrealHostAbiV2.HostApiSize,
            Capabilities =
                UnrealHostCapabilitiesV2.Dispatch |
                UnrealHostCapabilitiesV2.Objects |
                UnrealHostCapabilitiesV2.Callbacks |
                UnrealHostCapabilitiesV2.Services,
            RetainContext = (nint)(delegate* unmanaged[Cdecl]<nint, byte>)&StubRetain,
            ReleaseContext = (nint)(delegate* unmanaged[Cdecl]<nint, void>)&StubRelease,
            Dispatch = (nint)(&dispatch),
            Objects = (nint)(&objects),
            Callbacks = (nint)(&callbacks),
            Services = (nint)(&services),
        };

        var fakeContext = (nint)0x1234;
        var target = UnrealObjectHandle.Create(42, 1);
        using (var transport = new InProcessUnrealNativeInvocationTransport(fakeContext, (nint)(&hostApi)))
        {
            Assert.Equal(1, _retainCount);
            Assert.True(transport.SupportsObjectReferences);
            Assert.True(transport.SupportsCallbacks);

            UnrealInvocationResponse writeResp = transport.WriteProperty(
                target,
                "/Script/Test.Obj:Counter",
                UnrealInvocationValue.FromInt32(99));
            Assert.True(writeResp.IsSuccess);
            Assert.Equal(target.Value, _lastWriteTarget);
            Assert.Equal(99, _lastWriteCounter);

            UnrealInvocationResponse readResp = transport.ReadProperty(target, "/Script/Test.Obj:Label");
            Assert.True(readResp.IsSuccess);
            Assert.Equal(2, _readStringCallCount);
            Assert.Equal(new string('X', 5000), readResp.Value.StringValue);

            UnrealInvocationResponse invokeResp = transport.Invoke(
                target,
                "/Script/Test.Obj:Add",
                [UnrealInvocationValue.FromInt32(19), UnrealInvocationValue.FromInt32(23)]);
            Assert.True(invokeResp.IsSuccess);
            Assert.Equal(42, invokeResp.Value.Int32Value);

            Span<UnrealNativeValueV3> byIdArgs = stackalloc UnrealNativeValueV3[0];
            Span<UnrealNativeValueV3> byIdRes = stackalloc UnrealNativeValueV3[1];
            UnrealNativeCallOutcomeV3 outcome = transport.ExecuteById(
                UnrealNativeOperationV3.ReadProperty, target, 0xCAFEUL, byIdArgs, byIdRes, Span<byte>.Empty, 0);
            Assert.Equal(UnrealNativeCallStatusV3.Success, outcome.Status);
            Assert.Equal(1, _lastByIdCount);

            Assert.Equal(UnrealObjectReferenceStatus.Success, transport.OpenObjectReferenceScope(out ulong objScope));
            Assert.Equal(UnrealObjectReferenceStatus.Success, transport.RetainObjectReference(objScope, target));
            Assert.Equal(UnrealObjectReferenceStatus.Success, transport.ReleaseObjectReference(objScope, target));
            Assert.Equal(UnrealObjectReferenceStatus.Success, transport.CloseObjectReferenceScope(objScope));

            Assert.Equal(UnrealCallbackStatus.Success, transport.OpenCallbackScope(out ulong cbScope));
            Assert.Equal(UnrealCallbackStatus.Success, transport.CloseCallbackScope(cbScope));
        }

        Assert.Equal(1, _releaseCount);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte StubRetain(nint _) { _retainCount++; return 1; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubRelease(nint _) { _releaseCount++; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubReadPropertyByPath(nint _, ulong target, nint pathPtr, int pathLen, UnrealNativeCallFrameV3* frame)
    {
        _readStringCallCount++;
        const uint needed = 5000;
        if (frame->ByteCapacity < needed)
        {
            frame->RequiredResultCapacity = 1;
            frame->RequiredByteCapacity = needed;
            frame->Status = UnrealNativeCallStatusV3.BufferTooSmall;
            return;
        }
        new Span<byte>((void*)frame->ByteBuffer, (int)needed).Fill((byte)'X');
        var res = (UnrealNativeValueV3*)frame->Results;
        res[0] = new UnrealNativeValueV3
        {
            Kind = UnrealNativeValueKindV3.String,
            Flags = UnrealNativeValueFlagsV3.ArenaBacked,
            Payload0 = 0,
            Payload1 = needed,
        };
        frame->ResultCount = 1;
        frame->ByteCount = needed;
        frame->Status = UnrealNativeCallStatusV3.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubWritePropertyByPath(nint _, ulong target, nint pathPtr, int pathLen, UnrealNativeCallFrameV3* frame)
    {
        _lastWriteTarget = target;
        var args = (UnrealNativeValueV3*)frame->Arguments;
        _lastWriteCounter = checked((int)(long)args[0].Payload0);
        frame->ResultCount = 0;
        frame->Status = UnrealNativeCallStatusV3.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubInvokeByPath(nint _, ulong target, nint pathPtr, int pathLen, UnrealNativeCallFrameV3* frame)
    {
        var args = (UnrealNativeValueV3*)frame->Arguments;
        int sum = checked((int)(long)args[0].Payload0) + checked((int)(long)args[1].Payload0);
        var res = (UnrealNativeValueV3*)frame->Results;
        res[0] = new UnrealNativeValueV3
        {
            Kind = UnrealNativeValueKindV3.Int32,
            Payload0 = unchecked((ulong)sum),
        };
        frame->ResultCount = 1;
        frame->Status = UnrealNativeCallStatusV3.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubById(nint _, ulong target, ulong memberId, UnrealNativeCallFrameV3* frame)
    {
        _lastByIdCount++;
        frame->ResultCount = 1;
        frame->Status = UnrealNativeCallStatusV3.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static UnrealObjectReferenceStatus StubOpenUObjectScope(nint _, ulong* scope) { *scope = 1; return UnrealObjectReferenceStatus.Success; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static UnrealObjectReferenceStatus StubCloseUObjectScope(nint _, ulong scope) => UnrealObjectReferenceStatus.Success;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static UnrealObjectReferenceStatus StubUObjectRefOp(nint _, ulong scope, ulong handle) => UnrealObjectReferenceStatus.Success;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static UnrealCallbackStatus StubOpenCallbackScope(nint _, ulong* scope) { *scope = 1; return UnrealCallbackStatus.Success; }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static UnrealCallbackStatus StubCloseCallbackScope(nint _, ulong scope) => UnrealCallbackStatus.Success;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static UnrealCallbackStatus StubRegisterCallback(nint _, ulong scope, byte* path, uint len, nint cb, nint userData, ulong* token)
    {
        *token = 1;
        return UnrealCallbackStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static UnrealCallbackStatus StubReleaseCallback(nint _, ulong scope, ulong token) => UnrealCallbackStatus.Success;

    private static int OffsetOf<T>(string fieldName) =>
        Marshal.OffsetOf<T>(fieldName).ToInt32();
}

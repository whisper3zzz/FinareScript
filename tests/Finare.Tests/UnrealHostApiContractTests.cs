using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed unsafe class UnrealHostApiContractTests
{
    private static int _retainCount;
    private static int _releaseCount;
    private static ulong _lastWriteTarget;
    private static int _lastWriteCounter;
    private static int _readStringCallCount;
    private static int _lastByIdCount;

    [Fact]
    public void StructLayoutsMatchNativeAbiContract()
    {
        Assert.Equal(136, UnrealHostAbi.DispatchApiSize);
        Assert.Equal(UnrealHostAbi.DispatchApiSize, Marshal.SizeOf<UnrealDispatchApi>());
        Assert.Equal(16, OffsetOf<UnrealDispatchApi>(nameof(UnrealDispatchApi.Capabilities)));
        Assert.Equal(24, OffsetOf<UnrealDispatchApi>(nameof(UnrealDispatchApi.ReadPropertyByPath)));
        Assert.Equal(48, OffsetOf<UnrealDispatchApi>(nameof(UnrealDispatchApi.ReadPropertyById)));
        Assert.Equal(104, OffsetOf<UnrealDispatchApi>(nameof(UnrealDispatchApi.ExecuteNativeData)));
        Assert.Equal(112, OffsetOf<UnrealDispatchApi>(nameof(UnrealDispatchApi.BorrowNativeData)));
        Assert.Equal(120, OffsetOf<UnrealDispatchApi>(nameof(UnrealDispatchApi.TryReadScalarPropertyById)));
        Assert.Equal(128, OffsetOf<UnrealDispatchApi>(nameof(UnrealDispatchApi.TryWriteScalarPropertyById)));
        Assert.Equal(1UL << 15, (ulong)UnrealNativeCapabilities.DirectScalarProperties);

        Assert.Equal(UnrealHostAbi.ObjectApiSize, Marshal.SizeOf<UnrealObjectApi>());
        Assert.Equal(8, OffsetOf<UnrealObjectApi>(nameof(UnrealObjectApi.NativeObjectCapabilities)));
        Assert.Equal(16, OffsetOf<UnrealObjectApi>(nameof(UnrealObjectApi.OpenUObjectScope)));
        Assert.Equal(48, OffsetOf<UnrealObjectApi>(nameof(UnrealObjectApi.OpenNativeScope)));
        Assert.Equal(88, OffsetOf<UnrealObjectApi>(nameof(UnrealObjectApi.MaxTextInputBytes)));
        Assert.Equal(104, OffsetOf<UnrealObjectApi>(nameof(UnrealObjectApi.BeginNativeText)));

        Assert.Equal(UnrealHostAbi.CallbackApiSize, Marshal.SizeOf<UnrealCallbackApi>());
        Assert.Equal(16, OffsetOf<UnrealCallbackApi>(nameof(UnrealCallbackApi.SubscribeEvent)));
        Assert.Equal(32, OffsetOf<UnrealCallbackApi>(nameof(UnrealCallbackApi.OpenCallbackScope)));

        Assert.Equal(UnrealHostAbi.ServiceApiSize, Marshal.SizeOf<UnrealServiceApi>());
        Assert.Equal(8, OffsetOf<UnrealServiceApi>(nameof(UnrealServiceApi.SharedData)));
        Assert.Equal(24, OffsetOf<UnrealServiceApi>(nameof(UnrealServiceApi.Async)));

        Assert.Equal(UnrealHostAbi.ManagedEntryApiSize, Marshal.SizeOf<UnrealManagedEntryApi>());
        Assert.Equal(16, OffsetOf<UnrealManagedEntryApi>(nameof(UnrealManagedEntryApi.CreateWorld)));
        Assert.Equal(152, OffsetOf<UnrealManagedEntryApi>(nameof(UnrealManagedEntryApi.InvokeScriptFunction)));
        Assert.Equal(272, OffsetOf<UnrealManagedEntryApi>(nameof(UnrealManagedEntryApi.ConstructScript)));

        Assert.Equal(UnrealHostAbi.HostApiSize, Marshal.SizeOf<UnrealHostApi>());
        Assert.Equal(8, OffsetOf<UnrealHostApi>(nameof(UnrealHostApi.Capabilities)));
        Assert.Equal(16, OffsetOf<UnrealHostApi>(nameof(UnrealHostApi.RetainContext)));
        Assert.Equal(32, OffsetOf<UnrealHostApi>(nameof(UnrealHostApi.Dispatch)));
        Assert.Equal(64, OffsetOf<UnrealHostApi>(nameof(UnrealHostApi.ManagedEntry)));
    }

    [Fact]
    public void GetManagedEntryApiPopulatesAll33EntryPoints()
    {
        UnrealManagedEntryApi api = default;
        delegate* unmanaged[Cdecl]<UnrealManagedEntryApi*, int> bootstrap =
            &UnrealWorldManagedEntryPoint.GetManagedEntryApi;
        int status = bootstrap(&api);
        Assert.Equal((int)UnrealWorldManagedEntryStatus.Success, status);
        Assert.Equal(UnrealHostAbi.Version, api.AbiVersion);
        Assert.Equal((uint)UnrealHostAbi.ManagedEntryApiSize, api.StructSize);
        Assert.Equal((uint)UnrealHostAbi.ValueSize, api.ValueSize);
        Assert.Equal((uint)UnrealHostAbi.CallFrameSize, api.CallFrameSize);

        nint[] pointers =
        [
            api.CreateWorld, api.DestroyWorld, api.GetWorldCount, api.CollectRetiredLoadContexts,
            api.CreateScript, api.CreateScriptWithBlueprintContract, api.TickScript,
            api.ConfigureScriptDebug, api.BeginScriptDebugTick, api.GetScriptDebugState,
            api.GetScriptReloadState, api.SetScriptProfilerEnabled, api.GetScriptProfilerTrace,
            api.ControlScriptDebug, api.DisableScriptDebug, api.IsScriptDebugActive,
            api.DispatchEvent, api.InvokeScriptFunction, api.ReloadScript,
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
    public void InProcessTransportRoundTripsHostApiAndRetriesBufferTooSmall()
    {
        _retainCount = 0;
        _releaseCount = 0;
        _lastWriteTarget = 0;
        _lastWriteCounter = 0;
        _readStringCallCount = 0;
        _lastByIdCount = 0;

        var dispatch = new UnrealDispatchApi
        {
            StructSize = (uint)UnrealHostAbi.DispatchApiSize,
            ValueSize = (uint)UnrealHostAbi.ValueSize,
            CallFrameSize = (uint)UnrealHostAbi.CallFrameSize,
            Capabilities = UnrealNativeCapabilities.Utf8Text,
            ReadPropertyByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrame*, void>)&StubReadPropertyByPath,
            WritePropertyByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrame*, void>)&StubWritePropertyByPath,
            InvokeByPath = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrame*, void>)&StubInvokeByPath,
            ReadPropertyById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubById,
            WritePropertyById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubById,
            InvokeById = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrame*, void>)&StubById,
        };
        var objects = new UnrealObjectApi
        {
            StructSize = (uint)UnrealHostAbi.ObjectApiSize,
            ValueSize = (uint)UnrealHostAbi.ValueSize,
            OpenUObjectScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong*, UnrealObjectReferenceStatus>)&StubOpenUObjectScope,
            CloseUObjectScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, UnrealObjectReferenceStatus>)&StubCloseUObjectScope,
            RetainUObject = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealObjectReferenceStatus>)&StubUObjectRefOp,
            ReleaseUObject = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealObjectReferenceStatus>)&StubUObjectRefOp,
        };
        var callbacks = new UnrealCallbackApi
        {
            StructSize = (uint)UnrealHostAbi.CallbackApiSize,
            EventFrameSize = 64,
            CallbackRequestSize = 64,
            CallbackResponseSize = 56,
            OpenCallbackScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong*, UnrealCallbackStatus>)&StubOpenCallbackScope,
            CloseCallbackScope = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, UnrealCallbackStatus>)&StubCloseCallbackScope,
            RegisterCallback = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, byte*, uint, nint, nint, ulong*, UnrealCallbackStatus>)&StubRegisterCallback,
            ReleaseCallback = (nint)(delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealCallbackStatus>)&StubReleaseCallback,
        };
        var services = new UnrealServiceApi
        {
            StructSize = (uint)UnrealHostAbi.ServiceApiSize,
        };
        var hostApi = new UnrealHostApi
        {
            AbiVersion = UnrealHostAbi.Version,
            StructSize = (uint)UnrealHostAbi.HostApiSize,
            Capabilities =
                UnrealHostCapabilities.Dispatch |
                UnrealHostCapabilities.Objects |
                UnrealHostCapabilities.Callbacks |
                UnrealHostCapabilities.Services,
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

            Span<UnrealNativeValue> byIdArgs = stackalloc UnrealNativeValue[0];
            Span<UnrealNativeValue> byIdRes = stackalloc UnrealNativeValue[1];
            UnrealNativeCallOutcome outcome = transport.ExecuteById(
                UnrealCallFrameOperation.ReadProperty, target, 0xCAFEUL, byIdArgs, byIdRes, Span<byte>.Empty, 0);
            Assert.Equal(UnrealNativeCallStatus.Success, outcome.Status);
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
    private static void StubReadPropertyByPath(nint _, ulong target, nint pathPtr, int pathLen, UnrealNativeCallFrame* frame)
    {
        _readStringCallCount++;
        const uint needed = 5000;
        if (frame->ByteCapacity < needed)
        {
            frame->RequiredResultCapacity = 1;
            frame->RequiredByteCapacity = needed;
            frame->Status = UnrealNativeCallStatus.BufferTooSmall;
            return;
        }
        new Span<byte>((void*)frame->ByteBuffer, (int)needed).Fill((byte)'X');
        var res = (UnrealNativeValue*)frame->Results;
        res[0] = new UnrealNativeValue
        {
            Kind = UnrealNativeValueKind.String,
            Flags = UnrealNativeValueFlags.ArenaBacked,
            Payload0 = 0,
            Payload1 = needed,
        };
        frame->ResultCount = 1;
        frame->ByteCount = needed;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubWritePropertyByPath(nint _, ulong target, nint pathPtr, int pathLen, UnrealNativeCallFrame* frame)
    {
        _lastWriteTarget = target;
        var args = (UnrealNativeValue*)frame->Arguments;
        _lastWriteCounter = checked((int)(long)args[0].Payload0);
        frame->ResultCount = 0;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubInvokeByPath(nint _, ulong target, nint pathPtr, int pathLen, UnrealNativeCallFrame* frame)
    {
        var args = (UnrealNativeValue*)frame->Arguments;
        int sum = checked((int)(long)args[0].Payload0) + checked((int)(long)args[1].Payload0);
        var res = (UnrealNativeValue*)frame->Results;
        res[0] = new UnrealNativeValue
        {
            Kind = UnrealNativeValueKind.Int32,
            Payload0 = unchecked((ulong)sum),
        };
        frame->ResultCount = 1;
        frame->Status = UnrealNativeCallStatus.Success;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void StubById(nint _, ulong target, ulong memberId, UnrealNativeCallFrame* frame)
    {
        _lastByIdCount++;
        frame->ResultCount = 1;
        frame->Status = UnrealNativeCallStatus.Success;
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

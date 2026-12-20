using System.Runtime.InteropServices;

namespace Finare.Unreal;

[Flags]
public enum UnrealHostCapabilitiesV2 : ulong
{
    None = 0,
    Dispatch = 1UL << 0,
    Objects = 1UL << 1,
    Callbacks = 1UL << 2,
    Services = 1UL << 3,
    ManagedEntry = 1UL << 4,
}

[Flags]
public enum UnrealNativeObjectCapabilitiesV2 : ulong
{
    None = 0,
    ObjectArguments = 1UL << 0,
    TextLane = 1UL << 1,
    MemoryBorrow = 1UL << 2,
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealDispatchApiV2
{
    public uint StructSize;
    public uint ValueSize;
    public uint CallFrameSize;
    public uint Reserved;
    public UnrealNativeCapabilitiesV3 Capabilities;
    public nint ReadPropertyByPath;
    public nint WritePropertyByPath;
    public nint InvokeByPath;
    public nint ReadPropertyById;
    public nint WritePropertyById;
    public nint InvokeById;
    public nint InvokeInt32x2ById;
    public nint InvokeFixedById;
    public nint InvokeCorrelatedById;
    public nint ReleaseCorrelatedResult;
    public nint ExecuteNativeData;
    public nint BorrowNativeData;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealObjectApiV2
{
    public uint StructSize;
    public uint ValueSize;
    public UnrealNativeObjectCapabilitiesV2 NativeObjectCapabilities;
    public nint OpenUObjectScope;
    public nint CloseUObjectScope;
    public nint RetainUObject;
    public nint ReleaseUObject;
    public nint OpenNativeScope;
    public nint CloseNativeScope;
    public nint ReleaseNativeObject;
    public nint InvokeNativeObject;
    public nint BorrowNativeObjectMemory;
    public uint MaxTextInputBytes;
    public uint MaxTextOutputBytes;
    public uint MaxTextPendingBytes;
    public uint MaxTextPendingCount;
    public nint BeginNativeText;
    public nint ReadNativeText;
    public nint DiscardNativeText;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealCallbackApiV2
{
    public uint StructSize;
    public uint EventFrameSize;
    public uint CallbackRequestSize;
    public uint CallbackResponseSize;
    public nint SubscribeEvent;
    public nint UnsubscribeEvent;
    public nint OpenCallbackScope;
    public nint CloseCallbackScope;
    public nint RegisterCallback;
    public nint ReleaseCallback;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealServiceApiV2
{
    public uint StructSize;
    public uint Reserved;
    public nint SharedData;
    public nint GameplayData;
    public nint Async;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealManagedEntryApiV2
{
    public uint AbiVersion;
    public uint StructSize;
    public uint ValueSize;
    public uint CallFrameSize;

    public nint CreateWorld;
    public nint DestroyWorld;
    public nint GetWorldCount;
    public nint CollectRetiredLoadContexts;
    public nint CreateScript;
    public nint CreateScriptWithBlueprintContract;
    public nint TickScript;
    public nint ConfigureScriptDebug;
    public nint BeginScriptDebugTick;
    public nint GetScriptDebugState;
    public nint GetScriptReloadState;
    public nint SetScriptProfilerEnabled;
    public nint GetScriptProfilerTrace;
    public nint ControlScriptDebug;
    public nint DisableScriptDebug;
    public nint IsScriptDebugActive;
    public nint DispatchEvent;
    public nint InvokeScriptFunctionV2;
    public nint ReloadScript;
    public nint PrepareScriptReload;
    public nint CommitScriptReload;
    public nint AbortScriptReload;
    public nint FinalizeScriptReload;
    public nint PrepareStaticLibraryReload;
    public nint CommitStaticLibraryReload;
    public nint AbortStaticLibraryReload;
    public nint FinalizeStaticLibraryReload;
    public nint DestroyScript;
    public nint GetScriptCount;
    public nint GetInvocationMetrics;
    public nint GetLastError;
    public nint HasConstruction;
    public nint ConstructScript;
}

[StructLayout(LayoutKind.Sequential, Pack = 8)]
public struct UnrealHostApiV2
{
    public uint AbiVersion;
    public uint StructSize;
    public UnrealHostCapabilitiesV2 Capabilities;
    public nint RetainContext;
    public nint ReleaseContext;
    public nint Dispatch;
    public nint Objects;
    public nint Callbacks;
    public nint Services;
    public nint ManagedEntry;
}

public static class UnrealHostAbiV2
{
    public const uint Version = 2;
    public const int HostApiSize = 72;
    public const int DispatchApiSize = 120;
    public const int ObjectApiSize = 128;
    public const int CallbackApiSize = 64;
    public const int ServiceApiSize = 32;
    public const int ManagedEntryApiSize = 280;
    public const int ValueSize = 48;
    public const int CallFrameSize = 72;
}

using System.Runtime.InteropServices;

namespace Finare.Unreal;

public sealed partial class InProcessUnrealNativeInvocationTransport : IUnrealObjectReferenceTransport
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate UnrealObjectReferenceStatus NativeOpenObjectReferenceScope(nint context, out ulong scope);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate UnrealObjectReferenceStatus NativeCloseObjectReferenceScope(nint context, ulong scope);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate UnrealObjectReferenceStatus NativeObjectReferenceOperation(
        nint context, ulong scope, ulong handle);

    private NativeOpenObjectReferenceScope? _openObjectReferenceScope;
    private NativeCloseObjectReferenceScope? _closeObjectReferenceScope;
    private NativeObjectReferenceOperation? _retainObjectReference;
    private NativeObjectReferenceOperation? _releaseObjectReference;
    private readonly HashSet<ulong> _objectReferenceScopes = [];

    private void LoadObjectReferences(UnrealObjectApi objects)
    {
        if (objects.OpenUObjectScope == nint.Zero) return;
        if (objects.CloseUObjectScope == nint.Zero ||
            objects.RetainUObject == nint.Zero ||
            objects.ReleaseUObject == nint.Zero)
        {
            throw new InvalidOperationException("The optional UObject reference table is incomplete.");
        }
        _openObjectReferenceScope = Marshal.GetDelegateForFunctionPointer<NativeOpenObjectReferenceScope>(objects.OpenUObjectScope);
        _closeObjectReferenceScope = Marshal.GetDelegateForFunctionPointer<NativeCloseObjectReferenceScope>(objects.CloseUObjectScope);
        _retainObjectReference = Marshal.GetDelegateForFunctionPointer<NativeObjectReferenceOperation>(objects.RetainUObject);
        _releaseObjectReference = Marshal.GetDelegateForFunctionPointer<NativeObjectReferenceOperation>(objects.ReleaseUObject);
    }

    public bool SupportsObjectReferences => !IsDisposed &&
        _openObjectReferenceScope is not null && _closeObjectReferenceScope is not null &&
        _retainObjectReference is not null && _releaseObjectReference is not null;

    public UnrealObjectReferenceStatus OpenObjectReferenceScope(out ulong scope)
    {
        lock (_lifetimeGate)
        {
            scope = 0;
            if (IsDisposed || _openObjectReferenceScope is null) return UnrealObjectReferenceStatus.Unavailable;
            UnrealObjectReferenceStatus status = _openObjectReferenceScope(_context, out scope);
            if (status == UnrealObjectReferenceStatus.Success && (scope == 0 || !_objectReferenceScopes.Add(scope)))
                throw new InvalidOperationException("The native UObject reference transport returned an invalid scope.");
            return status;
        }
    }

    public UnrealObjectReferenceStatus CloseObjectReferenceScope(ulong scope)
    {
        lock (_lifetimeGate)
        {
            if (IsDisposed || _closeObjectReferenceScope is null) return UnrealObjectReferenceStatus.Unavailable;
            if (!_objectReferenceScopes.Contains(scope)) return UnrealObjectReferenceStatus.InvalidScope;
            UnrealObjectReferenceStatus status = _closeObjectReferenceScope(_context, scope);
            if (status is UnrealObjectReferenceStatus.Success or UnrealObjectReferenceStatus.InvalidScope or UnrealObjectReferenceStatus.Unavailable)
                _objectReferenceScopes.Remove(scope);
            return status;
        }
    }

    public UnrealObjectReferenceStatus RetainObjectReference(ulong scope, UnrealObjectHandle handle)
    {
        lock (_lifetimeGate)
        {
            if (IsDisposed || _retainObjectReference is null) return UnrealObjectReferenceStatus.Unavailable;
            if (!_objectReferenceScopes.Contains(scope)) return UnrealObjectReferenceStatus.InvalidScope;
            return _retainObjectReference(_context, scope, handle.Value);
        }
    }

    public UnrealObjectReferenceStatus ReleaseObjectReference(ulong scope, UnrealObjectHandle handle)
    {
        lock (_lifetimeGate)
        {
            if (IsDisposed || _releaseObjectReference is null) return UnrealObjectReferenceStatus.Unavailable;
            if (!_objectReferenceScopes.Contains(scope)) return UnrealObjectReferenceStatus.InvalidScope;
            return _releaseObjectReference(_context, scope, handle.Value);
        }
    }

    private void CloseObjectReferenceScopes()
    {
        foreach (ulong scope in _objectReferenceScopes.ToArray())
        {
            UnrealObjectReferenceStatus status = CloseObjectReferenceScope(scope);
            if (status is not (UnrealObjectReferenceStatus.Success or UnrealObjectReferenceStatus.InvalidScope or UnrealObjectReferenceStatus.Unavailable))
                throw new InvalidOperationException($"Unable to close UObject reference scope: {status}.");
        }
    }
}

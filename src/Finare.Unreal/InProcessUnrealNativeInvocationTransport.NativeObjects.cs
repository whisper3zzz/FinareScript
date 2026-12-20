using System.Runtime.InteropServices;

namespace Finare.Unreal;

public sealed partial class InProcessUnrealNativeInvocationTransport : IUnrealNativeObjectTransport
{
    private const uint MaximumTextBytes = 16u * 1024u * 1024u;
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate UnrealNativeObjectStatus NativeOpenScope(nint context, out ulong scope);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate UnrealNativeObjectStatus NativeCloseScope(nint context, ulong scope);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate UnrealNativeObjectStatus NativeReleaseObject(nint context, ulong scope, ulong handle);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private unsafe delegate UnrealNativeObjectStatus NativeInvokeObject(nint context, ulong scope,
        ulong target, ulong memberId, UnrealNativeValueV3* arguments, uint count,
        out UnrealNativeValueV3 value, out ulong handle);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private unsafe delegate UnrealNativeObjectStatus NativeBeginText(nint context, ulong scope,
        ulong target, ulong memberId, UnrealNativeValueV3* arguments, uint count, byte* input, uint inputBytes,
        out ulong token, out uint requiredBytes);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private unsafe delegate UnrealNativeObjectStatus NativeReadText(nint context, ulong scope, ulong token,
        byte* output, uint capacity, out uint requiredBytes, out UnrealNativeValueV3 value, out ulong handle);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate UnrealNativeObjectStatus NativeDiscardText(nint context, ulong scope, ulong token);

    private NativeOpenScope? _nativeOpenScope;
    private NativeCloseScope? _nativeCloseScope;
    private NativeReleaseObject? _nativeReleaseObject;
    private NativeInvokeObject? _nativeInvokeObject;
    private bool _nativeObjectArguments;
    private NativeBeginText? _nativeBeginText;
    private NativeReadText? _nativeReadText;
    private NativeDiscardText? _nativeDiscardText;
    private uint _nativeTextMaxInputBytes, _nativeTextMaxOutputBytes;
    private nint _nativeObjectBorrow;
    private readonly HashSet<ulong> _nativeObjectScopes = [];

    private void LoadNativeObjects(UnrealObjectApiV2 objects)
    {
        if (objects.OpenNativeScope == 0 && objects.InvokeNativeObject == 0) return;
        if (objects.OpenNativeScope == 0 || objects.CloseNativeScope == 0 ||
            objects.ReleaseNativeObject == 0 || objects.InvokeNativeObject == 0)
            throw new InvalidOperationException("The native object ownership table is incomplete.");
        if ((objects.NativeObjectCapabilities & UnrealNativeObjectCapabilitiesV2.MemoryBorrow) != 0)
        {
            _nativeObjectBorrow = objects.BorrowNativeObjectMemory != 0
                ? objects.BorrowNativeObjectMemory
                : throw new InvalidOperationException("Native memory transport is incomplete.");
        }
        _nativeOpenScope = Marshal.GetDelegateForFunctionPointer<NativeOpenScope>(objects.OpenNativeScope);
        _nativeCloseScope = Marshal.GetDelegateForFunctionPointer<NativeCloseScope>(objects.CloseNativeScope);
        _nativeReleaseObject = Marshal.GetDelegateForFunctionPointer<NativeReleaseObject>(objects.ReleaseNativeObject);
        _nativeInvokeObject = Marshal.GetDelegateForFunctionPointer<NativeInvokeObject>(objects.InvokeNativeObject);
        _nativeObjectArguments = (objects.NativeObjectCapabilities & UnrealNativeObjectCapabilitiesV2.ObjectArguments) != 0;
        if ((objects.NativeObjectCapabilities & UnrealNativeObjectCapabilitiesV2.TextLane) != 0)
        {
            if (objects.MaxTextInputBytes == 0 || objects.MaxTextOutputBytes == 0 ||
                objects.MaxTextPendingBytes == 0 || objects.MaxTextPendingCount == 0 ||
                objects.MaxTextInputBytes > MaximumTextBytes ||
                objects.MaxTextOutputBytes > MaximumTextBytes ||
                objects.MaxTextPendingBytes > MaximumTextBytes ||
                objects.BeginNativeText == 0 || objects.ReadNativeText == 0 || objects.DiscardNativeText == 0)
                throw new InvalidOperationException("The native text tail is incomplete or unbounded.");
            _nativeBeginText = Marshal.GetDelegateForFunctionPointer<NativeBeginText>(objects.BeginNativeText);
            _nativeReadText = Marshal.GetDelegateForFunctionPointer<NativeReadText>(objects.ReadNativeText);
            _nativeDiscardText = Marshal.GetDelegateForFunctionPointer<NativeDiscardText>(objects.DiscardNativeText);
            _nativeTextMaxInputBytes = objects.MaxTextInputBytes;
            _nativeTextMaxOutputBytes = objects.MaxTextOutputBytes;
        }
    }

    public bool SupportsNativeObjects => !_disposed && _nativeOpenScope is not null;
    public bool SupportsNativeObjectArguments => SupportsNativeObjects && _nativeObjectArguments;
    public bool SupportsNativeObjectText => SupportsNativeObjects && _nativeBeginText is not null &&
        _nativeReadText is not null && _nativeDiscardText is not null;
    public uint NativeObjectTextMaxInputBytes => _nativeTextMaxInputBytes;
    public uint NativeObjectTextMaxOutputBytes => _nativeTextMaxOutputBytes;

    public UnrealNativeObjectStatus OpenNativeObjectScope(out ulong scope)
    {
        lock (_lifetimeGate)
        {
            scope = 0;
            if (_disposed || _nativeOpenScope is null) return UnrealNativeObjectStatus.Unavailable;
            var status = _nativeOpenScope(_context, out scope);
            if (status == UnrealNativeObjectStatus.Success) _nativeObjectScopes.Add(scope);
            return status;
        }
    }

    public UnrealNativeObjectStatus CloseNativeObjectScope(ulong scope)
    {
        lock (_lifetimeGate)
        {
            if (_disposed || _nativeCloseScope is null) return UnrealNativeObjectStatus.Unavailable;
            if (!_nativeObjectScopes.Contains(scope)) return UnrealNativeObjectStatus.InvalidScope;
            var status = _nativeCloseScope(_context, scope);
            if (status is UnrealNativeObjectStatus.Success or UnrealNativeObjectStatus.InvalidScope or UnrealNativeObjectStatus.Unavailable)
                _nativeObjectScopes.Remove(scope);
            return status;
        }
    }

    public UnrealNativeObjectStatus ReleaseNativeObject(ulong scope, UnrealNativeObjectHandle handle)
    {
        lock (_lifetimeGate)
        {
            if (_disposed || _nativeReleaseObject is null) return UnrealNativeObjectStatus.Unavailable;
            if (!_nativeObjectScopes.Contains(scope)) return UnrealNativeObjectStatus.InvalidScope;
            return _nativeReleaseObject(_context, scope, handle.Value);
        }
    }

    public unsafe UnrealNativeObjectStatus InvokeNativeObject(ulong scope, UnrealNativeObjectHandle target,
        ulong memberId, ReadOnlySpan<UnrealNativeValueV3> arguments, out UnrealNativeObjectCallResult result)
    {
        lock (_lifetimeGate)
        {
            result = default;
            if (_disposed || _nativeInvokeObject is null) return UnrealNativeObjectStatus.Unavailable;
            if (!_nativeObjectScopes.Contains(scope)) return UnrealNativeObjectStatus.InvalidScope;
            if (arguments.Length > 16) return UnrealNativeObjectStatus.InvalidArgument;
            if (!_nativeObjectArguments)
                foreach (var argument in arguments)
                    if (argument.Kind == UnrealNativeValueKindV3.NativeObject) return UnrealNativeObjectStatus.Unavailable;
            fixed (UnrealNativeValueV3* pointer = arguments)
            {
                var status = _nativeInvokeObject(_context, scope, target.Value, memberId, pointer,
                    (uint)arguments.Length, out var value, out ulong handle);
                if (status == UnrealNativeObjectStatus.Success) result = new(value, new(handle));
                return status;
            }
        }
    }

    public unsafe UnrealNativeObjectStatus BeginNativeObjectText(ulong scope, UnrealNativeObjectHandle target, ulong memberId,
        ReadOnlySpan<UnrealNativeValueV3> arguments, ReadOnlySpan<byte> input, out ulong token, out uint requiredBytes)
    {
        lock (_lifetimeGate)
        {
            token = 0; requiredBytes = 0;
            if (_disposed || _nativeBeginText is null) return UnrealNativeObjectStatus.TextUnavailable;
            if (!_nativeObjectScopes.Contains(scope) || arguments.Length > 16 || input.Length > _nativeTextMaxInputBytes)
                return !_nativeObjectScopes.Contains(scope) ? UnrealNativeObjectStatus.InvalidScope : UnrealNativeObjectStatus.InvalidArgument;
            if (!_nativeObjectArguments)
                foreach (var argument in arguments)
                    if (argument.Kind == UnrealNativeValueKindV3.NativeObject) return UnrealNativeObjectStatus.TextUnavailable;
            fixed (UnrealNativeValueV3* argumentPointer = arguments)
            fixed (byte* inputPointer = input)
            {
                var status = _nativeBeginText(_context, scope, target.Value, memberId, argumentPointer,
                    (uint)arguments.Length, inputPointer, (uint)input.Length, out token, out requiredBytes);
                if (status == UnrealNativeObjectStatus.Success)
                {
                    if (requiredBytes > _nativeTextMaxOutputBytes || token == 0)
                    {
                        if (token != 0 && _nativeDiscardText is not null)
                            _nativeDiscardText(_context, scope, token);
                        token = 0;
                        return UnrealNativeObjectStatus.InvalidArgument;
                    }
                }
                return status;
            }
        }
    }

    public unsafe UnrealNativeObjectStatus ReadNativeObjectText(ulong scope, ulong token, Span<byte> output,
        out uint requiredBytes, out UnrealNativeObjectCallResult result)
    {
        lock (_lifetimeGate)
        {
            requiredBytes = 0; result = default;
            if (_disposed || _nativeReadText is null) return UnrealNativeObjectStatus.TextUnavailable;
            if (!_nativeObjectScopes.Contains(scope) || output.Length > _nativeTextMaxOutputBytes)
                return !_nativeObjectScopes.Contains(scope) ? UnrealNativeObjectStatus.InvalidScope : UnrealNativeObjectStatus.InvalidArgument;
            fixed (byte* outputPointer = output)
            {
                var status = _nativeReadText(_context, scope, token, outputPointer, (uint)output.Length,
                    out requiredBytes, out var value, out var handle);
                if (status == UnrealNativeObjectStatus.Success) result = new(value, new(handle));
                return status;
            }
        }
    }

    public UnrealNativeObjectStatus DiscardNativeObjectText(ulong scope, ulong token)
    {
        lock (_lifetimeGate)
        {
            if (_disposed || _nativeDiscardText is null) return UnrealNativeObjectStatus.TextUnavailable;
            if (!_nativeObjectScopes.Contains(scope)) return UnrealNativeObjectStatus.InvalidScope;
            return _nativeDiscardText(_context, scope, token);
        }
    }

    private void CloseNativeObjectScopes()
    {
        foreach (ulong scope in _nativeObjectScopes.ToArray())
        {
            var status = CloseNativeObjectScope(scope);
            if (status is not (UnrealNativeObjectStatus.InvalidScope or UnrealNativeObjectStatus.Unavailable))
                UnrealNativeObjectScope.RequireSuccess(status, "dispose transport scope");
        }
    }
}

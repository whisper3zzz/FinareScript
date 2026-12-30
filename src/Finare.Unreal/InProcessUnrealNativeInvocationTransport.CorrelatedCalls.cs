using System.Runtime.InteropServices;

namespace Finare.Unreal;

internal interface IUnrealNativeCallFrameScope : IUnrealNativeCallFrameTransport, IDisposable { }
internal interface IUnrealNativeCallFrameScopeFactory
{
    IUnrealNativeCallFrameScope? BeginCallFrameInvocation();
}

public sealed partial class InProcessUnrealNativeInvocationTransport : IUnrealNativeCallFrameScopeFactory
{
    private nint _invokeCorrelatedById, _releaseCorrelatedResult;
    private static long _nextCallFrameIdentity;

    private void LoadCorrelatedCalls(UnrealDispatchApi dispatch)
    {
        if ((dispatch.Capabilities & UnrealNativeCapabilities.CorrelatedResults) == 0) return;
        if (dispatch.InvokeCorrelatedById == 0 || dispatch.ReleaseCorrelatedResult == 0)
            throw new InvalidOperationException("Native correlated-result entrypoints are incomplete.");
        _invokeCorrelatedById = dispatch.InvokeCorrelatedById;
        _releaseCorrelatedResult = dispatch.ReleaseCorrelatedResult;
    }

    internal bool SupportsCorrelatedCalls => _invokeCorrelatedById != 0;

    private static long NextCallFrameIdentity()
    {
        while (true)
        {
            long previous = Volatile.Read(ref _nextCallFrameIdentity);
            if (previous == long.MaxValue) throw new InvalidOperationException("Native invocation identity exhausted.");
            long id = previous + 1;
            if (Interlocked.CompareExchange(ref _nextCallFrameIdentity, id, previous) == previous) return id;
        }
    }

    internal CorrelatedCallScope BeginCorrelatedCallScope()
    {
        long id = NextCallFrameIdentity();
        var lifetime = EnterNativeInvocation();
        return new CorrelatedCallScope(this, (ulong)id, lifetime);
    }

    IUnrealNativeCallFrameScope? IUnrealNativeCallFrameScopeFactory.BeginCallFrameInvocation()
    {
        if (_invokeCorrelatedById == 0) return null;
        long id = NextCallFrameIdentity();
        var lifetime = EnterNativeInvocation();
        try { return new CorrelatedInvocation(this, (ulong)id, lifetime); }
        catch { lifetime.Dispose(); throw; }
    }

    internal struct CorrelatedCallScope : IDisposable
    {
        private readonly InProcessUnrealNativeInvocationTransport _owner;
        private readonly ulong _id;
        private readonly NativeInvocationLease _lifetime;
        private readonly int _threadId;
        private bool _pending;
        private bool _disposed;

        internal CorrelatedCallScope(
            InProcessUnrealNativeInvocationTransport owner,
            ulong id,
            NativeInvocationLease lifetime)
        {
            _owner = owner;
            _id = id;
            _lifetime = lifetime;
            _threadId = Environment.CurrentManagedThreadId;
        }

        public UnrealNativeCallOutcome ExecuteById(
            UnrealCallFrameOperation operation,
            UnrealObjectHandle target,
            ulong memberId,
            ReadOnlySpan<UnrealNativeValue> arguments,
            Span<UnrealNativeValue> results,
            Span<byte> byteBuffer,
            int inputByteCount)
        {
            ObjectDisposedException.ThrowIf(_disposed, nameof(CorrelatedCallScope));
            if (Environment.CurrentManagedThreadId != _threadId ||
                operation is not (UnrealCallFrameOperation.Invoke or UnrealCallFrameOperation.InvokeParent))
                throw new InvalidOperationException("A synchronous correlated invocation must stay on its originating thread and use Invoke or InvokeParent.");
            bool hadPending = _pending;
            _pending = true;
            var result = _owner.ExecuteByIdCore(operation, target, memberId, arguments, results, byteBuffer, inputByteCount, _id);
            _pending = hadPending || result.Status == UnrealNativeCallStatus.BufferTooSmall;
            return result;
        }

        public unsafe void Dispose()
        {
            if (_disposed || _owner is null) return;
            if (Environment.CurrentManagedThreadId != _threadId)
                throw new InvalidOperationException("Dispose the invocation on its originating thread.");
            _disposed = true;
            try
            {
                if (_pending)
                    ((delegate* unmanaged[Cdecl]<nint, ulong, void>)_owner._releaseCorrelatedResult)(_owner._context, _id);
            }
            finally { _lifetime.Dispose(); }
        }
    }

    private sealed class CorrelatedInvocation(InProcessUnrealNativeInvocationTransport owner,
        ulong id, NativeInvocationLease lifetime) : IUnrealNativeCallFrameScope
    {
        private readonly int _threadId = Environment.CurrentManagedThreadId;
        private bool _pending, _disposed;
        public UnrealNativeCapabilities Capabilities => owner.Capabilities;

        public UnrealNativeCallOutcome ExecuteById(UnrealCallFrameOperation operation, UnrealObjectHandle target,
            ulong memberId, ReadOnlySpan<UnrealNativeValue> arguments, Span<UnrealNativeValue> results,
            Span<byte> byteBuffer, int inputByteCount)
        {
            ObjectDisposedException.ThrowIf(_disposed, this);
            if (Environment.CurrentManagedThreadId != _threadId ||
                operation is not (UnrealCallFrameOperation.Invoke or UnrealCallFrameOperation.InvokeParent))
                throw new InvalidOperationException("A synchronous correlated invocation must stay on its originating thread and use Invoke or InvokeParent.");
            // Invalid retry frames can be rejected before the native cache is inspected.
            // Preserve cleanup after a retry or an uncertain native response.
            bool hadPending = _pending;
            _pending = true;
            var result = owner.ExecuteByIdCore(operation, target, memberId, arguments, results, byteBuffer, inputByteCount, id);
            _pending = hadPending || result.Status == UnrealNativeCallStatus.BufferTooSmall;
            return result;
        }

        public unsafe void Dispose()
        {
            if (_disposed) return;
            if (Environment.CurrentManagedThreadId != _threadId)
                throw new InvalidOperationException("Dispose the invocation on its originating thread.");
            _disposed = true;
            try
            {
                if (_pending)
                    ((delegate* unmanaged[Cdecl]<nint, ulong, void>)owner._releaseCorrelatedResult)(owner._context, id);
            }
            finally { lifetime.Dispose(); }
        }
    }
}

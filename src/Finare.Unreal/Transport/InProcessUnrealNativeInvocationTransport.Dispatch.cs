using System.Buffers;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace Finare.Unreal;

public sealed partial class InProcessUnrealNativeInvocationTransport
{
    public UnrealInvocationResponse ReadProperty(
        UnrealObjectHandle target,
        string propertyPath) =>
        ExecuteByPathCallFrame(UnrealNativeOperationV3.ReadProperty, target, propertyPath, []);

    public UnrealInvocationResponse WriteProperty(
        UnrealObjectHandle target,
        string propertyPath,
        UnrealInvocationValue value) =>
        ExecuteByPathCallFrame(UnrealNativeOperationV3.WriteProperty, target, propertyPath, [value]);

    public UnrealInvocationResponse Invoke(
        UnrealObjectHandle target,
        string functionPath,
        IReadOnlyList<UnrealInvocationValue> arguments)
    {
        ArgumentNullException.ThrowIfNull(arguments);
        return ExecuteByPathCallFrame(UnrealNativeOperationV3.Invoke, target, functionPath, arguments);
    }

    private unsafe UnrealInvocationResponse ExecuteByPathCallFrame(
        UnrealNativeOperationV3 operation,
        UnrealObjectHandle target,
        string memberPath,
        IReadOnlyList<UnrealInvocationValue> arguments)
    {
        ArgumentNullException.ThrowIfNull(memberPath);
        nint pathFn = operation switch
        {
            UnrealNativeOperationV3.ReadProperty => _readPropertyByPath,
            UnrealNativeOperationV3.WriteProperty => _writePropertyByPath,
            UnrealNativeOperationV3.Invoke => _invokeByPath,
            _ => nint.Zero,
        };
        if (pathFn == nint.Zero)
        {
            throw new NotSupportedException("The native Unreal ByPath operation is unavailable.");
        }

        using (EnterNativeInvocation())
        {
            using var nativePath = new Utf8Buffer(memberPath);
            int byteCapacity = 4096;
            int expectedResultCount = operation == UnrealNativeOperationV3.ReadProperty ? 1 : 0;
            int resultCapacity = operation == UnrealNativeOperationV3.WriteProperty ? 0 : 1;
            var encodedArguments = arguments.Count == 0
                ? []
                : new UnrealNativeValueV3[arguments.Count];

            while (true)
            {
                byte[] rentedBytes = ArrayPool<byte>.Shared.Rent(byteCapacity);
                var results = resultCapacity == 0
                    ? []
                    : new UnrealNativeValueV3[resultCapacity];
                try
                {
                    int inputByteCount = 0;
                    bool encoded = true;
                    for (int index = 0; index < arguments.Count; ++index)
                    {
                        if (!TryEncodeInvocationValue(
                                arguments[index],
                                rentedBytes.AsSpan(0, byteCapacity),
                                ref inputByteCount,
                                out encodedArguments[index]))
                        {
                            encoded = false;
                            break;
                        }
                    }

                    if (!encoded)
                    {
                        if (byteCapacity < UnrealByteBuffer.MaximumCallBytes)
                        {
                            byteCapacity = checked((int)Math.Min((long)byteCapacity * 2, UnrealByteBuffer.MaximumCallBytes));
                            continue;
                        }
                        throw new ArgumentException("Arguments exceed the maximum call-frame byte arena capacity.");
                    }

                    fixed (UnrealNativeValueV3* argumentPointer = encodedArguments)
                    fixed (UnrealNativeValueV3* resultPointer = results)
                    fixed (byte* bytePointer = rentedBytes)
                    {
                        var frame = new UnrealNativeCallFrameV3
                        {
                            Arguments = (nint)argumentPointer,
                            ArgumentCount = checked((uint)encodedArguments.Length),
                            Results = (nint)resultPointer,
                            ResultCapacity = checked((uint)results.Length),
                            ResultCount = checked((uint)expectedResultCount),
                            ByteBuffer = (nint)bytePointer,
                            ByteCapacity = checked((uint)byteCapacity),
                            ByteCount = checked((uint)inputByteCount),
                            Status = UnrealNativeCallStatusV3.Uninitialized,
                        };
                        ((delegate* unmanaged[Cdecl]<nint, ulong, nint, int, UnrealNativeCallFrameV3*, void>)pathFn)(
                            _context,
                            target.Value,
                            nativePath.Pointer,
                            nativePath.Length,
                            &frame);

                        if (!Enum.IsDefined(frame.Status) ||
                            frame.ResultCount > results.Length ||
                            frame.ByteCount > byteCapacity ||
                            frame.RequiredResultCapacity > int.MaxValue ||
                            frame.RequiredByteCapacity > int.MaxValue)
                        {
                            throw new InvalidOperationException(
                                "The native Unreal ABI v2 DispatchApi returned an invalid call frame.");
                        }

                        if (frame.Status == UnrealNativeCallStatusV3.BufferTooSmall)
                        {
                            int nextResultCapacity = Math.Max(resultCapacity, checked((int)frame.RequiredResultCapacity));
                            int nextByteCapacity = Math.Max(byteCapacity, checked((int)frame.RequiredByteCapacity));
                            if ((nextByteCapacity > byteCapacity || nextResultCapacity > resultCapacity) &&
                                nextByteCapacity <= UnrealByteBuffer.MaximumCallBytes &&
                                nextResultCapacity <= 64)
                            {
                                byteCapacity = nextByteCapacity;
                                resultCapacity = nextResultCapacity;
                                continue;
                            }
                            throw new InvalidOperationException(
                                "Native call-frame output exceeded maximum ABI v2 bounds.");
                        }

                        if (frame.Status == UnrealNativeCallStatusV3.TransportUnavailable)
                        {
                            return UnrealInvocationResponse.Failed(
                                UnrealInvocationError.TransportUnavailable,
                                "The Finare world invocation context has been detached.");
                        }

                        if (frame.Status == UnrealNativeCallStatusV3.InvocationFailure)
                        {
                            string message = frame.ErrorMessageLength > 0 &&
                                (ulong)frame.ErrorMessageOffset + frame.ErrorMessageLength <= frame.ByteCount
                                ? Encoding.UTF8.GetString(rentedBytes.AsSpan(
                                    checked((int)frame.ErrorMessageOffset),
                                    checked((int)frame.ErrorMessageLength)))
                                : ((UnrealInvocationError)frame.InvocationError).ToString();
                            return UnrealInvocationResponse.Failed(
                                (UnrealInvocationError)frame.InvocationError,
                                message,
                                (UnrealObjectHandleError)frame.HandleError);
                        }

                        if (frame.Status != UnrealNativeCallStatusV3.Success)
                        {
                            throw new InvalidOperationException(
                                $"Native Unreal ByPath dispatch failed with frame status {frame.Status}.");
                        }

                        if (frame.ResultCount == 0)
                        {
                            return UnrealInvocationResponse.Succeeded(UnrealInvocationValue.Void);
                        }

                        UnrealInvocationValue resultValue = DecodeInvocationValue(
                            results[0],
                            rentedBytes.AsSpan(0, checked((int)frame.ByteCount)),
                            inputByteCount);
                        return UnrealInvocationResponse.Succeeded(resultValue);
                    }
                }
                finally
                {
                    ArrayPool<byte>.Shared.Return(rentedBytes);
                }
            }
        }
    }

    private static bool TryEncodeInvocationValue(
        UnrealInvocationValue value,
        Span<byte> arena,
        ref int byteCursor,
        out UnrealNativeValueV3 cell)
    {
        cell = default;
        switch (value.Kind)
        {
            case UnrealInvocationValueKind.Void:
                return true;
            case UnrealInvocationValueKind.Boolean:
                cell.Kind = UnrealNativeValueKindV3.Boolean;
                cell.Payload0 = value.BooleanValue ? 1UL : 0UL;
                return true;
            case UnrealInvocationValueKind.Int8:
                cell.Kind = UnrealNativeValueKindV3.Int8;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.UInt8:
                cell.Kind = UnrealNativeValueKindV3.UInt8;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Int16:
                cell.Kind = UnrealNativeValueKindV3.Int16;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.UInt16:
                cell.Kind = UnrealNativeValueKindV3.UInt16;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Int32:
                cell.Kind = UnrealNativeValueKindV3.Int32;
                cell.Payload0 = unchecked((ulong)value.Int32Value);
                return true;
            case UnrealInvocationValueKind.UInt32:
                cell.Kind = UnrealNativeValueKindV3.UInt32;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Int64:
                cell.Kind = UnrealNativeValueKindV3.Int64;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.UInt64:
                cell.Kind = UnrealNativeValueKindV3.UInt64;
                cell.Payload0 = value.UnsignedIntegerValue;
                return true;
            case UnrealInvocationValueKind.Float32:
                cell.Kind = UnrealNativeValueKindV3.Float32;
                cell.Payload0 = unchecked((ulong)(uint)BitConverter.SingleToInt32Bits((float)value.FloatingPointValue));
                return true;
            case UnrealInvocationValueKind.Float64:
                cell.Kind = UnrealNativeValueKindV3.Float64;
                cell.Payload0 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.FloatingPointValue));
                return true;
            case UnrealInvocationValueKind.Enum:
                cell.Kind = UnrealNativeValueKindV3.Enum;
                cell.TypeId = value.EnumTypeId;
                cell.Payload0 = unchecked((ulong)value.SignedIntegerValue);
                return true;
            case UnrealInvocationValueKind.String:
            case UnrealInvocationValueKind.SoftObject:
            case UnrealInvocationValueKind.SoftClass:
            case UnrealInvocationValueKind.Name:
            case UnrealInvocationValueKind.Text:
            {
                string text = value.StringValue ?? string.Empty;
                int byteLength = Encoding.UTF8.GetByteCount(text);
                if (byteCursor > arena.Length || byteLength > arena.Length - byteCursor)
                {
                    return false;
                }
                if (byteLength > 0)
                {
                    Encoding.UTF8.GetBytes(text, arena.Slice(byteCursor, byteLength));
                }
                cell.Kind = value.Kind switch
                {
                    UnrealInvocationValueKind.Name => UnrealNativeValueKindV3.Name,
                    UnrealInvocationValueKind.Text => UnrealNativeValueKindV3.Text,
                    _ => UnrealNativeValueKindV3.String,
                };
                cell.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
                cell.Payload0 = (ulong)byteCursor;
                cell.Payload1 = (ulong)byteLength;
                byteCursor += byteLength;
                return true;
            }
            case UnrealInvocationValueKind.Object:
                cell.Kind = UnrealNativeValueKindV3.Object;
                cell.Payload0 = value.ObjectHandle.Value;
                return true;
            case UnrealInvocationValueKind.Class:
                cell.Kind = UnrealNativeValueKindV3.Class;
                cell.Payload0 = value.ObjectHandle.Value;
                return true;
            case UnrealInvocationValueKind.Vector:
                cell.Kind = UnrealNativeValueKindV3.Vector3;
                cell.Payload0 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.VectorValue.X));
                cell.Payload1 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.VectorValue.Y));
                cell.Payload2 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.VectorValue.Z));
                return true;
            case UnrealInvocationValueKind.Rotator:
                cell.Kind = UnrealNativeValueKindV3.Rotator3;
                cell.Payload0 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.RotatorValue.Pitch));
                cell.Payload1 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.RotatorValue.Yaw));
                cell.Payload2 = unchecked((ulong)BitConverter.DoubleToInt64Bits(value.RotatorValue.Roll));
                return true;
            case UnrealInvocationValueKind.Transform:
            {
                const int transformBytes = 10 * sizeof(double);
                if (byteCursor > arena.Length || transformBytes > arena.Length - byteCursor)
                {
                    return false;
                }
                Span<byte> dest = arena.Slice(byteCursor, transformBytes);
                double[] cells =
                [
                    value.TransformValue.Rotation.X,
                    value.TransformValue.Rotation.Y,
                    value.TransformValue.Rotation.Z,
                    value.TransformValue.Rotation.W,
                    value.TransformValue.Translation.X,
                    value.TransformValue.Translation.Y,
                    value.TransformValue.Translation.Z,
                    value.TransformValue.Scale3D.X,
                    value.TransformValue.Scale3D.Y,
                    value.TransformValue.Scale3D.Z,
                ];
                for (int i = 0; i < cells.Length; ++i)
                {
                    BinaryPrimitives.WriteInt64LittleEndian(
                        dest.Slice(i * sizeof(double), sizeof(double)),
                        BitConverter.DoubleToInt64Bits(cells[i]));
                }
                cell.Kind = UnrealNativeValueKindV3.Transform;
                cell.Flags = UnrealNativeValueFlagsV3.ArenaBacked;
                cell.Payload0 = (ulong)byteCursor;
                cell.Payload1 = (ulong)transformBytes;
                byteCursor += transformBytes;
                return true;
            }
            case UnrealInvocationValueKind.Array:
            case UnrealInvocationValueKind.Set:
            case UnrealInvocationValueKind.Map:
            {
                if (value.ContainerPayload is not ReadOnlyMemory<byte> containerPayload ||
                    containerPayload.Length < UnrealNativeAbiV3.ValueSize)
                {
                    throw new ArgumentException("A collection value requires an owned V3 payload.");
                }
                ReadOnlySpan<byte> src = containerPayload.Span;
                int subArenaLength = src.Length - UnrealNativeAbiV3.ValueSize;
                if (byteCursor > arena.Length || subArenaLength > arena.Length - byteCursor)
                {
                    return false;
                }
                cell = MemoryMarshal.Read<UnrealNativeValueV3>(src[..UnrealNativeAbiV3.ValueSize]);
                if (subArenaLength > 0)
                {
                    Span<byte> destSubArena = arena.Slice(byteCursor, subArenaLength);
                    src[UnrealNativeAbiV3.ValueSize..].CopyTo(destSubArena);
                    RelocateContainerArena(ref cell, destSubArena, (long)byteCursor);
                    byteCursor += subArenaLength;
                }
                return true;
            }
            default:
                throw new NotSupportedException($"Unsupported invocation argument kind {value.Kind}.");
        }
    }

    private static UnrealInvocationValue DecodeInvocationValue(
        in UnrealNativeValueV3 cell,
        ReadOnlySpan<byte> arena,
        int entryByteCount)
    {
        switch (cell.Kind)
        {
            case UnrealNativeValueKindV3.Void:
                return UnrealInvocationValue.Void;
            case UnrealNativeValueKindV3.Boolean:
                return UnrealInvocationValue.FromBoolean(cell.Payload0 != 0);
            case UnrealNativeValueKindV3.Int8:
                return UnrealInvocationValue.FromInt8(checked((sbyte)(long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt8:
                return UnrealInvocationValue.FromUInt8(checked((byte)cell.Payload0));
            case UnrealNativeValueKindV3.Int16:
                return UnrealInvocationValue.FromInt16(checked((short)(long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt16:
                return UnrealInvocationValue.FromUInt16(checked((ushort)cell.Payload0));
            case UnrealNativeValueKindV3.Int32:
                return UnrealInvocationValue.FromInt32(checked((int)(long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt32:
                return UnrealInvocationValue.FromUInt32(checked((uint)cell.Payload0));
            case UnrealNativeValueKindV3.Int64:
                return UnrealInvocationValue.FromInt64(unchecked((long)cell.Payload0));
            case UnrealNativeValueKindV3.UInt64:
                return UnrealInvocationValue.FromUInt64(cell.Payload0);
            case UnrealNativeValueKindV3.Float32:
                return UnrealInvocationValue.FromFloat32(
                    BitConverter.Int32BitsToSingle(unchecked((int)(uint)cell.Payload0)));
            case UnrealNativeValueKindV3.Float64:
                return UnrealInvocationValue.FromFloat64(
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload0)));
            case UnrealNativeValueKindV3.Enum:
                return UnrealInvocationValue.FromEnumTypeId(cell.TypeId, unchecked((long)cell.Payload0));
            case UnrealNativeValueKindV3.String:
                return UnrealInvocationValue.FromString(DecodeUtf8Slice(cell, arena));
            case UnrealNativeValueKindV3.Name:
                return UnrealInvocationValue.FromName(new UnrealName(DecodeUtf8Slice(cell, arena)));
            case UnrealNativeValueKindV3.Text:
                return UnrealInvocationValue.FromText(new UnrealText(DecodeUtf8Slice(cell, arena)));
            case UnrealNativeValueKindV3.Object:
                return UnrealInvocationValue.FromObjectHandle(
                    new UnrealObjectHandle(cell.Payload0),
                    isClass: false);
            case UnrealNativeValueKindV3.Class:
                return UnrealInvocationValue.FromObjectHandle(
                    new UnrealObjectHandle(cell.Payload0),
                    isClass: true);
            case UnrealNativeValueKindV3.Vector3:
                return UnrealInvocationValue.FromVector(new(
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload0)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload1)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload2))));
            case UnrealNativeValueKindV3.Rotator3:
                return UnrealInvocationValue.FromRotator(new(
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload0)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload1)),
                    BitConverter.Int64BitsToDouble(unchecked((long)cell.Payload2))));
            case UnrealNativeValueKindV3.Transform:
            {
                ReadOnlySpan<byte> slice = arena.Slice(checked((int)cell.Payload0), 10 * sizeof(double));
                static double At(ReadOnlySpan<byte> s, int idx) => BitConverter.Int64BitsToDouble(
                    BinaryPrimitives.ReadInt64LittleEndian(s.Slice(idx * sizeof(double), sizeof(double))));
                return UnrealInvocationValue.FromTransform(new(
                    new(At(slice, 0), At(slice, 1), At(slice, 2), At(slice, 3)),
                    new(At(slice, 4), At(slice, 5), At(slice, 6)),
                    new(At(slice, 7), At(slice, 8), At(slice, 9))));
            }
            case UnrealNativeValueKindV3.Array:
            case UnrealNativeValueKindV3.Set:
            case UnrealNativeValueKindV3.Map:
            {
                UnrealInvocationValueKind kind = cell.Kind switch
                {
                    UnrealNativeValueKindV3.Array => UnrealInvocationValueKind.Array,
                    UnrealNativeValueKindV3.Set => UnrealInvocationValueKind.Set,
                    _ => UnrealInvocationValueKind.Map,
                };
                int outputBytes = Math.Max(0, arena.Length - entryByteCount);
                byte[] payload = new byte[UnrealNativeAbiV3.ValueSize + outputBytes];
                UnrealNativeValueV3 rebasedRoot = cell;
                if (outputBytes > 0)
                {
                    Span<byte> destSubArena = payload.AsSpan(UnrealNativeAbiV3.ValueSize, outputBytes);
                    arena.Slice(entryByteCount, outputBytes).CopyTo(destSubArena);
                    RelocateContainerArena(ref rebasedRoot, destSubArena, -(long)entryByteCount);
                }
                MemoryMarshal.Write(payload.AsSpan(0, UnrealNativeAbiV3.ValueSize), in rebasedRoot);
                return UnrealInvocationValue.FromContainerPayload(kind, payload);
            }
            default:
                throw new InvalidOperationException(
                    $"The native Unreal transport returned unknown value kind {cell.Kind}.");
        }
    }

    private static string DecodeUtf8Slice(in UnrealNativeValueV3 cell, ReadOnlySpan<byte> arena)
    {
        int offset = checked((int)cell.Payload0);
        int length = checked((int)cell.Payload1);
        return length == 0
            ? string.Empty
            : Encoding.UTF8.GetString(arena.Slice(offset, length));
    }

    private static void RelocateContainerArena(
        ref UnrealNativeValueV3 root,
        Span<byte> subArena,
        long delta)
    {
        if (delta == 0)
        {
            return;
        }
        if ((root.Flags & UnrealNativeValueFlagsV3.ArenaBacked) != 0)
        {
            long descriptorOffsetInSubArena = delta > 0
                ? (long)root.Payload0
                : checked((long)root.Payload0 + delta);
            root.Payload0 = checked((ulong)((long)root.Payload0 + delta));
            int descriptorBytes = checked((int)root.Payload1);
            int entrySize = UnrealNativeAbiV3.ValueSize;
            int count = descriptorBytes / entrySize;
            Span<byte> descriptorSpan = subArena.Slice(
                checked((int)descriptorOffsetInSubArena),
                descriptorBytes);
            for (int index = 0; index < count; ++index)
            {
                Span<byte> childSlice = descriptorSpan.Slice(index * entrySize, entrySize);
                UnrealNativeValueV3 child = MemoryMarshal.Read<UnrealNativeValueV3>(childSlice);
                if (child.Kind is UnrealNativeValueKindV3.Struct or
                    UnrealNativeValueKindV3.Array or
                    UnrealNativeValueKindV3.Set or
                    UnrealNativeValueKindV3.Map)
                {
                    RelocateContainerArena(ref child, subArena, delta);
                    MemoryMarshal.Write(childSlice, in child);
                }
                else if ((child.Flags & UnrealNativeValueFlagsV3.ArenaBacked) != 0)
                {
                    child.Payload0 = checked((ulong)((long)child.Payload0 + delta));
                    MemoryMarshal.Write(childSlice, in child);
                }
            }
        }
    }

    public unsafe UnrealNativeCallOutcomeV3 ExecuteById(
        UnrealNativeOperationV3 operation,
        UnrealObjectHandle target,
        ulong memberId,
        ReadOnlySpan<UnrealNativeValueV3> arguments,
        Span<UnrealNativeValueV3> results,
        Span<byte> byteBuffer,
        int inputByteCount)
        => ExecuteByIdCore(operation, target, memberId, arguments, results, byteBuffer, inputByteCount, 0);

    private unsafe UnrealNativeCallOutcomeV3 ExecuteByIdCore(
        UnrealNativeOperationV3 operation, UnrealObjectHandle target, ulong memberId,
        ReadOnlySpan<UnrealNativeValueV3> arguments, Span<UnrealNativeValueV3> results,
        Span<byte> byteBuffer, int inputByteCount, ulong correlationId)
    {
        if (inputByteCount < 0 || inputByteCount > byteBuffer.Length)
        {
            throw new ArgumentOutOfRangeException(nameof(inputByteCount));
        }
        nint executePointer = operation switch
        {
            UnrealNativeOperationV3.ReadProperty => _readPropertyByIdV3,
            UnrealNativeOperationV3.WriteProperty => _writePropertyByIdV3,
            UnrealNativeOperationV3.Invoke => _invokeByIdV3,
            UnrealNativeOperationV3.InvokeParent => _invokeByIdV3,
            _ => nint.Zero,
        };
        if (executePointer == nint.Zero)
        {
            throw new NotSupportedException(
                "The native Unreal transport does not expose the requested ABI v3 operation.");
        }
        var execute =
            (delegate* unmanaged[Cdecl]<nint, ulong, ulong, UnrealNativeCallFrameV3*, void>)
            executePointer;

        using (correlationId == 0 ? EnterNativeInvocation() : default)
        {
            fixed (UnrealNativeValueV3* argumentPointer = arguments)
            fixed (UnrealNativeValueV3* resultPointer = results)
            fixed (byte* bytePointer = byteBuffer)
            {
                var frame = new UnrealNativeCallFrameV3
                {
                    Arguments = (nint)argumentPointer,
                    ArgumentCount = checked((uint)arguments.Length),
                    Results = (nint)resultPointer,
                    ResultCapacity = checked((uint)results.Length),
                    ResultCount = checked((uint)results.Length),
                    Flags = operation == UnrealNativeOperationV3.InvokeParent
                        ? (uint)UnrealNativeCallFrameFlagsV3.BlueprintParent
                        : 0,
                    ByteBuffer = (nint)bytePointer,
                    ByteCapacity = checked((uint)byteBuffer.Length),
                    ByteCount = checked((uint)inputByteCount),
                    Status = UnrealNativeCallStatusV3.Uninitialized,
                };
                if (correlationId == 0) execute(_context, target.Value, memberId, &frame);
                else ((delegate* unmanaged[Cdecl]<nint, ulong, ulong, ulong, UnrealNativeCallFrameV3*, void>)
                    _invokeCorrelatedByIdV3)(_context, correlationId, target.Value, memberId, &frame);
                if (!Enum.IsDefined(frame.Status) ||
                    frame.ResultCount > results.Length ||
                    frame.ByteCount > byteBuffer.Length ||
                    frame.RequiredResultCapacity > int.MaxValue ||
                    frame.RequiredByteCapacity > int.MaxValue)
                {
                    throw new InvalidOperationException(
                        "The native Unreal ABI v3 transport returned an invalid frame.");
                }
                string message = string.Empty;
                if (frame.ErrorMessageLength > 0)
                {
                    ulong end = (ulong)frame.ErrorMessageOffset + frame.ErrorMessageLength;
                    if (end > frame.ByteCount || end > (ulong)byteBuffer.Length)
                    {
                        throw new InvalidOperationException(
                            "The native Unreal ABI v3 transport returned an invalid error slice.");
                    }
                    message = Encoding.UTF8.GetString(byteBuffer.Slice(
                        checked((int)frame.ErrorMessageOffset),
                        checked((int)frame.ErrorMessageLength)));
                }
                return new UnrealNativeCallOutcomeV3(
                    frame.Status,
                    (UnrealInvocationError)frame.InvocationError,
                    (UnrealObjectHandleError)frame.HandleError,
                    checked((int)frame.ResultCount),
                    checked((int)frame.ByteCount),
                    checked((int)frame.RequiredResultCapacity),
                    checked((int)frame.RequiredByteCapacity),
                    message);
            }
        }
    }

    bool IUnrealNativeScalarInvocationTransportV3.SupportsInt32x2Invocation =>
        _invokeInt32x2ByIdV3 != nint.Zero;

    unsafe UnrealNativeCallOutcomeV3
        IUnrealNativeScalarInvocationTransportV3.ExecuteInt32x2ById(
            UnrealObjectHandle target,
            ulong memberId,
            int argument0,
            int argument1,
            out int result)
    {
        if (_invokeInt32x2ByIdV3 == nint.Zero)
        {
            throw new NotSupportedException(
                "The native Unreal transport does not expose the int32x2 scalar lane.");
        }
        var execute =
            (delegate* unmanaged[Cdecl]<
                nint, ulong, ulong, int, int, int*, byte*, byte*, byte>)
            _invokeInt32x2ByIdV3;

        using (EnterNativeInvocation())
        {
            int returnValue = 0;
            byte invocationError = 0;
            byte handleError = 0;
            UnrealNativeCallStatusV3 status = (UnrealNativeCallStatusV3)execute(
                _context,
                target.Value,
                memberId,
                argument0,
                argument1,
                &returnValue,
                &invocationError,
                &handleError);
            if (!Enum.IsDefined(status))
            {
                throw new InvalidOperationException(
                    "The native Unreal scalar transport returned an invalid status.");
            }
            result = returnValue;
            return new UnrealNativeCallOutcomeV3(
                status,
                (UnrealInvocationError)invocationError,
                (UnrealObjectHandleError)handleError,
                status == UnrealNativeCallStatusV3.Success ? 1 : 0,
                0,
                0,
                0,
                string.Empty);
        }
    }

    bool IUnrealNativeFixedInvocationTransportV3.SupportsFixedInvocation =>
        _invokeFixedByIdV3 != nint.Zero;

    unsafe UnrealNativeCallOutcomeV3
        IUnrealNativeFixedInvocationTransportV3.ExecuteFixedById(
            UnrealObjectHandle target,
            ulong memberId,
            ReadOnlySpan<UnrealNativeValueV3> arguments,
            Span<UnrealNativeValueV3> results)
    {
        if (_invokeFixedByIdV3 == nint.Zero)
        {
            throw new NotSupportedException(
                "The native Unreal transport does not expose the fixed-value lane.");
        }
        if (arguments.Length > UnrealNativeAbiV3.MaximumFixedArgumentCount ||
            results.Length > 1)
        {
            throw new ArgumentOutOfRangeException(
                nameof(arguments),
                "Fixed invocation accepts at most four arguments and one result.");
        }
        var execute =
            (delegate* unmanaged[Cdecl]<
                nint, ulong, ulong, UnrealNativeValueV3*, uint,
                UnrealNativeValueV3*, byte*, byte*, byte>)
            _invokeFixedByIdV3;

        using (EnterNativeInvocation())
        {
            byte invocationError = 0;
            byte handleError = 0;
            fixed (UnrealNativeValueV3* argumentPointer = arguments)
            fixed (UnrealNativeValueV3* resultPointer = results)
            {
                UnrealNativeCallStatusV3 status = (UnrealNativeCallStatusV3)execute(
                    _context,
                    target.Value,
                    memberId,
                    argumentPointer,
                    checked((uint)arguments.Length),
                    resultPointer,
                    &invocationError,
                    &handleError);
                if (!Enum.IsDefined(status))
                {
                    throw new InvalidOperationException(
                        "The native Unreal fixed-value transport returned an invalid status.");
                }
                return new UnrealNativeCallOutcomeV3(
                    status,
                    (UnrealInvocationError)invocationError,
                    (UnrealObjectHandleError)handleError,
                    status == UnrealNativeCallStatusV3.Success ? results.Length : 0,
                    0,
                    0,
                    0,
                    string.Empty);
            }
        }
    }

}

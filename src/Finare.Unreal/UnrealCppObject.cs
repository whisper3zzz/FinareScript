using System.Collections.Concurrent;

namespace Finare.Unreal;

/// <summary>
/// Ergonomic managed facade for non-UObject pure C++ types registered via
/// UE::Finare::DefineCppClass in native code (FinareCppBinding.h).
/// </summary>
public class UnrealCppObject : UnrealNativeObject
{
    private static readonly ConcurrentDictionary<(string TypePath, string Suffix), ulong> MemberIdCache = new();

    public UnrealCppObject(UnrealNativeObjectLease lease, string typePath)
        : base(lease)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(typePath);
        TypePath = typePath;
        TypeId = UnrealMemberId.FromPath(typePath);
    }

    public string TypePath { get; }

    public ulong TypeId { get; }

    public static ulong MemberId(string typePath, string memberSuffix)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(typePath);
        ArgumentException.ThrowIfNullOrWhiteSpace(memberSuffix);
        return MemberIdCache.GetOrAdd(
            (typePath, memberSuffix),
            static key => UnrealMemberId.FromPath($"{key.TypePath}:{key.Suffix}"));
    }

    // ---- Constructors ----

    public static UnrealCppObject Create(
        UnrealNativeObjectScope scope,
        string typePath,
        string ctorName = "#ctor")
    {
        ArgumentNullException.ThrowIfNull(scope);
        return new UnrealCppObject(scope.Construct(MemberId(typePath, ctorName), []), typePath);
    }

    public static UnrealCppObject Create<T0>(
        UnrealNativeObjectScope scope,
        string typePath,
        T0 arg0,
        string ctorName = "#ctor")
    {
        ArgumentNullException.ThrowIfNull(scope);
        Span<UnrealNativeValue> args = [UnrealNativeObjectValues.Encode(arg0)];
        return new UnrealCppObject(scope.Construct(MemberId(typePath, ctorName), args), typePath);
    }

    public static UnrealCppObject Create<T0, T1>(
        UnrealNativeObjectScope scope,
        string typePath,
        T0 arg0,
        T1 arg1,
        string ctorName = "#ctor")
    {
        ArgumentNullException.ThrowIfNull(scope);
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
        ];
        return new UnrealCppObject(scope.Construct(MemberId(typePath, ctorName), args), typePath);
    }

    public static UnrealCppObject Create<T0, T1, T2>(
        UnrealNativeObjectScope scope,
        string typePath,
        T0 arg0,
        T1 arg1,
        T2 arg2,
        string ctorName = "#ctor")
    {
        ArgumentNullException.ThrowIfNull(scope);
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
            UnrealNativeObjectValues.Encode(arg2),
        ];
        return new UnrealCppObject(scope.Construct(MemberId(typePath, ctorName), args), typePath);
    }

    public static UnrealCppObject Create<T0, T1, T2, T3>(
        UnrealNativeObjectScope scope,
        string typePath,
        T0 arg0,
        T1 arg1,
        T2 arg2,
        T3 arg3,
        string ctorName = "#ctor")
    {
        ArgumentNullException.ThrowIfNull(scope);
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
            UnrealNativeObjectValues.Encode(arg2),
            UnrealNativeObjectValues.Encode(arg3),
        ];
        return new UnrealCppObject(scope.Construct(MemberId(typePath, ctorName), args), typePath);
    }

    public static UnrealCppObject CreateText(
        UnrealNativeObjectScope scope,
        string typePath,
        Action<UnrealNativeObjectTextArguments> buildArgs,
        string ctorName = "#ctor")
    {
        ArgumentNullException.ThrowIfNull(scope);
        ArgumentNullException.ThrowIfNull(buildArgs);
        var args = new UnrealNativeObjectTextArguments();
        buildArgs(args);
        return new UnrealCppObject(scope.ConstructText(MemberId(typePath, ctorName), args), typePath);
    }

    public static UnrealCppObject Create(
        UnrealNativeObjectScope scope,
        string typePath,
        string arg0,
        string ctorName = "#ctor") =>
        CreateText(scope, typePath, args => args.Add(arg0), ctorName);

    // ---- Properties & contiguous memory ----

    public T Get<T>(string propertyName)
    {
        UnrealNativeObjectCallResult result = Lease.Invoke(MemberId(TypePath, propertyName + "#get"), []);
        return UnrealNativeObjectValues.Decode<T>(result.Value);
    }

    public void Set<T>(string propertyName, T value)
    {
        Span<UnrealNativeValue> args = [UnrealNativeObjectValues.Encode(value)];
        _ = Lease.Invoke(MemberId(TypePath, propertyName + "#set"), args);
    }

    public string GetText(string propertyName)
    {
        using UnrealNativeObjectTextPendingCall pending =
            Lease.BeginText(MemberId(TypePath, propertyName + "#get"), [], []);
        return pending.Read().DecodeString();
    }

    public void SetText(string propertyName, string value)
    {
        var args = new UnrealNativeObjectTextArguments();
        args.Add(value);
        using UnrealNativeObjectTextPendingCall pending =
            Lease.BeginText(MemberId(TypePath, propertyName + "#set"), args.ToValues(), args.ToBytes());
        _ = pending.Read();
    }

    public void BorrowMemory<T>(string propertyName, bool write, UnrealSpanAction<T> action) where T : unmanaged
    {
        ArgumentNullException.ThrowIfNull(action);
        Lease.BorrowMemory(MemberId(TypePath, propertyName + "#memory"), write, action);
    }

    // ---- Instance methods ----

    public void Call(string method) =>
        _ = Lease.Invoke(MemberId(TypePath, method), []);

    public void Call<T0>(string method, T0 arg0)
    {
        Span<UnrealNativeValue> args = [UnrealNativeObjectValues.Encode(arg0)];
        _ = Lease.Invoke(MemberId(TypePath, method), args);
    }

    public void Call<T0, T1>(string method, T0 arg0, T1 arg1)
    {
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
        ];
        _ = Lease.Invoke(MemberId(TypePath, method), args);
    }

    public void Call<T0, T1, T2>(string method, T0 arg0, T1 arg1, T2 arg2)
    {
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
            UnrealNativeObjectValues.Encode(arg2),
        ];
        _ = Lease.Invoke(MemberId(TypePath, method), args);
    }

    public TResult Call<TResult>(string method) =>
        UnrealNativeObjectValues.Decode<TResult>(Lease.Invoke(MemberId(TypePath, method), []).Value);

    public TResult Call<TResult, T0>(string method, T0 arg0)
    {
        Span<UnrealNativeValue> args = [UnrealNativeObjectValues.Encode(arg0)];
        return UnrealNativeObjectValues.Decode<TResult>(Lease.Invoke(MemberId(TypePath, method), args).Value);
    }

    public TResult Call<TResult, T0, T1>(string method, T0 arg0, T1 arg1)
    {
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
        ];
        return UnrealNativeObjectValues.Decode<TResult>(Lease.Invoke(MemberId(TypePath, method), args).Value);
    }

    public TResult Call<TResult, T0, T1, T2>(string method, T0 arg0, T1 arg1, T2 arg2)
    {
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
            UnrealNativeObjectValues.Encode(arg2),
        ];
        return UnrealNativeObjectValues.Decode<TResult>(Lease.Invoke(MemberId(TypePath, method), args).Value);
    }

    public string CallText(string method)
    {
        using UnrealNativeObjectTextPendingCall pending =
            Lease.BeginText(MemberId(TypePath, method), [], []);
        return pending.Read().DecodeString();
    }

    public string CallText(string method, string arg0) =>
        CallText(method, args => args.Add(arg0));

    public string CallText(string method, Action<UnrealNativeObjectTextArguments> buildArgs)
    {
        ArgumentNullException.ThrowIfNull(buildArgs);
        var args = new UnrealNativeObjectTextArguments();
        buildArgs(args);
        using UnrealNativeObjectTextPendingCall pending =
            Lease.BeginText(MemberId(TypePath, method), args.ToValues(), args.ToBytes());
        return pending.Read().DecodeString();
    }

    public UnrealCppObject CallObject(string method, string returnTypePath) =>
        new(Lease.Acquire(MemberId(TypePath, method), []), returnTypePath);

    public UnrealCppObject CallObject<T0>(string method, string returnTypePath, T0 arg0)
    {
        Span<UnrealNativeValue> args = [UnrealNativeObjectValues.Encode(arg0)];
        return new UnrealCppObject(Lease.Acquire(MemberId(TypePath, method), args), returnTypePath);
    }

    public UnrealCppObject CallOwned(string method, string returnTypePath) =>
        CallObject(method, returnTypePath);

    public UnrealCppObject CallBorrowed(string method, string returnTypePath) =>
        CallObject(method, returnTypePath);

    // ---- Static methods ----

    public static TResult CallStatic<TResult>(
        UnrealNativeObjectScope scope,
        string typePath,
        string method)
    {
        ArgumentNullException.ThrowIfNull(scope);
        return UnrealNativeObjectValues.Decode<TResult>(
            scope.Invoke(default, MemberId(typePath, method), []).Value);
    }

    public static TResult CallStatic<TResult, T0>(
        UnrealNativeObjectScope scope,
        string typePath,
        string method,
        T0 arg0)
    {
        ArgumentNullException.ThrowIfNull(scope);
        Span<UnrealNativeValue> args = [UnrealNativeObjectValues.Encode(arg0)];
        return UnrealNativeObjectValues.Decode<TResult>(
            scope.Invoke(default, MemberId(typePath, method), args).Value);
    }

    public static TResult CallStatic<TResult, T0, T1>(
        UnrealNativeObjectScope scope,
        string typePath,
        string method,
        T0 arg0,
        T1 arg1)
    {
        ArgumentNullException.ThrowIfNull(scope);
        Span<UnrealNativeValue> args =
        [
            UnrealNativeObjectValues.Encode(arg0),
            UnrealNativeObjectValues.Encode(arg1),
        ];
        return UnrealNativeObjectValues.Decode<TResult>(
            scope.Invoke(default, MemberId(typePath, method), args).Value);
    }

    public static UnrealCppObject CallStaticOwned(
        UnrealNativeObjectScope scope,
        string typePath,
        string method,
        string returnTypePath)
    {
        ArgumentNullException.ThrowIfNull(scope);
        return new UnrealCppObject(scope.Acquire(default, MemberId(typePath, method), []), returnTypePath);
    }

    public static string CallStaticText(
        UnrealNativeObjectScope scope,
        string typePath,
        string method,
        Action<UnrealNativeObjectTextArguments> buildArgs)
    {
        ArgumentNullException.ThrowIfNull(scope);
        ArgumentNullException.ThrowIfNull(buildArgs);
        var args = new UnrealNativeObjectTextArguments();
        buildArgs(args);
        using UnrealNativeObjectTextPendingCall pending =
            scope.BeginText(default, MemberId(typePath, method), args.ToValues(), args.ToBytes());
        return pending.Read().DecodeString();
    }

    // ---- Encoding as object argument (including base-class casts) ----

    public UnrealNativeValue EncodeAs(UnrealNativeObjectScope scope, string targetTypePath)
    {
        ArgumentNullException.ThrowIfNull(scope);
        return scope.EncodeObject(this, UnrealMemberId.FromPath(targetTypePath));
    }

    public UnrealNativeValue EncodeAsBase(UnrealNativeObjectScope scope, string baseTypePath) =>
        EncodeAs(scope, baseTypePath);
}

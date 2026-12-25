using System.Collections.Concurrent;
using System.Linq.Expressions;
using System.Reflection;

namespace Finare.Unreal;

/// <summary>
/// Thread-static ambient Unreal script call context so generated static
/// BlueprintFunctionLibrary wrappers can resolve <c>Library.Current</c>
/// without threading <c>(Context.Target, Context.Bridge)</c> manually.
/// </summary>
public static class UnrealScriptCallScope
{
    private readonly record struct Entry(
        UnrealObjectHandle Target,
        IUnrealInvocationBridge Bridge);

    [ThreadStatic]
    private static Entry? _current;

    private static readonly ConcurrentDictionary<Type, Func<UnrealObjectHandle, IUnrealInvocationBridge, UnrealObject>>
        ServiceFactories = new();

    public static bool HasCurrent => _current is not null;

    public static UnrealObjectHandle CurrentTarget =>
        RequireCurrent().Target;

    public static IUnrealInvocationBridge CurrentBridge =>
        RequireCurrent().Bridge;

    public static Scope Enter(
        UnrealObjectHandle target,
        IUnrealInvocationBridge bridge)
    {
        if (!target.IsWellFormed)
        {
            throw new ArgumentException(
                "An ambient Unreal script call scope requires a well-formed target handle.",
                nameof(target));
        }
        ArgumentNullException.ThrowIfNull(bridge);
        Entry? previous = _current;
        _current = new Entry(target, bridge);
        return new Scope(previous is not null, previous?.Target ?? default, previous?.Bridge);
    }

    public static T CreateService<T>() where T : UnrealObject
    {
        Entry active = RequireCurrent();
        return CreateService<T>(active.Target, active.Bridge);
    }

    public static T CreateService<T>(
        UnrealObjectHandle target,
        IUnrealInvocationBridge bridge)
        where T : UnrealObject
    {
        if (!target.IsWellFormed)
        {
            throw new ArgumentException(
                "Creating an Unreal service wrapper requires a well-formed target handle.",
                nameof(target));
        }
        ArgumentNullException.ThrowIfNull(bridge);
        Func<UnrealObjectHandle, IUnrealInvocationBridge, UnrealObject> factory =
            ServiceFactories.GetOrAdd(typeof(T), CompileFactory);
        return (T)factory(target, bridge);
    }

    private static Entry RequireCurrent() =>
        _current ?? throw new InvalidOperationException(
            "No active Unreal script call scope is bound on the current thread. " +
            "Call static library '.Current' accessors inside an Unreal script lifecycle " +
            "hook, event, generated callback, or an explicit UnrealScriptCallScope.Enter(...) block.");

    private static Func<UnrealObjectHandle, IUnrealInvocationBridge, UnrealObject> CompileFactory(Type serviceType)
    {
        ConstructorInfo? constructor = serviceType.GetConstructor(
            BindingFlags.Public | BindingFlags.Instance,
            binder: null,
            [typeof(UnrealObjectHandle), typeof(IUnrealInvocationBridge)],
            modifiers: null);
        if (constructor is null)
        {
            throw new InvalidOperationException(
                $"Unreal service type '{serviceType.FullName}' does not expose a public " +
                "(UnrealObjectHandle, IUnrealInvocationBridge) constructor.");
        }
        ParameterExpression targetParam = Expression.Parameter(typeof(UnrealObjectHandle), "target");
        ParameterExpression bridgeParam = Expression.Parameter(typeof(IUnrealInvocationBridge), "bridge");
        NewExpression create = Expression.New(constructor, targetParam, bridgeParam);
        return Expression
            .Lambda<Func<UnrealObjectHandle, IUnrealInvocationBridge, UnrealObject>>(
                Expression.Convert(create, typeof(UnrealObject)),
                targetParam,
                bridgeParam)
            .Compile();
    }

    public readonly struct Scope : IDisposable
    {
        private readonly bool _hasPrevious;
        private readonly UnrealObjectHandle _previousTarget;
        private readonly IUnrealInvocationBridge? _previousBridge;

        internal Scope(
            bool hasPrevious,
            UnrealObjectHandle previousTarget,
            IUnrealInvocationBridge? previousBridge)
        {
            _hasPrevious = hasPrevious;
            _previousTarget = previousTarget;
            _previousBridge = previousBridge;
        }

        public void Dispose()
        {
            _current = _hasPrevious && _previousBridge is not null
                ? new Entry(_previousTarget, _previousBridge)
                : null;
        }
    }
}

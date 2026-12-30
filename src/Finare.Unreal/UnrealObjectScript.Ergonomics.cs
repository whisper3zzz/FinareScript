using System.Reflection;

namespace Finare.Unreal;

public abstract partial class UnrealObjectScript
{
    private const string LoadClassByPathMember =
        "/Script/FinareRuntime.FinareWorldLibrary:LoadClassByPath";
    private const string LoadObjectByPathMember =
        "/Script/FinareRuntime.FinareWorldLibrary:LoadObjectByPath";
    private const string SpawnActorMember =
        "/Script/FinareRuntime.FinareWorldLibrary:SpawnActor";
    private const string GetComponentByClassMember =
        "/Script/Engine.Actor:GetComponentByClass";
    private const string GetComponentsByClassMember =
        "/Script/Engine.Actor:K2_GetComponentsByClass";
    private const string GetObjectNameMember =
        "/Script/Engine.KismetSystemLibrary:GetObjectName";

    protected T TargetAs<T>() where T : UnrealObject =>
        UnrealObject.Wrap<T>(TargetHandle, Bridge)
        ?? throw new InvalidCastException(
            $"Target handle '{TargetHandle}' cannot be wrapped as '{typeof(T).FullName}'.");

    protected T HostAs<T>() where T : UnrealObject =>
        UnrealObject.Wrap<T>(HostHandle, Bridge)
        ?? throw new InvalidCastException(
            $"Host handle '{HostHandle}' cannot be wrapped as '{typeof(T).FullName}'.");

    protected T Library<T>() where T : UnrealObject =>
        UnrealScriptCallScope.CreateService<T>(TargetHandle, Bridge);

    protected UnrealNativeObjectScope NativeObjects =>
        UnrealNativeObjectScope.FromBridge(Bridge);

    protected UnrealClassHandle LoadClass(string classPath)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(classPath);
        UnrealObjectHandle target = TargetHandle;
        return Bridge.Invoke<UnrealClassHandle>(
            target,
            LoadClassByPathMember,
            [target, classPath]);
    }

    protected UnrealClassHandle LoadClass<T>() where T : UnrealObject
    {
        string classPath = typeof(T).GetCustomAttribute<UnrealTypeAttribute>(false)?.Path
            ?? throw new ArgumentException(
                $"Unreal wrapper type '{typeof(T).FullName}' has no [UnrealType] path.");
        return LoadClass(classPath);
    }

    protected T? LoadObject<T>(string objectPath) where T : UnrealObject
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(objectPath);
        UnrealObjectHandle target = TargetHandle;
        UnrealObjectHandle handle = Bridge.Invoke<UnrealObjectHandle>(
            target,
            LoadObjectByPathMember,
            [target, objectPath]);
        return handle.IsNull ? null : UnrealObject.Wrap<T>(handle, Bridge);
    }

    protected T? SpawnActor<T>(
        UnrealClassHandle actorClass,
        UnrealTransform? transform = null)
        where T : UnrealObject
    {
        UnrealObjectHandle target = TargetHandle;
        UnrealObjectHandle handle = Bridge.Invoke<UnrealObjectHandle>(
            target,
            SpawnActorMember,
            [target, actorClass, transform ?? UnrealTransform.Identity]);
        return handle.IsNull ? null : UnrealObject.Wrap<T>(handle, Bridge);
    }

    protected T? SpawnActor<T>(
        string classPath,
        UnrealTransform? transform = null)
        where T : UnrealObject =>
        SpawnActor<T>(LoadClass(classPath), transform);

    protected T? FindComponent<T>() where T : UnrealObject
    {
        UnrealClassHandle componentClass = LoadClass<T>();
        UnrealObjectHandle handle = Bridge.Invoke<UnrealObjectHandle>(
            TargetHandle,
            GetComponentByClassMember,
            [componentClass]);
        return handle.IsNull ? null : UnrealObject.Wrap<T>(handle, Bridge);
    }

    protected T? FindComponentByName<T>(string componentName) where T : UnrealObject
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(componentName);
        UnrealClassHandle componentClass = LoadClass<T>();
        UnrealObjectHandle target = TargetHandle;
        IReadOnlyList<UnrealObjectHandle> components =
            Bridge.Invoke<IReadOnlyList<UnrealObjectHandle>>(
                target,
                GetComponentsByClassMember,
                [componentClass]);
        foreach (UnrealObjectHandle candidate in components)
        {
            if (candidate.IsNull)
            {
                continue;
            }
            string name = Bridge.Invoke<string>(
                target,
                GetObjectNameMember,
                [candidate]);
            if (string.Equals(name, componentName, StringComparison.Ordinal))
            {
                return UnrealObject.Wrap<T>(candidate, Bridge);
            }
        }
        return null;
    }
}

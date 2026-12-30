using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using Finare.Unreal;
using Xunit;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealCompiledCodecTests
{
    [UnrealEnum("/Script/FinareTests.ETestCodecEnum", "ETestCodecEnum")]
    private readonly record struct TestCodecEnum(long Value) : IUnrealEnumValue;

    [UnrealStruct("/Script/FinareTests.FStruct1", "FStruct1")]
    private readonly record struct Struct1(
        [property: UnrealStructField(0, "Id")] int Id);

    [UnrealStruct("/Script/FinareTests.FStruct3", "FStruct3")]
    private readonly record struct Struct3(
        [property: UnrealStructField(0, "Arr")] IReadOnlyList<int> Arr,
        [property: UnrealStructField(1, "S")] string S,
        [property: UnrealStructField(2, "X")] int X);

    [UnrealStruct("/Script/FinareTests.FStruct4Pod", "FStruct4Pod")]
    private readonly record struct Struct4Pod(
        [property: UnrealStructField(0, "A")] float A,
        [property: UnrealStructField(1, "B")] float B,
        [property: UnrealStructField(2, "C")] float C,
        [property: UnrealStructField(3, "D")] float D);

    [UnrealStruct("/Script/FinareTests.FStructNested", "FStructNested")]
    private readonly record struct StructNested(
        [property: UnrealStructField(0, "Inner")] Struct3 Inner,
        [property: UnrealStructField(1, "Tag")] TestCodecEnum Tag);

    [UnrealStruct("/Script/FinareTests.FStruct9", "FStruct9")]
    private readonly record struct Struct9(
        [property: UnrealStructField(0, "F0")] int F0,
        [property: UnrealStructField(1, "F1")] int F1,
        [property: UnrealStructField(2, "F2")] int F2,
        [property: UnrealStructField(3, "F3")] int F3,
        [property: UnrealStructField(4, "F4")] int F4,
        [property: UnrealStructField(5, "F5")] int F5,
        [property: UnrealStructField(6, "F6")] int F6,
        [property: UnrealStructField(7, "F7")] int F7,
        [property: UnrealStructField(8, "F8")] string F8);

    [UnrealStruct("/Script/FinareTests.FRecursiveDepth", "FRecursiveDepth")]
    private readonly record struct RecursiveNode(
        [property: UnrealStructField(0, "Next")] IReadOnlyList<RecursiveNode> Next);

    [Fact]
    public void CompiledStructsRoundTripAcrossAritiesAndNestedTypes()
    {
        Span<byte> arena = stackalloc byte[4096];

        // Arity 1
        var s1 = new Struct1(42);
        int bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(s1, arena, ref bytes, out UnrealNativeValueV3 c1, out var cap1));
        Assert.Equal(UnrealNativeCapabilitiesV3.FixedScalars | UnrealNativeCapabilitiesV3.Structs, cap1);
        Assert.True(UnrealNativeValueCodecV3.TryDecode(c1, arena, bytes, out Struct1 d1));
        Assert.Equal(s1, d1);

        // Arity 3 with nested array + string + int (matches PuertsTestStruct shape)
        var s3 = new Struct3([1, 2, 3], "hello-wave3", 99);
        bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(s3, arena, ref bytes, out UnrealNativeValueV3 c3, out var cap3));
        Assert.True(cap3.HasFlag(UnrealNativeCapabilitiesV3.Structs));
        Assert.True(cap3.HasFlag(UnrealNativeCapabilitiesV3.Containers));
        Assert.True(cap3.HasFlag(UnrealNativeCapabilitiesV3.Utf8Text));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(c3, arena, bytes, out Struct3 d3));
        Assert.Equal(s3.X, d3.X);
        Assert.Equal(s3.S, d3.S);
        Assert.Equal(s3.Arr, d3.Arr);

        // Arity 4 POD floats
        var s4 = new Struct4Pod(1.25f, -2.5f, 3.75f, 4.0f);
        bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(s4, arena, ref bytes, out UnrealNativeValueV3 c4, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(c4, arena, bytes, out Struct4Pod d4));
        Assert.Equal(s4, d4);

        // Nested struct + enum
        var nested = new StructNested(s3, new TestCodecEnum(7));
        bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(nested, arena, ref bytes, out UnrealNativeValueV3 cn, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(cn, arena, bytes, out StructNested dn));
        Assert.Equal(nested.Tag, dn.Tag);
        Assert.Equal(nested.Inner.S, dn.Inner.S);
        Assert.Equal(nested.Inner.Arr, dn.Inner.Arr);

        // Arity 9 (>8 GeneralStructCodec fallback)
        var s9 = new Struct9(0, 1, 2, 3, 4, 5, 6, 7, "nine");
        bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(s9, arena, ref bytes, out UnrealNativeValueV3 c9, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(c9, arena, bytes, out Struct9 d9));
        Assert.Equal(s9, d9);
    }

    [Fact]
    public void TypedContainersAndInlineFixedValuesRoundTrip()
    {
        Span<byte> arena = stackalloc byte[4096];

        // Set<UnrealName>
        IReadOnlySet<UnrealName> names = new HashSet<UnrealName> { new("Alpha"), new("Beta") };
        int bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(names, arena, ref bytes, out UnrealNativeValueV3 setCell, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(setCell, arena, bytes, out IReadOnlySet<UnrealName> decodedNames));
        Assert.Equal(2, decodedNames.Count);
        Assert.Contains(new UnrealName("Alpha"), decodedNames);

        // Dictionary<string, int>
        IReadOnlyDictionary<string, int> map = new Dictionary<string, int> { ["k1"] = 10, ["k2"] = 20 };
        bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(map, arena, ref bytes, out UnrealNativeValueV3 mapCell, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(mapCell, arena, bytes, out IReadOnlyDictionary<string, int> decodedMap));
        Assert.Equal(20, decodedMap["k2"]);

        // Vector, Rotator, Transform
        var vec = new UnrealVector(1.0, 2.0, 3.0);
        Assert.True(UnrealNativeFixedValueCodecV3.TryEncode(vec, out UnrealNativeValueV3 fixedVec));
        Assert.True(UnrealNativeFixedValueCodecV3.TryDecode(fixedVec, out UnrealVector decodedVec));
        Assert.Equal(vec, decodedVec);

        var rot = new UnrealRotator(10.0, 20.0, 30.0);
        Assert.True(UnrealNativeFixedValueCodecV3.TryEncode(rot, out UnrealNativeValueV3 fixedRot));
        Assert.True(UnrealNativeFixedValueCodecV3.TryDecode(fixedRot, out UnrealRotator decodedRot));
        Assert.Equal(rot, decodedRot);

        var xform = new UnrealTransform(new UnrealQuaternion(0, 0, 0, 1), vec, new UnrealVector(2, 2, 2));
        bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(xform, arena, ref bytes, out UnrealNativeValueV3 xfCell, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(xfCell, arena, bytes, out UnrealTransform decodedXf));
        Assert.Equal(xform, decodedXf);

        // Inline scalars in fixed codec
        Assert.True(UnrealNativeFixedValueCodecV3.TryEncode(123L, out UnrealNativeValueV3 fixedI64));
        Assert.True(UnrealNativeFixedValueCodecV3.TryDecode(fixedI64, out long dI64));
        Assert.Equal(123L, dI64);
        Assert.True(UnrealNativeFixedValueCodecV3.TryEncode(2.5, out UnrealNativeValueV3 fixedF64));
        Assert.True(UnrealNativeFixedValueCodecV3.TryDecode(fixedF64, out double dF64));
        Assert.Equal(2.5, dF64);
    }

    [Fact]
    public void CompiledCodecValidationMatchesContract()
    {
        Span<byte> arena = stackalloc byte[4096];

        // Wrong TypeId & wrong field count
        int bytes = 0;
        var s1 = new Struct1(5);
        Assert.True(UnrealNativeValueCodecV3.TryEncode(s1, arena, ref bytes, out UnrealNativeValueV3 cell, out _));
        var badTypeId = cell;
        badTypeId.TypeId ^= 1;
        Assert.False(UnrealNativeValueCodecV3.TryDecode(badTypeId, arena, bytes, out Struct1 _));
        var badCount = cell;
        badCount.Payload2 = 2;
        Assert.False(UnrealNativeValueCodecV3.TryDecode(badCount, arena, bytes, out Struct1 _));

        // Out-of-bounds / truncated arena
        Assert.False(UnrealNativeValueCodecV3.TryDecode(cell, arena, bytes - 1, out Struct1 _));
        Span<byte> tiny = stackalloc byte[8];
        int tinyBytes = 0;
        Assert.False(UnrealNativeValueCodecV3.TryEncode(s1, tiny, ref tinyBytes, out _, out _));

        // Null array element rejected
        IReadOnlyList<string> withNull = ["ok", null!];
        bytes = 0;
        Assert.False(UnrealNativeValueCodecV3.TryEncode(withNull, arena, ref bytes, out _, out _));

        // Duplicate UnrealName in Set ("None" == "") rejected
        IReadOnlySet<UnrealName> dupNames = new HashSet<UnrealName> { new("None"), new("") };
        bytes = 0;
        Assert.False(UnrealNativeValueCodecV3.TryEncode(dupNames, arena, ref bytes, out _, out _));

        // Recursion depth > 16 rejected on decode
        var node = new RecursiveNode([]);
        for (int i = 0; i < 18; i++)
        {
            node = new RecursiveNode([node]);
        }
        byte[] largeArena = new byte[128 * 1024];
        bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(node, largeArena, ref bytes, out UnrealNativeValueV3 deepCell, out _));
        Assert.False(UnrealNativeValueCodecV3.TryDecode(deepCell, largeArena, bytes, out RecursiveNode _));
    }

    [Fact]
    public void CompiledStructCodecDoesNotRootCollectibleAssembly()
    {
        WeakReference typeRef = RunInCollectibleAlc();
        for (int i = 0; i < 10 && typeRef.IsAlive; i++)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
            GC.Collect();
        }
        Assert.False(typeRef.IsAlive, "Compiled struct codec retained a reference to an unloaded collectible dynamic assembly.");
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference RunInCollectibleAlc()
    {
        AssemblyBuilder asm = AssemblyBuilder.DefineDynamicAssembly(
            new AssemblyName("FinareDynamicStructTest"),
            AssemblyBuilderAccess.RunAndCollect);
        Type structType = EmitDynamicStruct(asm);
        ExerciseDynamicStruct(structType);
        return new WeakReference(structType, trackResurrection: false);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void ExerciseDynamicStruct(Type structType)
    {
        Assert.True(UnrealNativeValueCodecV3.TryCreateResultDescriptor(structType, out _, out _));
        object instance = Activator.CreateInstance(structType, 77)!;
        Span<byte> arena = stackalloc byte[512];
        int bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncodeObject(instance, structType, arena, ref bytes, out UnrealNativeValueV3 cell, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecodeObject(structType, cell, arena, bytes, out object? decoded));
        Assert.Equal(77, structType.GetProperty("Value")!.GetValue(decoded));

        MethodInfo genericDesc = typeof(UnrealNativeValueCodecV3)
            .GetMethods(BindingFlags.Public | BindingFlags.Static)
            .First(m => m.Name == "TryCreateResultDescriptor" && m.IsGenericMethodDefinition)
            .MakeGenericMethod(structType);
        object?[] descArgs = [null, null];
        Assert.True((bool)genericDesc.Invoke(null, descArgs)!);

        MethodInfo genericEncode = typeof(UnrealCompiledCodecTests)
            .GetMethod(nameof(RoundTripGeneric), BindingFlags.NonPublic | BindingFlags.Static)!
            .MakeGenericMethod(structType);
        genericEncode.Invoke(null, [instance]);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void RoundTripGeneric<T>(T value)
    {
        Span<byte> arena = stackalloc byte[512];
        int bytes = 0;
        Assert.True(UnrealNativeValueCodecV3.TryEncode(value, arena, ref bytes, out UnrealNativeValueV3 cell, out _));
        Assert.True(UnrealNativeValueCodecV3.TryDecode(cell, arena, bytes, out T decoded));
        Assert.Equal(value, decoded);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static Type EmitDynamicStruct(AssemblyBuilder asm)
    {
        ModuleBuilder mod = asm.DefineDynamicModule("DynamicStructMod");
        TypeBuilder tb = mod.DefineType(
            "DynamicUnrealStruct",
            TypeAttributes.Public | TypeAttributes.Sealed | TypeAttributes.SequentialLayout,
            typeof(ValueType));
        var structAttrCtor = typeof(UnrealStructAttribute).GetConstructor([typeof(string), typeof(string)])!;
        tb.SetCustomAttribute(new CustomAttributeBuilder(structAttrCtor, ["/Script/Dynamic.FDynamicStruct", "FDynamicStruct"]));

        FieldBuilder field = tb.DefineField("_value", typeof(int), FieldAttributes.Private);
        ConstructorBuilder ctor = tb.DefineConstructor(
            MethodAttributes.Public,
            CallingConventions.Standard,
            [typeof(int)]);
        ILGenerator cil = ctor.GetILGenerator();
        cil.Emit(OpCodes.Ldarg_0);
        cil.Emit(OpCodes.Ldarg_1);
        cil.Emit(OpCodes.Stfld, field);
        cil.Emit(OpCodes.Ret);

        PropertyBuilder prop = tb.DefineProperty("Value", PropertyAttributes.None, typeof(int), null);
        var fieldAttrCtor = typeof(UnrealStructFieldAttribute).GetConstructor([typeof(int), typeof(string)])!;
        prop.SetCustomAttribute(new CustomAttributeBuilder(fieldAttrCtor, [0, "Value"]));
        MethodBuilder getter = tb.DefineMethod(
            "get_Value",
            MethodAttributes.Public | MethodAttributes.SpecialName | MethodAttributes.HideBySig,
            typeof(int),
            Type.EmptyTypes);
        ILGenerator gil = getter.GetILGenerator();
        gil.Emit(OpCodes.Ldarg_0);
        gil.Emit(OpCodes.Ldfld, field);
        gil.Emit(OpCodes.Ret);
        prop.SetGetMethod(getter);

        return tb.CreateType()!;
    }
}

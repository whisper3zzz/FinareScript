using Finare.Unreal;
using Xunit;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealDirectThunkGeneratorTests
{
    [Fact]
    public void EmitsExpandedFixedAndDirectArenaDispatchersWithOverflowGuard()
    {
        var manifest = new UnrealReflectionManifest(
            UnrealReflectionManifest.CurrentSchemaVersion,
            new UnrealEngineIdentity(5, 8, 4, "//UE5/Release-5.8"),
            ["Test"],
            [
                new UnrealReflectedType(
                    "/Script/Test.DirectActor",
                    "DirectActor",
                    "ADirectActor",
                    "Test",
                    UnrealReflectedTypeKind.Class,
                    BaseTypePath: "/Script/Engine.Actor",
                    Traits: new UnrealTypeTraits(false, false),
                    Properties:
                    [
                        new UnrealReflectedProperty(
                            "/Script/Test.DirectActor:Score",
                            "Score",
                            new UnrealTypeReference(UnrealValueKind.Int64, "int64"),
                            new UnrealPropertyAccess(true, true, false, UnrealNativeAccess.Public)),
                        new UnrealReflectedProperty(
                            "/Script/Test.DirectActor:Title",
                            "Title",
                            new UnrealTypeReference(UnrealValueKind.String, "FString"),
                            new UnrealPropertyAccess(true, true, false, UnrealNativeAccess.Public)),
                        new UnrealReflectedProperty(
                            "/Script/Test.DirectActor:Facing",
                            "Facing",
                            new UnrealTypeReference(UnrealValueKind.Struct, "FRotator", TypePath: "/Script/CoreUObject.Rotator"),
                            new UnrealPropertyAccess(true, true, false, UnrealNativeAccess.Public)),
                    ],
                    Functions:
                    [
                        new UnrealReflectedFunction(
                            "/Script/Test.DirectActor:EchoString",
                            "EchoString",
                            new UnrealTypeReference(UnrealValueKind.String, "FString"),
                            [
                                new UnrealReflectedParameter(
                                    "Input",
                                    new UnrealTypeReference(UnrealValueKind.String, "FString"),
                                    UnrealParameterDirection.Input),
                            ],
                            new UnrealFunctionTraits(false, false, true, UnrealNativeAccess.Public)),
                        new UnrealReflectedFunction(
                            "/Script/Test.DirectActor:AddDouble",
                            "AddDouble",
                            new UnrealTypeReference(UnrealValueKind.Float64, "double"),
                            [
                                new UnrealReflectedParameter("A", new UnrealTypeReference(UnrealValueKind.Float64, "double"), UnrealParameterDirection.Input),
                                new UnrealReflectedParameter("B", new UnrealTypeReference(UnrealValueKind.Float64, "double"), UnrealParameterDirection.Input),
                            ],
                            new UnrealFunctionTraits(false, false, true, UnrealNativeAccess.Public)),
                        new UnrealReflectedFunction(
                            "/Script/Test.DirectActor:RotateBy",
                            "RotateBy",
                            new UnrealTypeReference(UnrealValueKind.Struct, "FRotator", TypePath: "/Script/CoreUObject.Rotator"),
                            [
                                new UnrealReflectedParameter("Delta", new UnrealTypeReference(UnrealValueKind.Struct, "FRotator", TypePath: "/Script/CoreUObject.Rotator"), UnrealParameterDirection.Input),
                            ],
                            new UnrealFunctionTraits(false, false, true, UnrealNativeAccess.Public)),
                        new UnrealReflectedFunction(
                            "/Script/Test.DirectActor:MoveTransform",
                            "MoveTransform",
                            new UnrealTypeReference(UnrealValueKind.Struct, "FTransform", TypePath: "/Script/CoreUObject.Transform"),
                            [
                                new UnrealReflectedParameter("Xform", new UnrealTypeReference(UnrealValueKind.Struct, "FTransform", TypePath: "/Script/CoreUObject.Transform"), UnrealParameterDirection.Input),
                            ],
                            new UnrealFunctionTraits(false, false, true, UnrealNativeAccess.Public)),
                    ],
                    HeaderPath: "DirectActor.h"),
            ]);

        UnrealNativeThunkGenerationResult result = new UnrealNativeThunkGenerator().Generate(manifest);
        Assert.Empty(result.Diagnostics);

        // Expanded InvokeFixed includes double & FRotator
        Assert.Contains("EFinareNativeValueKind::Float64", result.Source, StringComparison.Ordinal);
        Assert.Contains("EFinareNativeValueKind::Rotator3", result.Source, StringComparison.Ordinal);
        Assert.Contains("TypedTarget->AddDouble(Argument0, Argument1)", result.Source, StringComparison.Ordinal);
        Assert.Contains("TypedTarget->RotateBy(Argument0)", result.Source, StringComparison.Ordinal);

        // Direct-arena dispatchers bypass ProcessEvent and UFunction::Invoke
        Assert.Contains("UE::Finare::Generated::ReadPropertyDirect(", result.Source, StringComparison.Ordinal);
        Assert.Contains("UE::Finare::Generated::WritePropertyDirect(", result.Source, StringComparison.Ordinal);
        Assert.Contains("UE::Finare::Generated::InvokeDirect(", result.Source, StringComparison.Ordinal);
        Assert.Contains("DirectEncodeUtf8(ReturnValue, EFinareNativeValueKind::String", result.Source, StringComparison.Ordinal);
        Assert.Contains("DirectEncodeTransform(ReturnValue", result.Source, StringComparison.Ordinal);
        // Single-execution BufferTooSmall handoff guard
        Assert.Contains("OutOverflowReturnValue = FFinareValue::FromString(ReturnValue); bOutBufferTooSmall = true; bOutHandled = true; return true;", result.Source, StringComparison.Ordinal);
        Assert.DoesNotContain("ProcessEvent", result.Source, StringComparison.Ordinal);
    }
}

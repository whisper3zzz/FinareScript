using Finare.Unreal;

namespace Finare.Tests;

[Trait("Category", "Unreal")]
public sealed class UnrealCoreTypesMathTests
{
    [Fact]
    public void VectorOperatorsAndHelpersComputeExpectedValues()
    {
        var a = new UnrealVector(1.0, 2.0, 3.0);
        var b = new UnrealVector(4.0, -5.0, 6.0);

        Assert.Equal(new UnrealVector(5.0, -3.0, 9.0), a + b);
        Assert.Equal(new UnrealVector(-3.0, 7.0, -3.0), a - b);
        Assert.Equal(new UnrealVector(-1.0, -2.0, -3.0), -a);
        Assert.Equal(new UnrealVector(2.5, 5.0, 7.5), a * 2.5);
        Assert.Equal(new UnrealVector(2.5, 5.0, 7.5), 2.5 * a);
        Assert.Equal(new UnrealVector(0.5, 1.0, 1.5), a / 2.0);

        Assert.Equal(14.0, a.LengthSquared, 10);
        Assert.Equal(Math.Sqrt(14.0), a.Length, 10);
        Assert.Equal(12.0, UnrealVector.Dot(a, b), 10);
        Assert.Equal(
            new UnrealVector(27.0, 6.0, -13.0),
            UnrealVector.Cross(a, b));
        Assert.Equal(67.0, UnrealVector.DistanceSquared(a, b), 10);
        Assert.Equal(Math.Sqrt(67.0), UnrealVector.Distance(a, b), 10);

        var unit = new UnrealVector(3.0, 4.0, 0.0).Normalize();
        Assert.Equal(0.6, unit.X, 10);
        Assert.Equal(0.8, unit.Y, 10);
        Assert.Equal(0.0, unit.Z, 10);
        Assert.Equal(UnrealVector.Zero, UnrealVector.Zero.Normalize());
        Assert.Equal(UnrealVector.Zero, new UnrealVector(1e-9, 0.0, 0.0).Normalize());
    }

    [Fact]
    public void RotatorOperatorsComputeExpectedValues()
    {
        var a = new UnrealRotator(10.0, 20.0, 30.0);
        var b = new UnrealRotator(-5.0, 15.0, 2.5);

        Assert.Equal(new UnrealRotator(5.0, 35.0, 32.5), a + b);
        Assert.Equal(new UnrealRotator(15.0, 5.0, 27.5), a - b);
        Assert.Equal(new UnrealRotator(-10.0, -20.0, -30.0), -a);
        Assert.Equal(new UnrealRotator(20.0, 40.0, 60.0), a * 2.0);
        Assert.Equal(new UnrealRotator(20.0, 40.0, 60.0), 2.0 * a);
    }
}

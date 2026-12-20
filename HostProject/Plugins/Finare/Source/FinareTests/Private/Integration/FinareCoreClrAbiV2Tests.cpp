#include "Misc/AutomationTest.h"

#include "FinareCoreClrHost.h"
#include "FinareHostApiV2.h"
#include "FinareInvocationBridge.h"
#include "FinareNativeTransport.h"
#include "FinareObjectRegistry.h"
#include "Misc/ScopeExit.h"
#include "UObject/Package.h"

#if WITH_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FFinareCoreClrAbiV2Test,
	"Finare.Integration.CoreClrLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FFinareCoreClrAbiV2Test::RunTest(const FString& Parameters)
{
	FFinareCoreClrHost& Host = FFinareCoreClrHost::Get();
	const bool bInitialized = Host.Initialize();
	TestTrue(TEXT("CoreCLR initialized via single GetManagedEntryApiV2 bootstrap"), bInitialized);
	TestTrue(TEXT("CoreCLR host state is Ready"), Host.IsReady());
	if (!bInitialized)
	{
		AddError(FString::Printf(TEXT("CoreCLR LastError: %s"), *Host.GetLastError()));
		return false;
	}

	UObject* DummyHost = GetTransientPackage();
	FFinareObjectRegistry Registry(*DummyHost);
	FFinareInvocationBridge Bridge(Registry);
	FFinareNativeBridgeContext* Context = new FFinareNativeBridgeContext(Bridge);
	ON_SCOPE_EXIT
	{
		Context->Detach();
		Context->Release();
	};

	const int32 WorldsBefore = Host.GetManagedWorldCount();
	constexpr uint64 TestWorldId = 0x46494E4152455632ull;
	FString Error;
	const bool bCreated = Host.CreateManagedWorld(TestWorldId, Context, Finare_GetHostApiV2(), Error);
	TestTrue(TEXT("CreateManagedWorld succeeds with HostApiV2"), bCreated);
	if (!bCreated)
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Managed world count incremented"), Host.GetManagedWorldCount(), WorldsBefore + 1);

	const bool bDestroyed = Host.DestroyManagedWorld(TestWorldId, Error);
	TestTrue(TEXT("DestroyManagedWorld succeeds"), bDestroyed);
	if (!bDestroyed)
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Managed world count restored"), Host.GetManagedWorldCount(), WorldsBefore);
	return true;
}

#endif

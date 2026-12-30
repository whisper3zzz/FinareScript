#pragma once

#include "CoreMinimal.h"
#include "FinareNativeObjectRegistry.h"

struct FFinareObjectApi;

namespace UE::Finare::HostAbi::Internal
{
	void PopulateNativeObjectApi(FFinareObjectApi& OutApi);
}

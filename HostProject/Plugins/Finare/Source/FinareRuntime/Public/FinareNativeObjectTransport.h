#pragma once

#include "CoreMinimal.h"
#include "FinareNativeObjectRegistry.h"

struct FFinareObjectApiV2;

namespace UE::Finare::HostAbiV2::Internal
{
	void PopulateNativeObjectApiV2(FFinareObjectApiV2& OutApi);
}

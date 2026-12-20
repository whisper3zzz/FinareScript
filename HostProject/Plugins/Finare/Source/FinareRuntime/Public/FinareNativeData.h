#pragma once

#include "CoreMinimal.h"

using FFinareMemoryCallback = void (*)(void* UserData, void* Data, int32 Count);

/** Borrow callbacks cannot reenter UE and invalidate their own storage. */
FINARERUNTIME_API bool Finare_IsNativeMemoryBorrowed();
FINARERUNTIME_API bool Finare_WithNativeMemory(void* Data, int32 Count, uint32 ElementSize, FFinareMemoryCallback Callback, void* UserData);

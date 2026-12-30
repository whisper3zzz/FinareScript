#pragma once

#include "FinareNativeTransport.h"

// Shared module-internal codecs for forward calls and reverse callback frames.
namespace UE::Finare::NativeTransport::Private
{
	FINARERUNTIME_API bool DecodeNativeValue(const FFinareNativeValue&, const FFinareNativeCallFrame&,
	                                     uint32 EntryByteCount, FFinareValue&, uint32 Depth = 0);
	FINARERUNTIME_API bool EncodeNativeValue(const FFinareValue&, FFinareNativeCallFrame&,
	                                     FFinareNativeValue&, uint32& ByteCursor, uint32 Depth = 0);
}

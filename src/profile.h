#pragma once

// Thin wrapper so the engine builds with or without Tracy.
#if defined(FVE_TRACY)
#include <tracy/Tracy.hpp>
#define FVE_ZONE(name) ZoneScopedN(name)
#define FVE_FRAME_MARK() FrameMark
#else
#define FVE_ZONE(name)
#define FVE_FRAME_MARK()
#endif

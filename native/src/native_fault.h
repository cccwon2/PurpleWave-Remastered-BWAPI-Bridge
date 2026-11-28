#pragma once
#include "native_fault_layout.h"

namespace native_fault {
#ifdef PLUTO_NATIVE_FAULT_DIAGNOSTICS
bool initialize(const wchar_t* directory) noexcept;
void modules() noexcept;
Phase phase(Phase value) noexcept;
void frame(int value) noexcept;
// For the synthetic test executable only. Production leaves the pinned DLL
// and handler registered until process exit; nothing is unloaded mid-game.
void shutdown_for_test() noexcept;
#else
inline bool initialize(const wchar_t*) noexcept{return false;}
inline void modules() noexcept{}
inline Phase phase(Phase) noexcept{return Phase::outside_bridge;}
inline void frame(int) noexcept{}
#endif
}

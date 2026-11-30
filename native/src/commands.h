#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
using Packet=std::vector<uint8_t>;
size_t legacy_command_size(const uint8_t* bytes,size_t available);
// Convert the old 16-bit unit handles into SCR's 32-bit command format.
// Skips individual commands whose handles fail to resolve (expired/null) so one
// bad Attack_Unit target cannot drop the rest of the frame. When non-null,
// *skipped_expired counts those drops.
std::vector<Packet> translate_commands(const uint8_t* bytes,size_t length,const std::function<uint32_t(uint16_t)>& unit,
                                       int* skipped_expired = nullptr);

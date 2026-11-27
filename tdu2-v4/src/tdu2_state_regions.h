// tdu2 - native renderer v2: the XDK device's state shadow, as Xenos register ranges
// (docs/NATIVE_RENDERER_V2.md, phase 0/1). Shared by the recorder (game side, reading the
// device in guest memory) and the GPU decoder's verification dump (register file), which
// checksum each range per draw.
#pragma once

#include <cstdint>

namespace tdu2::state {

struct Region {
  const char* name;
  uint32_t first_register;
  uint32_t count;           // registers (dwords)
  uint32_t device_offset;   // bytes from the device
};

// The context register runs follow each other in the device; their lengths come from the
// distance to the next run (the draw's flush writes each run from its device offset).
inline constexpr Region kRegions[] = {
    {"vs_consts", 0x4000, 1024, 1920},
    {"ps_consts", 0x4400, 1024, 6016},
    {"fetch", 0x4800, 192, 1152},
    {"bool_loop", 0x4900, 40, 10112},
    {"ctx2000", 0x2000, 18, 10368},
    {"ctx2100", 0x2100, 21, 10444},
    {"ctx2180", 0x2180, 5, 10528},
    {"ctx2200", 0x2200, 12, 10548},
    {"ctx2280", 0x2280, 21, 10596},
    {"ctx2300", 0x2300, 38, 10680},
    {"ctx2380", 0x2380, 12, 10832},
};

// FNV-1a over the register values (as numbers, so either byte order of storage gives the same).
inline uint32_t Hash(const uint32_t* values, uint32_t count) {
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < count; ++i) {
    hash = (hash ^ values[i]) * 16777619u;
  }
  return hash;
}

}  // namespace tdu2::state

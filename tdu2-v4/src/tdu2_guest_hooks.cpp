// tdu2 - bodies of the mid-asm hooks in config/testdrive2_dll_hooks.toml.
// Compiled into the game module (tdu2_TestDrive2_DLL), whose generated code calls them.
//
// Entry probes: per probed guest function, calls per frame (frames counted at
// probe 0, the present) and the most frequent callers (lr), logged every 5 s.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/system/d3d_draw.h>

namespace {

#include "tdu2_probes.inc"

struct Probe {
  std::atomic<uint64_t> calls{0};
  std::mutex mutex;
  std::unordered_map<uint32_t, uint64_t> callers;
  // The latest call's r3-r8 (identifying arguments).
  uint32_t args[6] = {};
};

std::array<Probe, kProbeAddresses.size()> g_probes;
// XDK clear markers: written, and skipped for want of command buffer room.
std::atomic<uint64_t> g_clear_markers{0}, g_clear_markers_skipped{0};
std::mutex g_log_mutex;
std::chrono::steady_clock::time_point g_last_log = std::chrono::steady_clock::now();
uint64_t g_last_frames = 0;

// Frames are the guest's swaps (VdSwap).
void LogProbes() {
  const uint64_t swaps = rex::kernel::xboxkrnl::GetGuestSwapCount();
  const uint64_t frames = swaps - g_last_frames;
  g_last_frames = swaps;
  REXLOG_INFO("TDU2 XDK clear markers: {:.1f}/frame written, {:.1f}/frame skipped",
              frames ? double(g_clear_markers.exchange(0)) / frames : 0.0,
              frames ? double(g_clear_markers_skipped.exchange(0)) / frames : 0.0);
  for (size_t i = 0; i < g_probes.size(); ++i) {
    std::vector<std::pair<uint32_t, uint64_t>> rows;
    {
      std::lock_guard lock(g_probes[i].mutex);
      rows.assign(g_probes[i].callers.begin(), g_probes[i].callers.end());
      g_probes[i].callers.clear();
    }
    const uint64_t calls = g_probes[i].calls.exchange(0);
    std::sort(rows.begin(), rows.end(), [](auto& a, auto& b) { return a.second > b.second; });
    std::string top;
    for (size_t k = 0; k < rows.size() && k < 8; ++k) {
      top += fmt::format(" {:08X}x{:.1f}", rows[k].first,
                         frames ? double(rows[k].second) / frames : 0.0);
    }
    if (!calls) continue;
    uint32_t args[6];
    {
      std::lock_guard lock(g_probes[i].mutex);
      std::memcpy(args, g_probes[i].args, sizeof(args));
    }
    REXLOG_INFO("TDU2 probe {:08X}: {:.1f} calls/frame over {} frames; args {:08X} {:08X} {:08X} "
                "{:08X} {:08X} {:08X}; callers/frame{}",
                kProbeAddresses[i], frames ? double(calls) / frames : 0.0, frames, args[0],
                args[1], args[2], args[3], args[4], args[5], top);
  }
}

void Record(size_t index, PPCContext& ctx) {
  Probe& probe = g_probes[index];
  probe.calls.fetch_add(1, std::memory_order_relaxed);
  {
    std::lock_guard lock(probe.mutex);
    ++probe.callers[uint32_t(ctx.lr)];
    const uint32_t args[6] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                              ctx.r6.u32, ctx.r7.u32, ctx.r8.u32};
    std::memcpy(probe.args, args, sizeof(args));
  }
  // Whichever probe runs first after 5 s logs the window.
  if ((probe.calls.load(std::memory_order_relaxed) & 255) == 0 && g_log_mutex.try_lock()) {
    const auto now = std::chrono::steady_clock::now();
    if (now - g_last_log >= std::chrono::seconds(5)) {
      g_last_log = now;
      LogProbes();
    }
    g_log_mutex.unlock();
  }
}

}  // namespace

#define TDU2_PROBE(i) \
  void tdu2_probe_##i(PPCContext& ctx, uint8_t* /*base*/) { Record(i, ctx); }

TDU2_PROBE_LIST(TDU2_PROBE)

// XDK clears: markers in the device's command buffer around sub_883BCCB8's quads, so the GPU
// backend clears instead of drawing them in 4x MSAA mode (rex/system/d3d_draw.h kClearMagic).
// Written only where the device itself would write without growing the buffer (its write
// pointer at device+0x30 not past the limit at +0x38; it writes up to dozens of words after
// that check).
namespace {

uint32_t LoadGuest32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, sizeof(value));
  return std::byteswap(value);
}

void StoreGuest32(uint8_t* base, uint32_t address, uint32_t value) {
  value = std::byteswap(value);
  std::memcpy(base + address, &value, sizeof(value));
}

void WriteClearMarker(uint8_t* base, uint32_t device, const uint32_t* words, uint32_t count) {
  uint32_t ptr = LoadGuest32(base, device + 0x30);
  if (ptr > LoadGuest32(base, device + 0x38)) {
    g_clear_markers_skipped.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  g_clear_markers.fetch_add(1, std::memory_order_relaxed);
  // Type-3 NOP of count words.
  StoreGuest32(base, ptr += 4, 0xC0001000u | ((count - 1) << 16));
  for (uint32_t i = 0; i < count; ++i) StoreGuest32(base, ptr += 4, words[i]);
  StoreGuest32(base, device + 0x30, ptr);
}

}  // namespace

void tdu2_xdk_clear_begin(PPCContext& ctx, uint8_t* base) {
  namespace d3d_draw = rex::system::d3d_draw;
  uint32_t words[d3d_draw::kClearMarkerWords] = {};
  words[d3d_draw::kClearWordMagic] = d3d_draw::kClearMagic;
  words[d3d_draw::kClearWordKind] = d3d_draw::kClearBegin;
  words[d3d_draw::kClearWordFlags] = ctx.r4.u32;
  words[d3d_draw::kClearWordX1] = ctx.r6.u32;
  words[d3d_draw::kClearWordY1] = ctx.r7.u32;
  words[d3d_draw::kClearWordX2] = ctx.r8.u32;
  words[d3d_draw::kClearWordY2] = ctx.r9.u32;
  for (uint32_t i = 0; i < 4; ++i) {
    words[d3d_draw::kClearWordColor + i] = LoadGuest32(base, ctx.r10.u32 + 4 * i);
  }
  const float depth = float(ctx.f1.f64);
  std::memcpy(&words[d3d_draw::kClearWordDepth], &depth, sizeof(depth));
  words[d3d_draw::kClearWordStencil] = LoadGuest32(base, ctx.r1.u32 + 92);
  // The device's RB_SURFACE_INFO shadow.
  words[d3d_draw::kClearWordSurfaceInfo] = LoadGuest32(base, ctx.r3.u32 + 10368);
  WriteClearMarker(base, ctx.r3.u32, words, d3d_draw::kClearMarkerWords);
}

void tdu2_xdk_clear_end(PPCContext& ctx, uint8_t* base) {
  namespace d3d_draw = rex::system::d3d_draw;
  const uint32_t words[2] = {d3d_draw::kClearMagic, d3d_draw::kClearEnd};
  WriteClearMarker(base, ctx.r31.u32, words, 2);
}

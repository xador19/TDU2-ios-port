// tdu2 - call probe: who calls a guest function through a pointer.
//
// --tdu2_call_probe=883C5A80,883C7FE8 swaps those functions' entries in the
// game module's indirect-call dispatch table for wrappers that count each
// caller's return address (lr) and first argument (r3), then call the
// original. Logged every few seconds with Log(). Diagnostics only: direct
// calls (bl) bypass the table and are not seen.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging/macros.h>
#include <rex/ppc.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

REXCVAR_DEFINE_STRING(tdu2_call_probe, "", "TDU2",
                      "Diagnostics: comma-separated guest function addresses (hex) whose "
                      "callers through pointers are counted and logged");

namespace tdu2::call_probe {

// TestDrive2_DLL.xex layout (generated/testdrive2_dll/tdu2_pch.h).
constexpr uint64_t kImageBase = 0x88000000ull;
constexpr uint64_t kImageSize = 0x1500000ull;
constexpr uint32_t kCodeBase = 0x881A0000u;
constexpr uint32_t kCodeSize = 0xE83D2Cu;
constexpr size_t kMaxProbes = 8;

struct Probe {
  uint32_t address = 0;
  PPCFunc* original = nullptr;
  std::mutex mutex;
  std::unordered_map<uint32_t, uint64_t> callers;
  std::unordered_map<uint32_t, uint64_t> first_args;
  uint64_t calls = 0;
};

inline std::array<Probe, kMaxProbes>& Probes() {
  static std::array<Probe, kMaxProbes> probes;
  return probes;
}

template <size_t I>
void Wrapper(PPCContext& ctx, uint8_t* base) {
  Probe& probe = Probes()[I];
  {
    std::lock_guard lock(probe.mutex);
    ++probe.callers[uint32_t(ctx.lr)];
    ++probe.first_args[ctx.r3.u32];
    ++probe.calls;
  }
  probe.original(ctx, base);
}

template <size_t... I>
constexpr std::array<PPCFunc*, sizeof...(I)> MakeWrappers(std::index_sequence<I...>) {
  return {&Wrapper<I>...};
}

inline PPCFunc** Slot(uint8_t* membase, uint32_t address) {
  return reinterpret_cast<PPCFunc**>(membase + kImageBase + kImageSize +
                                     uint64_t(address - kCodeBase) * 2);
}

// Installs the probes once the module's table holds their functions; returns
// true once done (call again until then).
inline bool TryInstall(uint8_t* membase) {
  static bool installed = false;
  if (installed) return true;
  const std::string list = REXCVAR_GET(tdu2_call_probe);
  if (list.empty() || !membase) return installed = true;
  std::vector<uint32_t> addresses;
  std::stringstream stream(list);
  for (std::string item; std::getline(stream, item, ',');) {
    if (!item.empty()) addresses.push_back(uint32_t(std::stoul(item, nullptr, 16)));
  }
  static constexpr auto kWrappers = MakeWrappers(std::make_index_sequence<kMaxProbes>());
  for (uint32_t address : addresses) {
    if (address - kCodeBase >= kCodeSize || !*Slot(membase, address)) return false;
  }
  for (size_t i = 0; i < addresses.size() && i < kMaxProbes; ++i) {
    PPCFunc** slot = Slot(membase, addresses[i]);
    Probes()[i].address = addresses[i];
    Probes()[i].original = *slot;
    *slot = kWrappers[i];
    REXLOG_INFO("TDU2 call probe on {:08X}", addresses[i]);
  }
  return installed = true;
}

inline void Log() {
  for (Probe& probe : Probes()) {
    if (!probe.address) continue;
    std::vector<std::pair<uint32_t, uint64_t>> callers, args;
    uint64_t calls;
    {
      std::lock_guard lock(probe.mutex);
      callers.assign(probe.callers.begin(), probe.callers.end());
      args.assign(probe.first_args.begin(), probe.first_args.end());
      calls = probe.calls;
    }
    auto top = [](std::vector<std::pair<uint32_t, uint64_t>>& rows) {
      std::sort(rows.begin(), rows.end(), [](auto& a, auto& b) { return a.second > b.second; });
      std::string text;
      for (size_t i = 0; i < rows.size() && i < 12; ++i) {
        text += fmt::format(" {:08X}x{}", rows[i].first, rows[i].second);
      }
      return text;
    };
    REXLOG_INFO("TDU2 call probe {:08X}: {} calls; lr{}; r3{}", probe.address, calls,
                top(callers), top(args));
  }
}

}  // namespace tdu2::call_probe

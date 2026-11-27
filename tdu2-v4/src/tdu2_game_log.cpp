// tdu2 - the game's own log output (config/testdrive2_dll_hooks_fixed.toml): TDU2's log functions
// format nothing in the retail build; with --tdu2_game_log their format strings and arguments are
// formatted here and written to our log, at most tdu2_game_log_limit times per format string.

#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(tdu2_game_log, false, "TDU2",
                    "Write the game's own log messages (login, network, casino) to the log");
REXCVAR_DEFINE_INT32(tdu2_game_log_limit, 20, "TDU2",
                     "tdu2_game_log: lines written per format string");

namespace {

uint32_t Load32(uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}

// Guest pointers the log is given point at the image, the heaps or the stacks.
bool Readable(uint32_t address) { return address >= 0x40000000u && address < 0xA0000000u; }

std::string GuestString(uint8_t* base, uint32_t address) {
  if (!Readable(address)) return address ? "<bad string>" : "(null)";
  std::string text;
  for (uint32_t i = 0; i < 512; ++i) {
    const char c = char(base[address + i]);
    if (!c) break;
    text += c;
  }
  return text;
}

// Integer argument `index` (0 = r3): r3-r10, then the caller's parameter area at r1 + 80.
uint64_t Arg(PPCContext& ctx, uint8_t* base, uint32_t index) {
  const PPCRegister* gpr[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6,
                              &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  if (index < 8) return gpr[index]->u64;
  const uint32_t slot = ctx.r1.u32 + 80 + 8 * index;
  return uint64_t(Load32(base, slot)) << 32 | Load32(base, slot + 4);
}

// printf with the guest's arguments from `first`.
std::string Format(PPCContext& ctx, uint8_t* base, const std::string& format, uint32_t first) {
  std::string out;
  uint32_t arg = first;
  for (size_t i = 0; i < format.size(); ++i) {
    if (format[i] != '%') {
      out += format[i];
      continue;
    }
    size_t j = i + 1;
    std::string spec = "%";
    while (j < format.size() && std::strchr("-+ #0123456789.", format[j])) spec += format[j++];
    bool wide = false;
    while (j < format.size() && std::strchr("hlLqzjtI", format[j])) {
      if (format[j] == 'l' || format[j] == 'q' || format[j] == 'L') wide = true;
      ++j;
    }
    if (j >= format.size()) break;
    const char conversion = format[j];
    i = j;
    if (conversion == '%') {
      out += '%';
      continue;
    }
    if (arg > 24) break;
    const uint64_t value = Arg(ctx, base, arg++);
    char buffer[128];
    switch (conversion) {
      case 's':
        out += GuestString(base, uint32_t(value));
        continue;
      case 'c':
        out += char(value);
        continue;
      case 'f': case 'F': case 'g': case 'G': case 'e': case 'E': {
        double d;
        std::memcpy(&d, &value, 8);
        std::snprintf(buffer, sizeof(buffer), (spec + conversion).c_str(), d);
        break;
      }
      case 'd': case 'i':
        std::snprintf(buffer, sizeof(buffer), (spec + "lld").c_str(),
                      wide ? (long long)value : (long long)int32_t(value));
        break;
      case 'u': case 'x': case 'X': case 'o':
        std::snprintf(buffer, sizeof(buffer), (spec + "ll" + conversion).c_str(),
                      wide ? (unsigned long long)value : (unsigned long long)uint32_t(value));
        break;
      case 'p':
        std::snprintf(buffer, sizeof(buffer), "%08X", uint32_t(value));
        break;
      default:
        std::snprintf(buffer, sizeof(buffer), "<%%%c>", conversion);
        break;
    }
    out += buffer;
  }
  return out;
}

void Emit(PPCContext& ctx, uint8_t* base, uint32_t format_address, uint32_t first,
          const char* channel) {
  if (!REXCVAR_GET(tdu2_game_log) || !Readable(format_address)) return;
  static std::mutex mutex;
  static std::unordered_map<uint32_t, uint32_t> counts;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (int32_t(++counts[format_address]) > REXCVAR_GET(tdu2_game_log_limit)) return;
  }
  std::string text = Format(ctx, base, GuestString(base, format_address), first);
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
  REXLOG_INFO("GAME {} (lr {:08X}): {}", channel, uint32_t(ctx.lr), text);
  // The login's proxy step (sub_88B26E30) asks the online manager (*0x89084ED4) to connect
  // through its vtable slot 13: which function that is (docs/CASINO.md).
  if (uint32_t(ctx.lr) == 0x88B26E78) {
    const uint32_t manager = Load32(base, 0x89084ED4);
    const uint32_t vtable = Readable(manager) ? Load32(base, manager) : 0;
    REXLOG_INFO("GAME login: online manager {:08X} vtable {:08X} slot 13 {:08X} state {}",
                manager, vtable, Readable(vtable) ? Load32(base, vtable + 52) : 0,
                Readable(manager) ? Load32(base, manager + 96) : 0);
  }
}

}  // namespace

// sub_885F04B8(logger, level, category, format, ...).
void tdu2_game_log_channel(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_game_log)) return;
  char channel[32];
  std::snprintf(channel, sizeof(channel), "L%u/C%X", ctx.r4.u32, ctx.r5.u32);
  Emit(ctx, base, ctx.r6.u32, 4, channel);
}

// sub_88534640(format, ...).
void tdu2_game_log_printf(PPCContext& ctx, uint8_t* base) {
  Emit(ctx, base, ctx.r3.u32, 1, "printf");
}

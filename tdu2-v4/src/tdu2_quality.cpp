// tdu2 - the game's own distance and detail options (docs/QUALITY.md). The developers' option
// parser (registered in sub_88F3E870) hands each option's handler a record, r4, with the value at
// +232 (float) or +228 (int). The hooks at the handlers' entries log the game's values and scale
// them with the options below.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>

#include <fmt/format.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#include <mach/mach.h>
#include <mach/mach_vm.h>
#define TDU2_TEST_MEMORY_SEARCH 1
#endif
#endif
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_DOUBLE(tdu2_quality_z_far, 1.0, "TDU2", "Scale of the far clip distance (SET_Z_FAR)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_lod_factor, 1.0, "TDU2",
                      "Scale of the global level-of-detail factor (SET_GLOBAL_LOD_FACTOR)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_car_lod, 1.0, "TDU2", "Scale of the cars' level of detail (CAR_LOD_SCALE)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_block_near, 1.0, "TDU2",
                      "Scale of the ultra-near and near block sizes");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_block_far, 1.0, "TDU2", "Scale of the far block size");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_mass_instances, 1.0, "TDU2",
                      "Scale of the visible mass instances (MASSINSTANCE_VIS_MAX)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_ground_count, 1.0, "TDU2",
                      "Scale of the ground cover elements per block (NBELTULTRANEAR, NBELTNEAR, "
                      "NBELTFAR)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_distance, 1.0, "TDU2",
                      "Render distance of the world's objects, a multiple of the game's (live)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_visible_radius, 1.0, "TDU2",
                      "Scale of MAP_LOD_ALWAYS_VISIBLE_RADIUS: objects larger than it stay drawn "
                      "beyond their last level of detail");
REXCVAR_DEFINE_INT32(tdu2_quality_sectors, 0, "TDU2",
                     "SETDEFNBSECTORS, 1 to 5 (0 = the game's)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_max_instances, 1.0, "TDU2",
                      "Scale of the instance and hierarchy node limits (SETNBMAXINSTANCE, "
                      "SETNBMAXHIERNODE)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_shadow_distance, 1.0, "TDU2",
                      "Scale of the shadow configurations' distance (SET_SHADOW_CONFIG_MAX_CAST_DIST)");
REXCVAR_DEFINE_INT32(tdu2_quality_selector_test, 0, "TDU2",
                     "Diagnostics: from this many seconds after the first object, switch off one "
                     "level of detail selector every 10 s, to see what each one draws (0: off)");
REXCVAR_DEFINE_DOUBLE(tdu2_quality_object_distance, 2.0, "TDU2",
                      "Draw distance of the map's objects (poles, lights, buildings, trees): a "
                      "multiple of the game's, applied to the selectors' factor (live)");
REXCVAR_DEFINE_BOOL(tdu2_stream_log, false, "TDU2",
                    "Diagnostics: log the world's sector and block loading and the camera "
                    "position, to line up with what pops in (F2 logs a marker)");

namespace {

uint32_t Load32(uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}
void Store32(uint8_t* base, uint32_t address, uint32_t value) {
  value = __builtin_bswap32(value);
  std::memcpy(base + address, &value, 4);
}

// The record may be handed over again: a value we wrote scales from what it replaced.
struct Last {
  uint32_t in = 0, out = 0;
  bool set = false;
};
std::mutex mutex;
std::map<const char*, Last> last;

uint32_t Original(const char* name, uint32_t value) {
  auto it = last.find(name);
  return it != last.end() && it->second.set && it->second.out == value ? it->second.in : value;
}

void ScaleFloat(const char* name, uint8_t* base, uint32_t record, double scale) {
  std::lock_guard<std::mutex> lock(mutex);
  const uint32_t address = record + 232;
  const uint32_t bits = Original(name, Load32(base, address));
  float value, scaled;
  std::memcpy(&value, &bits, 4);
  scaled = float(value * scale);
  uint32_t out;
  std::memcpy(&out, &scaled, 4);
  Store32(base, address, out);
  last[name] = {bits, out, true};
  REXLOG_INFO("TDU2 quality: {} {} x {} = {}", name, value, scale, scaled);
}

void ScaleInt(const char* name, uint8_t* base, uint32_t record, double scale) {
  std::lock_guard<std::mutex> lock(mutex);
  const uint32_t address = record + 228;
  const uint32_t value = Original(name, Load32(base, address));
  const uint32_t scaled = uint32_t(double(int32_t(value)) * scale);
  Store32(base, address, scaled);
  last[name] = {value, scaled, true};
  REXLOG_INFO("TDU2 quality: {} {} x {} = {}", name, int32_t(value), scale, int32_t(scaled));
}

}  // namespace

void tdu2_quality_z_far_hook(PPCContext& ctx, uint8_t* base) {
  ScaleFloat("SET_Z_FAR", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_z_far));
}
void tdu2_quality_lod_factor_hook(PPCContext& ctx, uint8_t* base) {
  ScaleFloat("SET_GLOBAL_LOD_FACTOR", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_lod_factor));
}
void tdu2_quality_car_lod_hook(PPCContext& ctx, uint8_t* base) {
  ScaleFloat("CAR_LOD_SCALE", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_car_lod));
}
void tdu2_quality_ultra_near_hook(PPCContext& ctx, uint8_t* base) {
  ScaleFloat("ULTRA_NEAR_BLOCK_SIZE", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_block_near));
}
void tdu2_quality_near_hook(PPCContext& ctx, uint8_t* base) {
  ScaleFloat("NEAR_BLOCK_SIZE", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_block_near));
}
void tdu2_quality_far_hook(PPCContext& ctx, uint8_t* base) {
  ScaleFloat("FAR_BLOCK_SIZE", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_block_far));
}
void tdu2_quality_mass_hook(PPCContext& ctx, uint8_t* base) {
  ScaleInt("MASSINSTANCE_VIS_MAX", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_mass_instances));
}
void tdu2_quality_elt_ultra_near_hook(PPCContext& ctx, uint8_t* base) {
  ScaleInt("NBELTULTRANEAR", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_ground_count));
}
void tdu2_quality_elt_near_hook(PPCContext& ctx, uint8_t* base) {
  ScaleInt("NBELTNEAR", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_ground_count));
}
void tdu2_quality_elt_far_hook(PPCContext& ctx, uint8_t* base) {
  ScaleInt("NBELTFAR", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_ground_count));
}
// The density level is only logged for now.
void tdu2_quality_density_hook(PPCContext& ctx, uint8_t* base) {
  REXLOG_INFO("TDU2 quality: DENSITY_LEVEL {}", int32_t(Load32(base, ctx.r4.u32 + 228)));
}

// Level of detail selection (sub_88ADD648 and its family, sub_88FF7300): an object's metric is
// distance^2 * s^2 * its own scale, against the thresholds of its levels; past the last one it is
// not drawn. s and s^2 live at 0x893D6AC4 / 0x893D6AC8, set by sub_881C9E18(s) and sub_88F47988 (1
// at start, sub_889F6BB8). Dividing s by --tdu2_quality_distance extends every distance by it. The
// game's own value is followed and the scaled one written once a frame, so the option works live.
namespace {
constexpr uint32_t kLodScale = 0x893D6AC4;
double game_lod_scale = 1.0;
void NoteLodScale(double value) {
  if (value != game_lod_scale) REXLOG_INFO("TDU2 quality: the game sets the LOD scale to {}", value);
  game_lod_scale = value;
}
void StoreFloat(uint8_t* base, uint32_t address, double value) {
  const float f = float(value);
  uint32_t bits;
  std::memcpy(&bits, &f, 4);
  Store32(base, address, bits);
}
}  // namespace

// Entry of sub_881C9E18.
void tdu2_quality_lod_scale_set(PPCContext& ctx, uint8_t* base) {
  (void)base;
  NoteLodScale(ctx.f1.f64);
}
// sub_88F47988 at 0x88F47A40: f0 the scale.
void tdu2_quality_lod_scale_computed(PPCContext& ctx, uint8_t* base) {
  (void)base;
  NoteLodScale(ctx.f0.f64);
}
// Two switches of the game's own, live. GRASSENABLED (sub_88F3C680) keeps its flag in the byte
// at 0x890C7F10. SETDISABLESHADOWS (sub_88F3A770; no configuration file of the game uses it) sets
// bit 0x20 of the byte at +67 of the object at its parser's +140; the parser is the one
// SET_SHADOWS_RESOLUTION gets at every start, where the object is noted. Without shadows the
// four shadow maps are not drawn or copied (-340 draws and the 768x768 copies a frame); without
// grass the roadside tufts are gone (blended pixels; the draw count stays).
REXCVAR_DEFINE_BOOL(tdu2_quality_no_grass, false, "TDU2",
                    "The game's own grass switch off (GRASSENABLED 0)");
REXCVAR_DEFINE_BOOL(tdu2_quality_no_shadows, false, "TDU2",
                    "The game's own shadows-off switch (SETDISABLESHADOWS)");
namespace {
uint32_t shadow_settings = 0;
}

// Tests: light the world as at a given hour, to compare shadows in daylight on any save.
REXCVAR_DEFINE_DOUBLE(tdu2_test_hour, -1.0, "TDU2",
                      "Tests: light the world as at this hour, e.g. 13.5 (-1: off)");

REXCVAR_DEFINE_BOOL(tdu2_test_hour_clock, false, "TDU2",
                    "Tests: tdu2_test_hour also sets the time manager's clock");

// The lighting keyframes are chosen from a time (sub_88C834B8: r4 the hour and minute floats'
// bits, high and low, r5 the second's in its high half; r6 and r7 the two keyframes it fills).
void tdu2_test_hour_keyframes(PPCContext& ctx, uint8_t* base) {
  (void)base;
  const double hour = REXCVAR_GET(tdu2_test_hour);
  if (hour < 0.0) return;
  const float h = float(std::floor(hour)), m = float(std::floor((hour - std::floor(hour)) * 60.0));
  uint32_t hb, mb;
  std::memcpy(&hb, &h, 4);
  std::memcpy(&mb, &m, 4);
  ctx.r4.u64 = (uint64_t(hb) << 32) | mb;
  ctx.r5.u64 = 0;
  // The manager's own clock too (hour and minute floats at +1252, read by the caller,
  // sub_88C83E30): what else follows the time of day (headlights) then follows the test hour.
  if (REXCVAR_GET(tdu2_test_hour_clock)) {
    Store32(base, ctx.r3.u32 + 1252, hb);
    Store32(base, ctx.r3.u32 + 1256, mb);
  }
}

// Tests: find where the game keeps a value. --tdu2_test_find_float=1.7777778 logs, 40 s in, every
// guest address holding that 32-bit float (big-endian, on 4-byte boundaries; readable memory
// only, through mach_vm_read_overwrite so unmapped pages are skipped). --tdu2_test_poke_floats
// writes floats every frame from then on: "ADDRESS=VALUE,ADDRESS=VALUE" (hex addresses).
REXCVAR_DEFINE_DOUBLE(tdu2_test_find_float, 0.0, "TDU2", "Tests: log guest addresses holding this float");
REXCVAR_DEFINE_STRING(tdu2_test_poke_floats, "", "TDU2", "Tests: ADDRESS=VALUE,... floats written every frame");
// With tdu2_test_find_float: every address found, from LOW up to HIGH (hex), gets this float
// written every frame instead: "VALUE:LOW:HIGH".
REXCVAR_DEFINE_STRING(tdu2_test_replace_found, "", "TDU2", "Tests: VALUE:LOW:HIGH written to the found addresses");
// Tests: dump guest memory once, "address:length:path" (hex address and length), 30 s in.
REXCVAR_DEFINE_STRING(tdu2_test_dump_memory, "", "TDU2",
                      "Tests: write guest memory to a file once, 30 s into the game "
                      "(hexaddress:hexlength:path)");

// Entry of sub_88F16DA8, the traffic manager's update: once a frame in the world.
void tdu2_quality_lod_scale_apply(PPCContext& ctx, uint8_t* base) {
  (void)ctx;
  {
    static const auto start = std::chrono::steady_clock::now();
    static bool dumped = false;
#if defined(TDU2_TEST_MEMORY_SEARCH)
    static bool searched = false;
    static std::vector<uint32_t> found_addresses;
    const double find = REXCVAR_GET(tdu2_test_find_float);
    if (!searched && find != 0.0 &&
        std::chrono::steady_clock::now() - start > std::chrono::seconds(40)) {
      searched = true;
      const float wanted = float(find);
      uint32_t bits;
      std::memcpy(&bits, &wanted, 4);
      const uint32_t pattern = __builtin_bswap32(bits);
      std::vector<uint8_t> chunk(0x10000);
      uint32_t found = 0;
      std::string line;
      for (uint64_t address = 0x10000; address < 0x100000000ull && found < 4000; address += 0x10000) {
        mach_vm_size_t read = 0;
        if (mach_vm_read_overwrite(mach_task_self(), mach_vm_address_t(base + address), 0x10000,
                                   mach_vm_address_t(chunk.data()), &read) != KERN_SUCCESS) {
          continue;
        }
        for (uint32_t offset = 0; offset + 4 <= read; offset += 4) {
          uint32_t value;
          std::memcpy(&value, chunk.data() + offset, 4);
          if (value != pattern) continue;
          line += fmt::format(" {:08X}", uint32_t(address) + offset);
          found_addresses.push_back(uint32_t(address) + offset);
          if (++found % 12 == 0) {
            REXLOG_INFO("TDU2 test: float {} at{}", wanted, line);
            line.clear();
          }
        }
      }
      REXLOG_INFO("TDU2 test: float {} at{} ({} found)", wanted, line, found);
    }
    if (const std::string replace = REXCVAR_GET(tdu2_test_replace_found);
        searched && !replace.empty()) {
      static float value = 0.0f;
      static uint32_t low = 0, high = 0;
      static bool parsed_replace = false;
      if (!parsed_replace) {
        parsed_replace = true;
        const size_t a = replace.find(':'), b = replace.find(':', a + 1);
        if (a != std::string::npos && b != std::string::npos) {
          value = std::stof(replace.substr(0, a));
          low = uint32_t(std::stoul(replace.substr(a + 1, b - a - 1), nullptr, 16));
          high = uint32_t(std::stoul(replace.substr(b + 1), nullptr, 16));
        }
      }
      for (uint32_t address : found_addresses) {
        if (address >= low && address < high) StoreFloat(base, address, value);
      }
    }
#endif
    {
      static std::vector<std::pair<uint32_t, float>> pokes;
      static bool parsed = false;
      if (!parsed) {
        parsed = true;
        const std::string list = REXCVAR_GET(tdu2_test_poke_floats);
        for (size_t at = 0; at < list.size();) {
          const size_t equals = list.find('=', at);
          if (equals == std::string::npos) break;
          size_t end = list.find(',', equals);
          if (end == std::string::npos) end = list.size();
          pokes.emplace_back(uint32_t(std::stoul(list.substr(at, equals - at), nullptr, 16)),
                             std::stof(list.substr(equals + 1, end - equals - 1)));
          at = end + 1;
        }
      }
      if (!pokes.empty() && std::chrono::steady_clock::now() - start > std::chrono::seconds(40)) {
        for (const auto& [address, value] : pokes) StoreFloat(base, address, value);
      }
    }
    const std::string spec = REXCVAR_GET(tdu2_test_dump_memory);
    if (!dumped && !spec.empty() && std::chrono::steady_clock::now() - start > std::chrono::seconds(30)) {
      dumped = true;
      const size_t a = spec.find(':'), b = spec.find(':', a + 1);
      if (a != std::string::npos && b != std::string::npos) {
        const uint32_t address = uint32_t(std::stoul(spec.substr(0, a), nullptr, 16));
        const uint32_t length = uint32_t(std::stoul(spec.substr(a + 1, b - a - 1), nullptr, 16));
        if (FILE* file = std::fopen(spec.substr(b + 1).c_str(), "wb")) {
          std::fwrite(base + address, 1, length, file);
          std::fclose(file);
          REXLOG_INFO("TDU2 test: dumped {:08X}+{:X}", address, length);
        }
      }
    }
  }
  {
    // Only what the options changed is put back, so the game's own values stay otherwise.
    static bool grass_off = false, shadows_off = false;
    const bool no_grass = REXCVAR_GET(tdu2_quality_no_grass);
    if (no_grass || grass_off) base[0x890C7F10] = no_grass ? 0 : 1;
    const bool no_shadows = REXCVAR_GET(tdu2_quality_no_shadows) && shadow_settings;
    if (no_shadows) {
      base[shadow_settings + 67] |= 0x20;
    } else if (shadows_off) {
      base[shadow_settings + 67] &= uint8_t(~0x20);
    }
    if (no_grass != grass_off || no_shadows != shadows_off) {
      REXLOG_INFO("TDU2 quality: grass {}, shadows {}", no_grass ? "off" : "on",
                  no_shadows ? "off" : "on");
    }
    grass_off = no_grass;
    shadows_off = no_shadows;
  }
  const double distance = REXCVAR_GET(tdu2_quality_distance);
  if (distance == 1.0 && game_lod_scale == 1.0 && Load32(base, kLodScale) == 0x3F800000) return;
  const double scale = game_lod_scale / (distance > 0.0 ? distance : 1.0);
  StoreFloat(base, kLodScale, scale);
  StoreFloat(base, kLodScale + 4, scale * scale);
}

void tdu2_quality_visible_radius_hook(PPCContext& ctx, uint8_t* base) {
  ScaleFloat("MAP_LOD_ALWAYS_VISIBLE_RADIUS", base, ctx.r4.u32,
             REXCVAR_GET(tdu2_quality_visible_radius));
}
void tdu2_quality_sectors_hook(PPCContext& ctx, uint8_t* base) {
  const int32_t game = int32_t(Load32(base, ctx.r4.u32 + 228));
  const int32_t sectors = REXCVAR_GET(tdu2_quality_sectors);
  REXLOG_INFO("TDU2 quality: SETDEFNBSECTORS {} -> {}", game, sectors > 0 ? sectors : game);
  if (sectors > 0) Store32(base, ctx.r4.u32 + 228, uint32_t(sectors));
}
void tdu2_quality_max_instance_hook(PPCContext& ctx, uint8_t* base) {
  ScaleInt("SETNBMAXINSTANCE", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_max_instances));
}
void tdu2_quality_max_hier_node_hook(PPCContext& ctx, uint8_t* base) {
  ScaleInt("SETNBMAXHIERNODE", base, ctx.r4.u32, REXCVAR_GET(tdu2_quality_max_instances));
}

// Diagnostics (--tdu2_stream_log), to tell pop-in from loading: sector names as they are built
// (sub_88AE4B50 at 0x88AE4BDC: r1 + 128 and + 256), the sector objects (sub_88AD6370) and block
// (sub_88AE7B70) entries, and the camera once a second (sub_88ADF408: r4 x at +0, z at +8).
namespace {
std::string GuestString(uint8_t* base, uint32_t address) {
  const char* text = reinterpret_cast<const char*>(base + address);
  return std::string(text, strnlen(text, 96));
}
float LoadFloat(uint8_t* base, uint32_t address) {
  const uint32_t bits = Load32(base, address);
  float value;
  std::memcpy(&value, &bits, 4);
  return value;
}
}  // namespace

void tdu2_stream_sector(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_stream_log)) return;
  REXLOG_INFO("TDU2 stream: sector {} | {}", GuestString(base, ctx.r1.u32 + 128),
              GuestString(base, ctx.r1.u32 + 256));
}
void tdu2_stream_objects(PPCContext& ctx, uint8_t* base) {
  (void)base;
  if (REXCVAR_GET(tdu2_stream_log)) {
    REXLOG_INFO("TDU2 stream: sector objects {:08X} {:08X}", ctx.r3.u32, ctx.r4.u32);
  }
}
void tdu2_stream_block(PPCContext& ctx, uint8_t* base) {
  (void)base;
  if (REXCVAR_GET(tdu2_stream_log)) {
    REXLOG_INFO("TDU2 stream: block {:08X} {:08X}", ctx.r3.u32, ctx.r4.u32);
  }
}
void tdu2_stream_camera(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_stream_log)) return;
  // Once a second, each grid handed over once: the camera (r4: x at +0, z at +8) and the grid
  // (r3): 324 fine cells with a slot byte each at *(r3 + 504) (255: none), then 85 coarser cells
  // flagged at *(r3 + 28) (0: none); cell centres are the origin (+3776, +3780) plus the table at
  // *(0x890C7EF4) (12 bytes a cell: x, z, half size).
  static std::mutex grid_mutex;
  static auto second = std::chrono::steady_clock::time_point{};
  static std::set<uint32_t> seen;
  std::lock_guard<std::mutex> lock(grid_mutex);
  const auto now = std::chrono::steady_clock::now();
  if (now - second >= std::chrono::seconds(1)) {
    second = now;
    seen.clear();
  }
  const uint32_t grid = ctx.r3.u32;
  if (!seen.insert(grid).second) return;
  const float cx = LoadFloat(base, ctx.r4.u32), cz = LoadFloat(base, ctx.r4.u32 + 8);
  const uint32_t fine = Load32(base, grid + 504), coarse = Load32(base, grid + 28);
  const uint32_t cells = Load32(base, 0x890C7EF4);
  const float ox = LoadFloat(base, grid + 3776), oz = LoadFloat(base, grid + 3780);
  int loaded = 0, coarse_loaded = 0;
  float far_loaded = 0, near_empty = 1e30f, extent = 0;
  std::string row;
  float lo[256], hi[256];
  int count[256] = {};
  for (int v = 0; v < 256; ++v) lo[v] = 1e30f, hi[v] = 0;
  for (int i = 0; i < 409; ++i) {
    const uint32_t e = cells + i * 12;
    const float half = LoadFloat(base, e + 8);
    const float x = ox + LoadFloat(base, e) + half - cx, z = oz + LoadFloat(base, e + 4) + half - cz;
    const float d = std::sqrt(x * x + z * z);
    if (i < 324) {
      const uint8_t value = base[fine + i];
      const bool on = value != 255;
      ++count[value];
      lo[value] = std::min(lo[value], d);
      hi[value] = std::max(hi[value], d);
      loaded += on;
      if (on) far_loaded = std::max(far_loaded, d); else near_empty = std::min(near_empty, d);
      if (i % 18 == 0) row += '|';
      row += on ? '#' : '.';
      extent = std::max(extent, half);
    } else {
      coarse_loaded += base[coarse + i - 324] != 0;
    }
  }
  REXLOG_INFO("TDU2 grid {:08X}: cam {:.0f} {:.0f} dims {}x{} size {:.1f} origin {:.0f} {:.0f} "
              "fine half {:.0f} loaded {} farthest {:.0f} nearest empty {:.0f} coarse {}/85 {}",
              grid, cx, cz, int32_t(Load32(base, grid + 4024)), int32_t(Load32(base, grid + 4028)),
              LoadFloat(base, grid + 4048), ox, oz, extent, loaded, far_loaded, near_empty,
              coarse_loaded, row);
  std::string values;
  for (int v = 0; v < 256; ++v) {
    if (count[v]) values += fmt::format(" {}:{}@{:.0f}-{:.0f}", v, count[v], lo[v], hi[v]);
  }
  REXLOG_INFO("TDU2 grid {:08X} values{}", grid, values);
}

// Entry of sub_88F3E2E8: SET_SHADOW_CONFIG_MAX_CAST_DIST, r4 + 80 the shadow configuration's name,
// + 232 the distance (sub_88AC4238 finds the configuration by name). Applied once per record,
// at load.
void tdu2_quality_shadow_distance_hook(PPCContext& ctx, uint8_t* base) {
  const uint32_t address = ctx.r4.u32 + 232;
  const float value = LoadFloat(base, address);
  const double scale = REXCVAR_GET(tdu2_quality_shadow_distance);
  const float scaled = float(value * scale);
  uint32_t bits;
  std::memcpy(&bits, &scaled, 4);
  Store32(base, address, bits);
  REXLOG_INFO("TDU2 quality: shadow config {}: distance {} x {} = {}",
              GuestString(base, ctx.r4.u32 + 80), value, scale, scaled);
}

// Diagnostics (--tdu2_quality_selector_test): which selector draws what. Each returns whether an
// object is drawn (r3); the hooks return 0 from the one under test and count the calls.
namespace {
constexpr int kSelectors = 5;
const char* const kSelectorNames[kSelectors] = {"88ADD648", "88ADD7E8", "88ADDD68", "88ADDEE8",
                                                "88FF7300"};
std::atomic<uint64_t> selector_calls[kSelectors];

bool SelectorOff(int index) {
  selector_calls[index].fetch_add(1, std::memory_order_relaxed);
  const int32_t delay = REXCVAR_GET(tdu2_quality_selector_test);
  if (delay <= 0) return false;
  static const auto start = std::chrono::steady_clock::now();
  const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now() - start).count();
  const int64_t step = seconds < delay ? -1 : (seconds - delay) / 10;
  static std::atomic<int64_t> logged{-2};
  int64_t seen = logged.load();
  if (seen != step && logged.compare_exchange_strong(seen, step)) {
    std::string counts;
    for (int i = 0; i < kSelectors; ++i) {
      counts += fmt::format(" {}={}", kSelectorNames[i], selector_calls[i].exchange(0));
    }
    REXLOG_INFO("TDU2 selector test: step {} ({} off), calls since last:{}", step,
                step >= 0 && step < kSelectors ? kSelectorNames[step] : "none", counts);
  }
  return step == index;
}
// f1 is the factor of the metric: distance^2 * f1 * the object's scale (sub_88ADDEE8 draws the
// poles, street lights, buildings and trees). Logged every 10 s for each selector.
void ScaleSelectorFactor(int index, PPCContext& ctx) {
  static std::atomic<int64_t> last[kSelectors];
  const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now().time_since_epoch()).count();
  const double factor = ctx.f1.f64;
  const double distance = REXCVAR_GET(tdu2_quality_object_distance);
  int64_t seen = last[index].load(std::memory_order_relaxed);
  if (seconds - seen >= 10 && REXCVAR_GET(tdu2_stream_log) &&
      last[index].compare_exchange_strong(seen, seconds)) {
    REXLOG_INFO("TDU2 stream: selector {} factor {} x object distance {}", kSelectorNames[index],
                factor, distance);
  }
  if (index < 4 && distance > 0.0) ctx.f1.f64 = factor / (distance * distance);
}
bool Selector(int index, PPCContext& ctx) {
  ScaleSelectorFactor(index, ctx);
  if (!SelectorOff(index)) return false;
  ctx.r3.u64 = 0;
  return true;
}
}  // namespace

bool tdu2_selector_0(PPCContext& ctx, uint8_t* base) { (void)base; return Selector(0, ctx); }
bool tdu2_selector_1(PPCContext& ctx, uint8_t* base) { (void)base; return Selector(1, ctx); }
bool tdu2_selector_2(PPCContext& ctx, uint8_t* base) { (void)base; return Selector(2, ctx); }
bool tdu2_selector_3(PPCContext& ctx, uint8_t* base) { (void)base; return Selector(3, ctx); }
bool tdu2_selector_4(PPCContext& ctx, uint8_t* base) { (void)base; return Selector(4, ctx); }

// Diagnostics (--tdu2_stream_log): the list of blocks whose objects get considered, sorted by
// distance and capped at 409 (sub_88ADAA70 at 0x88ADABE0: r30 + 7136, 8 bytes each: u16 block,
// f32 metric; r29 the count; built by sub_88ADF408). Logs the blocks that join and leave it.
void tdu2_stream_block_list(PPCContext& ctx, uint8_t* base) {
  // The list is rebuilt for several views a frame; the main camera's is the long one.
  if (!REXCVAR_GET(tdu2_stream_log) || ctx.r29.u32 < 250) return;
  static std::set<uint16_t> previous;
  std::set<uint16_t> current;
  std::string joined;
  int joined_count = 0;
  const uint32_t list = ctx.r30.u32 + 7136;
  const uint32_t count = ctx.r29.u32;
  float farthest = 0.0f;
  for (uint32_t i = 0; i < count && i < 409; ++i) {
    const uint32_t entry = list + 8 * i;
    const uint16_t block = uint16_t(Load32(base, entry) >> 16);
    const float metric = LoadFloat(base, entry + 4);
    current.insert(block);
    farthest = std::max(farthest, metric);
    if (!previous.count(block) && ++joined_count <= 8) {
      joined += fmt::format(" {}@{:.0f}", block, std::sqrt(std::max(metric, 0.0f)));
    }
  }
  int left = 0;
  for (uint16_t block : previous) left += current.count(block) ? 0 : 1;
  if (joined_count || left) {
    REXLOG_INFO("TDU2 stream: blocks {} +{} -{} farthest {:.0f}, joined{}", count, joined_count, left,
                std::sqrt(std::max(farthest, 0.0f)), joined);
  }
  previous = std::move(current);
}

// Diagnostics (--tdu2_pop_log): how map objects become visible. In sub_88ADDEE8 at 0x88ADE060 (r31
// the object, r3 its frustum result, r28 drawn, f31 the metric, f30 the view's factor): an object
// seen for the first time in a view "arrives" (its block joined the list), drawn or not; one that
// was culled and is now drawn "turned on" at a distance threshold. Counted by distance, per view.
REXCVAR_DEFINE_BOOL(tdu2_pop_log, false, "TDU2",
                    "Diagnostics: count how and at what distance map objects become visible");

namespace {
struct PopStats {
  std::map<uint32_t, bool> drawn;
  std::map<int, uint64_t> arrived_drawn, arrived_culled, turned_on;
  uint64_t calls = 0;
};
std::mutex pop_mutex;
std::map<int, PopStats> pop_views;
std::string PopBuckets(const std::map<int, uint64_t>& counts) {
  std::string text;
  for (const auto& [bucket, count] : counts) text += fmt::format(" {}:{}", bucket * 100, count);
  return text;
}
}  // namespace

void tdu2_pop_object(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_pop_log) || (ctx.r3.u32 & 0xFF) == 0) return;
  const uint32_t object = ctx.r31.u32;
  const double scale = LoadFloat(base, Load32(base, object) + 84);
  const double factor = ctx.f30.f64;
  if (scale <= 0.0 || factor <= 0.0) return;
  const double distance = std::sqrt(std::max(ctx.f31.f64 / (factor * scale), 0.0));
  const int bucket = int(distance / 100.0);
  const bool drawn = (ctx.r28.u32 & 0xFF) != 0;
  // The main camera's factor moves with its field of view (0.33 parked, 0.40 at speed); the
  // reflections' stays at 0.17.
  const int view = factor < 0.25 ? 1 : 0;
  std::lock_guard<std::mutex> lock(pop_mutex);
  PopStats& stats = pop_views[view];
  ++stats.calls;
  auto it = stats.drawn.find(object);
  if (it == stats.drawn.end()) {
    stats.drawn[object] = drawn;
    ++(drawn ? stats.arrived_drawn : stats.arrived_culled)[bucket];
  } else if (it->second != drawn) {
    if (drawn) ++stats.turned_on[bucket];
    it->second = drawn;
  }
  static auto last = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::seconds(10)) return;
  last = now;
  for (auto& [id, view_stats] : pop_views) {
    REXLOG_INFO("TDU2 pop: view {} calls {} objects {} | arrived drawn{} | arrived culled{} | turned on{}",
                id, view_stats.calls, view_stats.drawn.size(), PopBuckets(view_stats.arrived_drawn),
                PopBuckets(view_stats.arrived_culled), PopBuckets(view_stats.turned_on));
    view_stats.calls = 0;
    view_stats.arrived_drawn.clear();
    view_stats.arrived_culled.clear();
    view_stats.turned_on.clear();
  }
}

// Diagnostics (--tdu2_pop_log): when blocks get their objects. In sub_88ADAA70 at 0x88ADAD80,
// after a block's four object groups were drawn (r30 the block set, r27 the block, r31 = r30 +
// block * 64; the groups at + 11296, + 41824, + 72352 and + 102880, each with its objects' first
// and end at + 4 and + 8). A block whose object count grows has had objects loaded; counted by the
// block's distance from the camera (0x891ECF20) when it happens.
namespace {
struct BlockStats {
  std::map<uint64_t, uint32_t> objects;
  std::map<int, uint64_t> gained[2], lost[2];
  std::map<int, uint64_t> gained_objects[2];
};
std::mutex block_mutex;
BlockStats block_stats;
}  // namespace

void tdu2_pop_block(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_pop_log)) return;
  const uint32_t set = ctx.r30.u32, block = ctx.r27.u32 & 0xFFFF, groups = ctx.r31.u32;
  if (block >= 409) return;
  uint32_t count = 0;
  for (uint32_t offset : {11296u, 41824u, 72352u, 102880u}) {
    const uint32_t first = Load32(base, groups + offset + 4), end = Load32(base, groups + offset + 8);
    if (end >= first) count += (end - first) / 4;
  }
  const uint32_t grid = Load32(base, set + 7132);
  const uint32_t cell = Load32(base, 0x890C7EF4) + block * 12;
  const float half = LoadFloat(base, cell + 8);
  const float x = LoadFloat(base, grid + 3776) + LoadFloat(base, cell) + half;
  const float z = LoadFloat(base, grid + 3780) + LoadFloat(base, cell + 4) + half;
  const float dx = x - LoadFloat(base, 0x891ECF20), dz = z - LoadFloat(base, 0x891ECF28);
  const int bucket = int(std::sqrt(dx * dx + dz * dz) / 100.0f);
  const int level = block < 324 ? 0 : 1;
  uint32_t origin_x, origin_z;
  origin_x = Load32(base, grid + 3776);
  origin_z = Load32(base, grid + 3780);
  const uint64_t key = (uint64_t(set) << 32) ^ (uint64_t(origin_x) << 13) ^
                       (uint64_t(origin_z) << 29) ^ block;
  std::lock_guard<std::mutex> lock(block_mutex);
  BlockStats& stats = block_stats;
  auto it = stats.objects.find(key);
  if (it == stats.objects.end()) {
    stats.objects[key] = count;
  } else if (it->second != count) {
    if (count > it->second) {
      ++stats.gained[level][bucket];
      stats.gained_objects[level][bucket] += count - it->second;
    } else {
      ++stats.lost[level][bucket];
    }
    it->second = count;
  }
  static auto last = std::chrono::steady_clock::now();
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::seconds(10)) return;
  last = now;
  for (int i = 0; i < 2; ++i) {
    REXLOG_INFO("TDU2 pop: {} blocks gained{} | objects{} | lost{}", i ? "coarse" : "fine",
                PopBuckets(stats.gained[i]), PopBuckets(stats.gained_objects[i]),
                PopBuckets(stats.lost[i]));
    stats.gained[i].clear();
    stats.gained_objects[i].clear();
    stats.lost[i].clear();
  }
}

// The objects' own reach. sub_88AD7EE8 rebuilds each listed block's objects every frame from its
// candidates (12 bytes each: the farthest metric the object shows at, the object, flags), sorted
// by reach: it stops at the first candidate whose reach is below the block's metric (f31, loaded
// at 0x88AD7F90 from the list sub_88ADF408 built: squared distance times the view's factor). That
// is what kept objects out until close, whatever the selectors' thresholds; scale it with the
// same object distance (metric / M^2 is reach x M).
void tdu2_quality_object_reach(PPCContext& ctx, uint8_t* base) {
  (void)base;
  const double scale = REXCVAR_GET(tdu2_quality_object_distance);
  if (scale > 0.0 && scale != 1.0) ctx.f31.f64 = double(float(ctx.f31.f64 / (scale * scale)));
}

// The shadow cascades. SET_SHADOW_CONFIG_SLICES (sub_88F3E320): a configuration's name at r4 + 80
// and three floats at + 232, + 312 and + 392, handed to sub_88AC4450. SET_SHADOWS_RESOLUTION
// (sub_88F38C48): four sizes at + 148, + 228, + 308 and + 388 (the near, medium and far cascades
// and the player's car), kept as halves and in the table at 0x89064B34.
REXCVAR_DEFINE_DOUBLE(tdu2_quality_shadow_slices, 1.0, "TDU2",
                      "Scale of the shadow configurations' middle cascade split (SET_SHADOW_CONFIG_SLICES "
                      "second value: free roam 96)");
// The player's car has its own shadow map, drawn and sampled apart from the world's three: it
// takes a larger size cleanly (1024 still fits the EDRAM the shadow pass uses: color from tile 0,
// depth from tile 1024). The world's maps cannot grow: at any other size than 768, every shadow
// on screen is lost (a step that applies them assumes 768).
REXCVAR_DEFINE_INT32(tdu2_car_shadow_resolution, 1024, "TDU2",
                     "Size of the player's car's shadow map (0: the game's, 768; at most 1024)");

void tdu2_quality_shadow_slices_hook(PPCContext& ctx, uint8_t* base) {
  std::lock_guard<std::mutex> lock(mutex);
  const uint32_t record = ctx.r4.u32;
  const double scale = REXCVAR_GET(tdu2_quality_shadow_slices);
  std::string text;
  for (uint32_t offset : {232u, 312u, 392u}) {
    const float value = LoadFloat(base, record + offset);
    const float scaled = offset == 312 ? float(value * scale) : value;
    uint32_t bits;
    std::memcpy(&bits, &scaled, 4);
    Store32(base, record + offset, bits);
    text += fmt::format(" {}->{}", value, scaled);
  }
  REXLOG_INFO("TDU2 quality: shadow slices {}:{}", GuestString(base, record + 80), text);
}

void tdu2_quality_shadow_resolution_hook(PPCContext& ctx, uint8_t* base) {
  std::lock_guard<std::mutex> lock(mutex);
  const uint32_t record = ctx.r4.u32;
  const int32_t car = int32_t(Load32(base, record + 388));
  const uint32_t settings = Load32(base, ctx.r3.u32 + 140);
  if (settings >= 0x40000000u && settings < 0xC0000000u) shadow_settings = settings;
  const int32_t wanted = std::min(REXCVAR_GET(tdu2_car_shadow_resolution), 1024);
  if (wanted > 0) Store32(base, record + 388, uint32_t(wanted));
  REXLOG_INFO("TDU2 quality: SET_SHADOWS_RESOLUTION {} {} {}, car {} -> {}",
              int32_t(Load32(base, record + 148)), int32_t(Load32(base, record + 228)),
              int32_t(Load32(base, record + 308)), car, wanted > 0 ? wanted : car);
}

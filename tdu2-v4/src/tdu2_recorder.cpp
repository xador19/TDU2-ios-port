// tdu2 - native renderer v2, phase 1: the recorder (docs/NATIVE_RENDERER_V2.md).
//
// Mid-asm hooks at the entry of the XDK D3D calls TDU2 makes each frame (see
// config/testdrive2_dll_hooks_fixed.toml) describe each call from its arguments and the device's
// state shadow, before the XDK body runs.
// - With --tdu2_record, each guest frame becomes a frame list (tdu2_frame_list.h): state as
//   register deltas against a mirror of the device shadow (constants by the device's dirty masks,
//   the smaller ranges by comparison), shaders by microcode address, then the call itself.
//   --tdu2_record_check compares the mirror with the shadow at every draw.
// - With --tdu2_record_dump_frame=N it logs frames N to N+2 (guest swaps) one entry per call, to
//   be compared with the GPU decoder's dump of the same frames (--fh1_draw_dump_frame).

#include <algorithm>
#include <bit>
#include <chrono>
#if defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#else
#include <immintrin.h>
#endif
#include <cstdint>
#include <cstring>
#include <atomic>
#include <array>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <string>

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/platform/exceptions.h>
#include <rex/ppc.h>
#include <rex/system/gpu_write_signal.h>
#include <rex/thread.h>

#include "tdu2_frame_list.h"
#include "tdu2_state_regions.h"

REXCVAR_DEFINE_BOOL(tdu2_record, false, "TDU2",
                    "Native renderer recorder: build a frame list of every guest frame's D3D calls")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(tdu2_record_worker, true, "TDU2",
                    "Native renderer v2: the game thread only copies what the frame list needs; "
                    "the encoder thread builds it (off: all on the game thread; the debug checks "
                    "turn it off)");
REXCVAR_DEFINE_BOOL(tdu2_record_dirty_verify, false, "TDU2",
                    "Debugging: count registers that changed in ranges tdu2_record_dirty_skip "
                    "skipped (0 expected; costs what the skip saves)");
REXCVAR_DEFINE_BOOL(tdu2_record_dirty_skip, true, "TDU2",
                    "Skip comparing the fetch constants and most context registers with the "
                    "mirror while the XDK device's dirty masks for them are clear");
REXCVAR_DEFINE_BOOL(tdu2_record_check, false, "TDU2",
                    "With tdu2_record: at every draw, compare the recorder's state mirror with the "
                    "device shadow and count the registers it missed")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(tdu2_record_dump_frame, 0, "TDU2",
                     "Native renderer recorder: log every recorded D3D call of guest swaps N to "
                     "N+2 (0 off)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_INT32(tdu2_record_dump_values_count, 0, "TDU2",
                     "With tdu2_record_dump_frame: also log every state register of draws with "
                     "this vertex/index count (0 off)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(tdu2_record_hash_indices, false, "TDU2",
                    "Native renderer recorder diagnostics: indexed draws carry a hash of their "
                    "index data, which the v2 replay checks (data changed before the replay)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(tdu2_record_copy_dynamic_vertices, false, "TDU2",
                    "Native renderer recorder: copy the vertex buffer of fetch slot 94 into the "
                    "frame list with each draw, when it changed in two frames in a row (the game "
                    "rewrites some after the draw; didn't reduce the flashes, so off)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(tdu2_record_drop_lost_draws, true, "TDU2",
                    "Native renderer recorder: a draw whose command words can't be read is left "
                    "out (count 0) instead of drawn with the bound objects' shaders")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

REXCVAR_DEFINE_BOOL(tdu2_record_hash_vertices, false, "TDU2",
                    "Native renderer recorder diagnostics: draws carry hashes of their vertex "
                    "buffers (every vertex fetch constant set), which the v2 replay checks")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);

namespace {

namespace fl = tdu2::frame_list;

// XDK device layout (TestDrive2_DLL.xex; docs/NATIVE_RENDERER_V2.md, phase 0).
constexpr uint32_t kDeviceVertexConstantsDirty = 0;  // 64 bits, MSB first, 4 vec4 a bit
constexpr uint32_t kDevicePixelConstantsDirty = 8;
constexpr uint32_t kDeviceContextDirty = 0x10;  // 64 bits: context registers, bool/loop constants
constexpr uint32_t kDeviceFetchDirty = 0x18;    // 64 bits: fetch constants
constexpr uint32_t kDeviceSurfaceInfo = 10368;  // RB_SURFACE_INFO shadow (0x2000)
constexpr uint32_t kDeviceColorInfo = 10372;    // RB_COLOR_INFO (0x2001)
constexpr uint32_t kDeviceDepthInfo = 10376;    // RB_DEPTH_INFO (0x2002)
constexpr uint32_t kDeviceIndexBuffer = 12612;
constexpr uint32_t kDeviceCommandPointer = 48;  // the last command word written
constexpr uint32_t kDeviceCommandLimit = 56;    // the current command segment's end
// The latest fence the CPU issued, and the pointer to the word the GPU writes as fences complete.
constexpr uint32_t kDeviceFenceIssued = 10908;
constexpr uint32_t kDeviceFenceCompleted = 10896;
constexpr uint32_t kDevicePixelShader = 12868;   // set by sub_883A8A28
constexpr uint32_t kDeviceVertexShader = 12872;  // set by sub_883A8E90

uint32_t Load32(const uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, sizeof(value));
  return std::byteswap(value);
}

uint64_t Load64(const uint8_t* base, uint32_t address) {
  uint64_t value;
  std::memcpy(&value, base + address, sizeof(value));
  return std::byteswap(value);
}

float LoadFloat(const uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(Load32(base, address));
}

// Virtual to physical, as the XDK computes GPU addresses (0xE0000000+ pages are offset by 4 KB).
uint32_t Physical(uint32_t address) {
  return (address & 0x1FFFFFFFu) + ((((address >> 20) & 0xFFFu) + 0x200u) & 0x1000u);
}

// The microcode the device loads for a shader object (checked against the decoder's IM_LOAD
// addresses). Pixel: base at +24, info block at +64 with the offset at +40 and the IM_LOAD
// start/size word at +44. Vertex: base at +32, a variant table at +896 (8 bytes a variant), the
// variant's offset at +872 from its entry and its start/size word at +876.
uint32_t PixelShaderAddress(const uint8_t* base, uint32_t shader) {
  if (!shader) return 0;
  const uint32_t info = shader + Load32(base, shader + 64);
  return Physical(Load32(base, shader + 24) + Load32(base, info + 40));
}

uint32_t PixelShaderDwords(const uint8_t* base, uint32_t shader) {
  return shader ? Load32(base, shader + Load32(base, shader + 64) + 44) & 0xFFFF : 0;
}

// The variant the XDK loads (sub_883CB360): 1 when the object's flags at +872 have 0x20.
uint32_t VertexShaderVariant(const uint8_t* base, uint32_t shader) {
  return shader && (Load32(base, shader + 872) & 0x20) ? 1 : 0;
}

uint32_t VertexShaderEntry(const uint8_t* base, uint32_t shader) {
  return shader + Load32(base, shader + 896 + 8 * VertexShaderVariant(base, shader));
}

uint32_t VertexShaderAddress(const uint8_t* base, uint32_t shader) {
  if (!shader) return 0;
  return Physical(Load32(base, shader + 32) + Load32(base, VertexShaderEntry(base, shader) + 872));
}

uint32_t VertexShaderDwords(const uint8_t* base, uint32_t shader) {
  return shader ? Load32(base, VertexShaderEntry(base, shader) + 876) & 0xFFFF : 0;
}

// The other variant's size: the XDK picks the variant inside the draw (sub_883CB360), so the one
// the flags name at the draw's entry isn't always the one it loads; a load of either size is the
// object's. Rejecting the other variant's load left the draw with the previous draw's shader
// (wrong vertex layout for one frame: the exploding meshes).
uint32_t VertexShaderOtherDwords(const uint8_t* base, uint32_t shader) {
  if (!shader) return 0;
  const uint32_t other = VertexShaderVariant(base, shader) ? 0 : 1;
  return Load32(base, shader + Load32(base, shader + 896 + 8 * other) + 876) & 0xFFFF;
}

// Runs `read` and returns true, or false if it touched memory the guest has not mapped (objects
// the recorder follows do not always have the layout it expects, such as during the intro).
template <typename Read>
bool Guarded(Read&& read) {
#if defined(_WIN32)
  __try {
    read();
    return true;
  } __except (1) {
    return false;
  }
#else
  // The SDK's signal handler turns the fault into an exception inside an SEH scope.
  SEH_TRY {
    read();
    return true;
  }
  SEH_CATCH {
    return false;
  }
  SEH_END
#endif
}

void LogFaultOnce(const char* what) {
  static std::atomic<uint32_t> logged{0};
  if (logged.fetch_add(1) < 8) REXLOG_WARN("TDU2 recorder: unreadable guest memory in {}", what);
}

// --- Frame lists ---

struct Recorder {
  std::mutex mutex;
  // Capture records for the encoder (Encode), and the frame they are in.
  std::vector<uint32_t> capture, take;
  uint64_t capture_frame = 0;
  bool capture_started = false;
  bool worker_mode = false;
  bool mark_resolve = false;  // set by a resolve's emit
  uint32_t draw_prim = 0, draw_count = 0;  // the pending draw's (logs)
  uint64_t presents = 0;
  // The device shadow's values when last compared (changes since then go to the frame list; the
  // registers the XDK sends with draws can differ from the shadow, and change the mirror only).
  uint32_t shadow_seen[0x4A00] = {};
  // BeginVertices (sub_883B42B8) returns where the game writes the vertices, which the frame list
  // copies at the next call: the draw's slot for them and their size, and the returned pointer.
  size_t vertices_slot = SIZE_MAX;  // in the call's own words (the emit), SIZE_MAX: none
  bool vertices_pending = false;
  uint32_t vertices_dwords = 0, vertices_pointer = 0;
  // A resolve's command words run from after this pointer to the command pointer at the next call
  // (0: none pending), and its frame list command (the last one) gets them then.
  uint32_t resolve_commands = 0;
  // The same for a draw (TakeCommands): what the XDK sent for it goes before it. Taking the words
  // after clears, resolves and tiling calls too made frames unstable (black tiles, blank frames).
  uint32_t draw_commands = 0;
  // The command segment's limit at the draw and at the resolve: a different one at the next call
  // means the XDK moved to another segment in between, and the words between aren't commands.
  uint32_t draw_limit = 0, resolve_limit = 0;
  // Segment switches since the last call (sub_883B78B0): each one's old segment's last word and
  // new one's write pointer, so a call's words are read across them.
  static constexpr uint32_t kMaxSwitches = 8;
  // Data blocks the XDK allocated in the command ring since the last call (sub_883B6A00):
  // {first byte (with room for the allocator's header before it), end}; walks skip them.
  std::vector<std::pair<uint32_t, uint32_t>> blocks;
  uint32_t block_dwords = 0;
  uint32_t switches = 0, switch_old_end[kMaxSwitches] = {}, switch_new_start[kMaxSwitches] = {};
  uint32_t switch_lr[kMaxSwitches] = {}, switch_old_limit[kMaxSwitches] = {},
           switch_new_limit[kMaxSwitches] = {};  // diagnostics for the window dumps
  uint64_t good_switch_dumps_logged = 0;
  uint32_t device = 0;  // the D3D device (r3 of the recorded calls)
  uint64_t window_room_begin = 0, window_room_none = 0, window_room_taken = 0,
           window_room_nested = 0;
  bool in_kick = false;        // inside sub_883B78B0 (its own room call is its switch)
  bool room_recording = false;  // a standalone room call is being recorded
  // Its bound shaders' sizes in dwords (vertex, pixel): loads are checked against them, as a
  // patched copy has its original's size (the objects keep it in bytes).
  uint32_t draw_shader_dwords[2] = {};
  uint32_t draw_shader_other_dwords = 0, next_shader_other_dwords = 0;  // the other VS variant
  uint32_t draw_lr = 0;  // the pending draw's caller
  uint32_t current_lr = 0;  // the call being recorded (the one taking the words)
  uint64_t window_before_mismatched = 0, window_extra_packets = 0, window_dumps_logged = 0;
  uint64_t rejections_logged = 0;
  uint32_t draw_shader_objects[2] = {};
  // The next call's (the one taking the words) shader sizes, 0 unless it's a draw.
  uint32_t next_shader_dwords[2] = {};
  // EndTiling (sub_883BBCA8) resolves each tile itself: its frame list command waits until the
  // first call not made from inside it, so a tiling pass's commands include those resolves.
  bool end_tiling_pending = false;
  // Fence waits (sub_883B7CF8) by caller, for phase 4: the fence the CPU had issued at the last
  // present, and per caller {waits, waits on a fence issued since then, waits that had to spin}.
  uint32_t present_fence = 0;
  // tdu2_record_hash_vertices: each vertex buffer's hash in the frame list being built.
  uint64_t vertex_hash_frame = UINT64_MAX;
  std::unordered_map<uint64_t, uint32_t> vertex_hashes;
  std::map<uint32_t, std::array<uint64_t, 3>> window_waits;
  uint64_t window_commands_lost = 0, window_loads = 0, window_loads_rejected = 0;
  // LOAD_ALU_CONSTANT blocks read from game memory (not the device shadow): the game's
  // own constant blocks, read here at the next hooked call, by the GPU at the draw.
  uint64_t window_memory_loads = 0, window_memory_load_dwords = 0, memory_loads_logged = 0;
  std::map<std::pair<uint32_t, uint32_t>, uint64_t> window_memory_load_kinds;  // {first, n}
  uint64_t window_resolves = 0, window_resolve_no_range = 0, window_resolve_no_draw = 0,
           window_resolve_switches = 0;
  // Statistics over the current window.
  uint64_t window_frames = 0, window_words = 0, window_draws = 0, window_ns = 0;
  uint64_t window_dynamic_bytes = 0;
  // PutDynamicVertices: the fetch slot 94 buffers seen, by address and size.
  struct DynamicBuffer {
    uint64_t hash = 0;
    uint64_t frame = UINT64_MAX, changed_frame = UINT64_MAX - 1, dynamic_until = 0;
  };
  std::unordered_map<uint64_t, DynamicBuffer> dynamic_buffers;
  uint64_t window_missed[std::size(tdu2::state::kRegions)] = {};
  std::chrono::steady_clock::time_point window_start = std::chrono::steady_clock::now();
  // Reused per call (growing them from empty for every draw was ~10% of the render thread).
  std::vector<uint32_t> scratch_pairs, scratch_vertices;
  fl::FrameList call;  // a call's own frame list words (its emit)
  uint64_t calls = 0;  // the recorder times one call in kTimedCalls
  uint64_t verify_skipped = 0, verify_changed = 0;  // tdu2_record_dirty_verify
};

// Frame list buffers the GPU backend is done with, for the recorder's next lists.
struct SpareWords {
  std::mutex mutex;
  std::vector<std::vector<uint32_t>> buffers;
};
SpareWords& GetSpareWords() {
  static SpareWords* spare = new SpareWords;
  return *spare;
}

Recorder& GetRecorder() {
  static Recorder* recorder = new Recorder;
  return *recorder;
}

// Whether the 4 big-endian device registers at `device` are `seen` (SSSE3: swap and compare at
// once; the scalar walk per register was most of the recorder's time). NEON on ARM (iOS).
bool SameFour(const uint8_t* device, const uint32_t* seen) {
#if defined(__aarch64__) || defined(_M_ARM64)
  const uint32x4_t values = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(device)));
  return vminvq_u32(vceqq_u32(values, vld1q_u32(seen))) == 0xFFFFFFFFu;
#else
  const __m128i swap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  const __m128i values =
      _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(device)), swap);
  const __m128i known = _mm_loadu_si128(reinterpret_cast<const __m128i*>(seen));
  return _mm_movemask_epi8(_mm_cmpeq_epi32(values, known)) == 0xFFFF;
#endif
}

// --- Capture (game thread) and encoding (the encoder thread) ---
//
// The hooks run on the game's render thread, one of the two threads that limit the frame rate.
// With tdu2_record_worker they only copy what can change after the call (the device's changed
// constants and registers, the command words the XDK wrote, the microcode and constant blocks
// those load) into capture records; the encoder thread turns those into the frame list (the
// comparisons with the mirror, the frame list's register ranges, the draws' loads, the publish).

// A capture record: a header (tag << 24 | target << 20 | payload words) and its payload.
enum Rec : uint32_t {
  kRecWords = 1,     // frame list words (to the frame list, or in a take to its loads / after)
  kRecMarkDraw,      // the next words are a draw whose command words come later (a take)
  kRecMarkResolve,   // the next words are a resolve, whose tail comes later
  kRecMarkVertices,  // {offset}: a BeginVertices draw's room for its vertices in the next words
  kRecVertices,      // the vertices for that room
  kRecResolveTail,   // words appended to the marked resolve
  kRecTakeBegin,     // the marked draw's loads follow (kRecWords, kRecFetch, kRecSet)
  kRecTakeEnd,       // {flags: 1 = the draw is left out}
  kRecFetch,         // {first, values}: registers as the XDK sent them (the frame list's ranges)
  kRecSet,           // {first, values}: a constant block, as is
  kRecConst,         // {first, values}: constants (the ones the mirror doesn't have go out)
  kRecShadow,        // {first, values}: device registers changed since they were last seen
  kRecEndTiling,
  kRecFrame,         // {frame low, frame high}
};
constexpr uint32_t RecHeader(Rec tag, uint32_t target, uint32_t words) {
  return (uint32_t(tag) << 24) | (target << 20) | words;
}

struct Encoder {
  std::mutex mutex;  // held while encoding
  fl::FrameList building;
  bool started = false;
  // The device shadow as the frame list has it so far, by Xenos register.
  uint32_t mirror[0x4A00] = {};
  size_t draw_header = SIZE_MAX, resolve_header = SIZE_MAX, vertices_slot = SIZE_MAX;
  bool in_take = false, take_valid = false;
  std::vector<uint32_t> take[2];  // a take's loads (before its draw) and after (after it)
  std::atomic<uint64_t> published_words{0};
  // The encoder thread and its capture batches.
  std::mutex queue_mutex;
  std::condition_variable queue_cv, idle_cv;
  std::deque<std::vector<uint32_t>> queue;
  std::vector<std::vector<uint32_t>> spare_batches;
  bool busy = false, running = false;
};
Encoder& GetEncoder() {
  static Encoder* encoder = new Encoder;
  return *encoder;
}

void EncodeFrame(Encoder& e, uint64_t frame) {
  if (e.started) {
    e.building.Put(fl::kFrameEnd, {});
    e.published_words += e.building.words.size();
    // To the GPU plugin's native backend: the words move (copying them was ~2 MB a frame); the
    // next frame's list reuses the buffer of one the backend is done with.
    std::shared_ptr<rex::system::native_frames::Frame> published(
        new rex::system::native_frames::Frame, [](rex::system::native_frames::Frame* done) {
          SpareWords& spare = GetSpareWords();
          {
            std::lock_guard lock(spare.mutex);
            if (spare.buffers.size() < 4) spare.buffers.push_back(std::move(done->words));
          }
          delete done;
        });
    published->frame = e.building.frame;
    published->words = std::move(e.building.words);
    rex::system::native_frames::IndexPasses(*published);
    rex::system::native_frames::Publish(std::move(published));
    {
      SpareWords& spare = GetSpareWords();
      std::lock_guard lock(spare.mutex);
      if (!spare.buffers.empty()) {
        e.building.words = std::move(spare.buffers.back());
        spare.buffers.pop_back();
      } else {
        e.building.words = {};
        e.building.words.reserve(1 << 20);
      }
    }
  }
  e.started = true;
  e.building.Clear(frame);
  e.building.Put(fl::kFrameBegin, {uint32_t(frame)});
  e.draw_header = e.resolve_header = e.vertices_slot = SIZE_MAX;
}

// Constants: the runs the mirror doesn't have.
void EncodeConstants(Encoder& e, uint32_t first, const uint32_t* v, uint32_t n) {
  std::vector<uint32_t>& words = e.building.words;
  uint32_t* mirror = e.mirror + first;
  uint32_t i = 0;
  while (i < n) {
    if (mirror[i] == v[i]) {
      ++i;
      continue;
    }
    const size_t header = words.size();
    words.push_back(0);
    words.push_back(first + i);
    uint32_t end = i;
    while (end < n && mirror[end] != v[end]) {
      mirror[end] = v[end];
      words.push_back(v[end]);
      ++end;
    }
    words[header] = fl::Header(fl::kRegisters, uint32_t(words.size() - header - 1));
    i = end;
  }
}

// Device registers changed since last seen: all go out, except fetch constants that only lack the
// type bits the XDK sends (the shadow keeps them without; such a value doesn't replace the sent one).
void EncodeShadow(Encoder& e, uint32_t first, const uint32_t* v, uint32_t n) {
  std::vector<uint32_t>& words = e.building.words;
  const auto kept = [&](uint32_t r, uint32_t value) {
    return r >= 0x4800 && r < 0x48C0 && !(value & 3) && !((value ^ e.mirror[r]) & ~3u);
  };
  uint32_t i = 0;
  while (i < n) {
    if (kept(first + i, v[i])) {
      ++i;
      continue;
    }
    const size_t header = words.size();
    words.push_back(0);
    words.push_back(first + i);
    uint32_t end = i;
    while (end < n && !kept(first + end, v[end])) {
      e.mirror[first + end] = v[end];
      words.push_back(v[end]);
      ++end;
    }
    words[header] = fl::Header(fl::kRegisters, uint32_t(words.size() - header - 1));
    i = end;
  }
}

// Registers as the XDK sent them, only the frame list's ranges (others, window and scissors, the
// XDK also sets in places not recorded).
void EncodeFetch(Encoder& e, std::vector<uint32_t>& out, uint32_t first, const uint32_t* v,
                 uint32_t n) {
  const auto put_range = [&](uint32_t lo, uint32_t hi) {
    const uint32_t from = std::max(first, lo), to = std::min(first + n, hi);
    if (from >= to) return;
    out.push_back(fl::Header(fl::kRegisters, to - from + 1));
    out.push_back(from);
    for (uint32_t r = from; r < to; ++r) {
      out.push_back(v[r - first]);
      e.mirror[r] = v[r - first];
    }
  };
  for (const tdu2::state::Region& region : tdu2::state::kRegions) {
    if (region.first_register >= 0x2000 && region.first_register < 0x4000) {
      put_range(region.first_register, region.first_register + region.count);
    }
  }
  put_range(0x4800, 0x48C0);
  put_range(0x4900, 0x4928);  // Bool and loop constants.
}

void Encode(Encoder& e, const uint32_t* records, size_t size) {
  for (size_t at = 0; at < size;) {
    const uint32_t header = records[at];
    const Rec tag = Rec(header >> 24);
    const uint32_t target = (header >> 20) & 1;
    const uint32_t n = header & 0xFFFFF;
    const uint32_t* p = records + at + 1;
    at += 1 + n;
    std::vector<uint32_t>& words = e.building.words;
    if (e.in_take && !e.take_valid && tag != kRecTakeEnd) continue;
    std::vector<uint32_t>& out = e.in_take ? e.take[target] : words;
    switch (tag) {
      case kRecWords:
        out.insert(out.end(), p, p + n);
        break;
      case kRecMarkDraw:
        e.draw_header = words.size();
        break;
      case kRecMarkResolve:
        e.resolve_header = words.size();
        break;
      case kRecMarkVertices:
        e.vertices_slot = words.size() + p[0];
        break;
      case kRecVertices:
        if (e.vertices_slot != SIZE_MAX && e.vertices_slot + n <= words.size()) {
          std::copy(p, p + n, words.begin() + ptrdiff_t(e.vertices_slot));
        }
        e.vertices_slot = SIZE_MAX;
        break;
      case kRecResolveTail: {
        const size_t h = e.resolve_header;
        if (h < words.size() && fl::HeaderCommand(words[h]) == fl::kResolve &&
            h + 1 + fl::HeaderWords(words[h]) == words.size()) {
          words.insert(words.end(), p, p + n);
          words[h] = fl::Header(fl::kResolve, uint32_t(words.size() - h - 1));
        }
        break;
      }
      case kRecTakeBegin:
        e.in_take = true;
        e.take_valid = e.draw_header < words.size() &&
                       fl::HeaderCommand(words[e.draw_header]) == fl::kDraw;
        e.take[0].clear();
        e.take[1].clear();
        break;
      case kRecTakeEnd:
        if (e.take_valid) {
          // Everything goes before the draw, also what the XDK wrote after the draw packet (until
          // the next recorded call): leaving that out, or putting it after the draw, both broke
          // frames (black first tile) - not understood yet. Shader loads after the draw packet go
          // after it. A left-out draw (kind bit 8) keeps its place in the order.
          const size_t h = e.draw_header;
          if (p[0] & 1) words[h + 1] |= 0x100;
          words.insert(words.end(), e.take[1].begin(), e.take[1].end());
          words.insert(words.begin() + ptrdiff_t(h), e.take[0].begin(), e.take[0].end());
        }
        e.in_take = e.take_valid = false;
        break;
      case kRecFetch:
        EncodeFetch(e, out, p[0], p + 1, n - 1);
        break;
      case kRecSet:
        out.push_back(fl::Header(fl::kRegisters, n));
        out.insert(out.end(), p, p + n);
        std::copy(p + 1, p + n, e.mirror + p[0]);
        break;
      case kRecConst:
        EncodeConstants(e, p[0], p + 1, n - 1);
        break;
      case kRecShadow:
        EncodeShadow(e, p[0], p + 1, n - 1);
        break;
      case kRecEndTiling:
        e.building.Put(fl::kEndTiling, {});
        break;
      case kRecFrame:
        EncodeFrame(e, uint64_t(p[0]) | (uint64_t(p[1]) << 32));
        break;
    }
  }
}

void EncoderMain() {
  rex::thread::set_current_thread_name("TDU2 Encoder");
  Encoder& e = GetEncoder();
  for (;;) {
    std::vector<uint32_t> batch;
    {
      std::unique_lock lock(e.queue_mutex);
      e.queue_cv.wait(lock, [&] { return !e.queue.empty(); });
      batch = std::move(e.queue.front());
      e.queue.pop_front();
      e.busy = true;
    }
    {
      std::lock_guard lock(e.mutex);
      Encode(e, batch.data(), batch.size());
    }
    batch.clear();
    {
      std::lock_guard lock(e.queue_mutex);
      if (e.spare_batches.size() < 8) e.spare_batches.push_back(std::move(batch));
      e.busy = false;
    }
    e.idle_cv.notify_all();
  }
}

// Hands the capture so far to the encoder thread.
void FlushCapture(Recorder& recorder) {
  if (recorder.capture.empty()) return;
  Encoder& e = GetEncoder();
  std::vector<uint32_t> next;
  {
    std::lock_guard lock(e.queue_mutex);
    if (!e.running) {
      e.running = true;
      std::thread(EncoderMain).detach();
    }
    e.queue.push_back(std::move(recorder.capture));
    if (!e.spare_batches.empty()) {
      next = std::move(e.spare_batches.back());
      e.spare_batches.pop_back();
    }
  }
  e.queue_cv.notify_one();
  recorder.capture = std::move(next);
  if (recorder.capture.capacity() < (1u << 16)) recorder.capture.reserve(1u << 16);
}

// Encodes the capture here (no encoder thread, or a debug check reading the mirror).
void EncodeHere(Recorder& recorder) {
  Encoder& e = GetEncoder();
  std::lock_guard lock(e.mutex);
  Encode(e, recorder.capture.data(), recorder.capture.size());
  recorder.capture.clear();
}

bool WorkerWanted() {
  return REXCVAR_GET(tdu2_record_worker) && !REXCVAR_GET(tdu2_record_check) &&
         !REXCVAR_GET(tdu2_record_hash_indices) && !REXCVAR_GET(tdu2_record_hash_vertices) &&
         !REXCVAR_GET(tdu2_record_copy_dynamic_vertices) && !REXCVAR_GET(tdu2_record_dirty_verify);
}

// At a call's start: the mode (switching to encoding here waits for the encoder thread first).
void BeginCapture(Recorder& recorder) {
  const bool worker = WorkerWanted();
  if (recorder.worker_mode && !worker) {
    FlushCapture(recorder);
    Encoder& e = GetEncoder();
    std::unique_lock lock(e.queue_mutex);
    e.idle_cv.wait(lock, [&] { return e.queue.empty() && !e.busy; });
  }
  recorder.worker_mode = worker;
}

// After a call's records: encoded here, or handed over in batches (at once at a frame's end).
void EndCapture(Recorder& recorder, bool frame_end) {
  if (!recorder.worker_mode) {
    EncodeHere(recorder);
  } else if (frame_end || recorder.capture.size() >= (1u << 15)) {
    FlushCapture(recorder);
  }
}

// The registers [first, first + count) whose device values differ from what was last seen
// (`seen`, updated), in runs: kRecShadow records.
void CaptureDeltas(Recorder& recorder, const uint8_t* base, uint32_t device_offset,
                   uint32_t first_register, uint32_t count) {
  uint32_t* seen = recorder.shadow_seen + first_register;
  std::vector<uint32_t>& out = recorder.capture;
  uint32_t i = 0;
  while (i < count) {
    // Unchanged registers four at a time.
    if (i + 4 <= count && SameFour(base + device_offset + 4 * i, seen + i)) {
      i += 4;
      continue;
    }
    if (seen[i] == Load32(base, device_offset + 4 * i)) {
      ++i;
      continue;
    }
    const size_t header = out.size();
    out.push_back(0);
    out.push_back(first_register + i);
    uint32_t end = i;
    while (end < count) {
      const uint32_t v = Load32(base, device_offset + 4 * end);
      if (seen[end] == v) break;
      seen[end] = v;
      out.push_back(v);
      ++end;
    }
    out[header] = RecHeader(kRecShadow, 0, uint32_t(out.size() - header - 1));
    i = end;
  }
}

bool Dumping();

// Where a call's command words are, from its pointer to the current one: one range, plus one
// more per segment switch in between (none if they don't add up). Each is {first word, last
// word}.
size_t CommandRanges(const Recorder& recorder, const uint8_t* base, uint32_t device,
                     uint32_t start, uint32_t limit, uint32_t ranges[][2], uint32_t max_bytes) {
  const uint32_t end = Load32(base, device + kDeviceCommandPointer);
  if (!recorder.switches &&
      Load32(base, device + kDeviceCommandLimit) != limit) {
    return 0;  // A switch the hooks didn't see.
  }
  if (recorder.switches > Recorder::kMaxSwitches) return 0;
  uint32_t from = start;
  for (uint32_t k = 0; k <= recorder.switches; ++k) {
    const uint32_t to = k < recorder.switches ? recorder.switch_old_end[k] : end;
    if (to < from || to - from > max_bytes) return 0;
    ranges[k][0] = from + 4;
    ranges[k][1] = to;
    if (k < recorder.switches) from = recorder.switch_new_start[k];
  }
  return recorder.switches + 1;
}

// The command words the XDK wrote for the last resolve (from its call to this one): its register
// writes up to its copy draw (the copy registers, the surface it reads, the copy mode), the draw's
// initiator and the rectangle's vertices (vertex fetch 0), appended to its kResolve command:
// {flags, rect[4], texture fetch[6], point[2], level, slice, initiator (0: not found), register
// count, (register, value) pairs, vertex dwords, vertices}.
void TakeResolveCommands(Recorder& recorder, const uint8_t* base, uint32_t device) {
  const uint32_t start = recorder.resolve_commands;
  std::vector<uint32_t>& words = recorder.capture;
  const size_t header = words.size();
  words.push_back(0);
  uint32_t initiator = 0;
  std::vector<uint32_t>& pairs = recorder.scratch_pairs;
  std::vector<uint32_t>& vertices = recorder.scratch_vertices;
  pairs.clear();
  vertices.clear();
  const bool read = Guarded([&] {
    uint32_t ranges[Recorder::kMaxSwitches + 1][2];
    // A wide bound: the walk stops at the resolve's own draw, and the swap's words often follow.
    size_t range_count =
        CommandRanges(recorder, base, device, start, recorder.resolve_limit, ranges, 0x100000);
    if (!range_count && !recorder.switches) {
      // A segment change without sub_883B78B0 (the swap's): the resolve's own words are still in
      // the old segment, up to its draw (where the walk stops); its limit leaves room for the
      // packet that crossed it.
      ranges[0][0] = start + 4;
      ranges[0][1] = recorder.resolve_limit + 0x400;
      range_count = ranges[0][1] > start ? 1 : 0;
    }
    ++recorder.window_resolves;
    if (!range_count) {
      ++recorder.window_resolve_no_range;
    }
    if (recorder.switches) ++recorder.window_resolve_switches;
    uint32_t fetch[2] = {};
    for (size_t r = 0; r < range_count && !initiator; ++r) {
    const uint32_t end = ranges[r][1];
    for (uint32_t at = ranges[r][0]; at <= end && !initiator;) {
      bool skipped = false;
      for (const auto& [block_start, block_end] : recorder.blocks) {
        if (at >= block_start && at < block_end) {
          at = std::min((block_end + 3) & ~3u, end + 4);
          skipped = true;
        }
      }
      if (skipped) continue;
      const uint32_t packet = Load32(base, at);
      const uint32_t type = packet >> 30;
      const uint32_t count = ((packet >> 16) & 0x3FFF) + 1;
      uint32_t packet_words = 1;
      if (type == 0) {
        const uint32_t reg = packet & 0x7FFF;
        const bool one = packet & 0x8000;
        for (uint32_t i = 0; i < count; ++i) {
          const uint32_t r = one ? reg : reg + i, value = Load32(base, at + 4 + 4 * i);
          pairs.push_back(r);
          pairs.push_back(value);
          if (r == 0x4800 || r == 0x4801) fetch[r - 0x4800] = value;
        }
        packet_words = 1 + count;
      } else if (type == 3) {
        const uint32_t opcode = (packet >> 8) & 0x7F;
        // DRAW_INDX_2 {initiator}; DRAW_INDX {viz query, initiator}.
        if (opcode == 0x36) initiator = Load32(base, at + 4);
        if (opcode == 0x22) initiator = Load32(base, at + 8);
        packet_words = 1 + count;
      } else if (type == 1) {
        packet_words = 3;
      }
      at += 4 * packet_words;
    }
    }
    if (range_count && !initiator) ++recorder.window_resolve_no_draw;
    const uint32_t dwords = std::min((fetch[1] >> 2) & 0xFFFFFF, 64u);
    const uint32_t address = 0xA0000000u | (fetch[0] & 0x1FFFFFFCu);
    for (uint32_t i = 0; initiator && fetch[0] && i < dwords; ++i) {
      vertices.push_back(Load32(base, address + 4 * i));
    }
  });
  if (!read || !initiator) {
    if (!read) LogFaultOnce("resolve commands");
    words.push_back(0);
    words.push_back(0);
    words.push_back(0);
  } else {
    words.push_back(initiator);
    words.push_back(uint32_t(pairs.size() / 2));
    words.insert(words.end(), pairs.begin(), pairs.end());
    words.push_back(uint32_t(vertices.size()));
    words.insert(words.end(), vertices.begin(), vertices.end());
  }
  words[header] = RecHeader(kRecResolveTail, 0, uint32_t(words.size() - header - 1));
  if (Dumping()) {
    std::string line;
    for (size_t i = 0; i + 1 < pairs.size(); i += 2) {
      const uint32_t r = pairs[i];
      if (r < 0x4000 && !(r >= 0x0500 && r < 0x0600)) {
        line += fmt::format(" {:04X}={:08X}", r, pairs[i + 1]);
      }
    }
    line += " v";
    for (uint32_t v : vertices) line += fmt::format(" {}", std::bit_cast<float>(v));
    REXLOG_INFO("RECDUMP resolve body{}", line);
  }
}

// A kShader command {type (0 vertex, 1 pixel), guest physical address, dwords, microcode}: the
// microcode itself, since patched copies and immediate loads live in the command ring, which the
// XDK reuses once the GPU has read it (before the frame list is drawn).
void PutShader(std::vector<uint32_t>& words, uint32_t target, const uint8_t* base, uint32_t type,
               uint32_t address, uint32_t virtual_address, uint32_t dwords) {
  words.push_back(RecHeader(kRecWords, target, 4 + dwords));
  words.push_back(fl::Header(fl::kShader, 3 + dwords));
  words.push_back(type);
  words.push_back(address);
  words.push_back(dwords);
  for (uint32_t i = 0; i < dwords; ++i) words.push_back(Load32(base, virtual_address + 4 * i));
}

// The shaders and constants the XDK loaded for the last draw, from the command words it wrote
// (from its call to this one), put before the draw. The XDK patches a vertex shader's fetches for
// the vertex declaration in place, or into a copy elsewhere when the GPU may still be reading it
// (sub_883CB218, sub_883CAF78), so the shader objects don't say what a draw runs; the loads do.
// IM_LOAD and IM_LOAD_IMMEDIATE become kShader, LOAD_ALU_CONSTANT (literal constants) kRegisters.
void TakeCommands(Recorder& recorder, const uint8_t* base, uint32_t device) {
  const uint32_t start = recorder.draw_commands;
  bool lost = false, want_dump = false;
  uint32_t initiator = 0, packets = 0;
  uint32_t stops[Recorder::kMaxSwitches + 1] = {};
  // Records for the encoder: target 0 the loads before the draw, 1 those after it.
  std::vector<uint32_t>& take = recorder.take;
  take.clear();
  const bool read = Guarded([&] {
    const uint32_t* sizes = recorder.draw_shader_dwords;
    uint32_t ranges[Recorder::kMaxSwitches + 1][2];
    const size_t range_count =
        CommandRanges(recorder, base, device, start, recorder.draw_limit, ranges, 0x40000);
    auto describe_pointers = [&]() -> std::string {
      std::string pointers = fmt::format(
          "start {:08X} limit {:08X} now {:08X} end {:08X}; call lr {:08X}; {} switches:",
          start, recorder.draw_limit, Load32(base, device + kDeviceCommandLimit),
          Load32(base, device + kDeviceCommandPointer), recorder.current_lr, recorder.switches);
      for (uint32_t k = 0; k < recorder.switches && k < Recorder::kMaxSwitches; ++k) {
        pointers += fmt::format(" [from {:08X}: {:08X} -> {:08X}, limit {:08X} -> {:08X}]",
                                recorder.switch_lr[k], recorder.switch_old_end[k],
                                recorder.switch_new_start[k], recorder.switch_old_limit[k],
                                recorder.switch_new_limit[k]);
      }
      pointers += "; ranges:";
      for (size_t r = 0; r < range_count; ++r) {
        pointers += fmt::format(" [{:08X}..{:08X} stopped {:08X}]", ranges[r][0], ranges[r][1],
                                stops[r]);
      }
      pointers += fmt::format(
          "; device: 13408 {:08X} 13728 {:08X} 15116 {:08X} 15120 {:08X} 15124 {:08X} 15136 "
          "{:08X} 15140 {:08X} 15144 {:08X}",
          Load32(base, device + 13408), Load32(base, device + 13728), Load32(base, device + 15116),
          Load32(base, device + 15120), Load32(base, device + 15124), Load32(base, device + 15136),
          Load32(base, device + 15140), Load32(base, device + 15144));
      // A trial walk from the device's pending-start field to the end: does it land exactly?
      {
        const uint32_t from = Load32(base, device + 15140), to = Load32(base, device + kDeviceCommandPointer);
        uint32_t w = from, n = 0;
        bool ok = to >= from && to - from < 0x40000;
        while (ok && w <= to) {
          const uint32_t packet = Load32(base, w);
          const uint32_t t = packet >> 30, c = ((packet >> 16) & 0x3FFF) + 1;
          if ((t == 0 && ((packet & 0x7FFF) >= 0x6000 || c > 0x400)) || (t == 3 && c > 0x1000) ||
              w + 4 * c > to) {
            ok = false;
            break;
          }
          w += 4 * (t == 3 || t == 0 ? 1 + c : t == 1 ? 3 : 1);
          ++n;
        }
        pointers += fmt::format("; trial walk from 15140 ({:08X}) to {:08X}: {} ({} packets, stopped {:08X})",
                                from, to, ok && w == to + 4 ? "lands" : "fails", n, w);
      }
      return pointers;
    };
    if (!range_count) {
      ++recorder.window_commands_lost;
      lost = true;
      if (recorder.window_dumps_logged < 80) {
        ++recorder.window_dumps_logged;
        REXLOG_INFO("TDU2 recorder: window of draw {} of frame {} (lr {:08X}, prim {} count {}; "
                    "no ranges, lost): {}",
                    recorder.window_draws, recorder.capture_frame, recorder.draw_lr,
                    recorder.draw_prim, recorder.draw_count, describe_pointers());
      }
      return;
    }
    for (size_t r = 0; r < range_count && !lost; ++r) {
    const uint32_t end = ranges[r][1];
    uint32_t at = ranges[r][0];
    while (at <= end) {
      bool skipped = false;
      for (const auto& [block_start, block_end] : recorder.blocks) {
        if (at >= block_start && at < block_end) {
          at = std::min((block_end + 3) & ~3u, end + 4);  // A block may end the range.
          skipped = true;
        }
      }
      if (skipped) continue;
      const uint32_t packet = Load32(base, at);
      const uint32_t type = packet >> 30;
      const uint32_t count = ((packet >> 16) & 0x3FFF) + 1;
      // Not command words (the walk left the buffer).
      if ((type == 0 && ((packet & 0x7FFF) >= 0x6000 || count > 0x400)) ||
          (type == 3 && count > 0x1000) || at + 4 * count > end) {
        break;
      }
      // Fetch constants and context registers as sent (the device shadow's texture slots aren't
      // what the XDK sends, and shader loads come with their own program settings): the context
      // runs and the fetch, bool and loop constants (the encoder keeps the frame list's ranges).
      auto put_fetch = [&](uint32_t first, uint32_t values_at, uint32_t n) {
        static constexpr uint32_t kWanted[2][2] = {{0x2000, 0x2400}, {0x4800, 0x4928}};
        for (const auto& [lo, hi] : kWanted) {
          const uint32_t from = std::max(first, lo), to = std::min(first + n, hi);
          if (from >= to) continue;
          take.push_back(RecHeader(kRecFetch, 0, to - from + 1));
          take.push_back(from);
          for (uint32_t r = from; r < to; ++r) take.push_back(Load32(base, values_at + 4 * (r - first)));
        }
      };
      if (type == 0) {
        if (packet & 0x8000) {
          put_fetch(packet & 0x7FFF, at + 4 * count, 1);  // One register: the last value stays.
        } else {
          put_fetch(packet & 0x7FFF, at + 4, count);
        }
      } else if (type == 3 && ((packet >> 8) & 0x7F) == 0x2D && count >= 2) {
        // SET_CONSTANT {type << 16 | index, values}: types 1 fetch, 2 bool, 3 loop constants, 4
        // registers (type 0, ALU constants, come from the shadow).
        const uint32_t offset_type = Load32(base, at + 4);
        const uint32_t kind = (offset_type >> 16) & 0xFF;
        static constexpr uint32_t kSetBases[] = {0, 0x4800, 0x4900, 0x4908, 0x2000};
        if (kind >= 1 && kind < std::size(kSetBases)) {
          put_fetch(kSetBases[kind] + (offset_type & 0x7FF), at + 8, count - 1);
        }
      }
      if (type == 3) {
        const uint32_t opcode = (packet >> 8) & 0x7F;
        // DRAW_INDX_2 {initiator}; DRAW_INDX {viz query, initiator}.
        if (opcode == 0x36 || (opcode == 0x22 && count >= 2)) {
          ++packets;
          if (!initiator) {
            initiator = Load32(base, at + (opcode == 0x36 ? 4 : 8));
          } else {
            // A second draw packet in the window: a draw the hooks didn't see.
            ++recorder.window_extra_packets;
            want_dump = true;
          }
        }
        // Loads after the draw packet are for the next call: checked against its shaders (a clear
        // or resolve has none: their own loads are dropped) and put after the draw.
        const uint32_t* check = initiator ? recorder.next_shader_dwords : sizes;
        const uint32_t check_other =
            initiator ? recorder.next_shader_other_dwords : recorder.draw_shader_other_dwords;
        const uint32_t out = initiator ? 1 : 0;
        // A load is the bound shader object's if its size is the object's (vertex: either
        // variant's).
        // A load before the draw packet whose size is no bound object's was always stale
        // memory read past an unseen segment switch (2026-10-31): rejected, and the window dumped.
        auto accepted = [&](uint32_t type, uint32_t dwords) {
          if (!dwords || dwords > 0x1000) return false;
          const bool sized = dwords == check[type] || (type == 0 && dwords == check_other);
          if (!initiator && !sized) {
            ++recorder.window_before_mismatched;
            want_dump = true;
          }
          return sized;
        };
        auto log_rejection = [&](const char* what, uint32_t target, uint32_t dwords) {
          if (recorder.rejections_logged >= 100) return;
          ++recorder.rejections_logged;
          REXLOG_INFO("TDU2 recorder: rejected {} {:08X} of {} dwords (bound vs {} / other "
                      "variant {}, ps {}; {}) at draw {} of frame {}",
                      what, target, dwords, check[0], check_other, check[1],
                      initiator ? "after the draw packet" : "before it", recorder.window_draws,
                      recorder.capture_frame);
        };
        if (opcode == 0x27) {
          // IM_LOAD {address | type, dwords}.
          const uint32_t target = Load32(base, at + 4), dwords = Load32(base, at + 8) & 0xFFFF;
          ++recorder.window_loads;
          if (target >= 0x20000000u || !accepted((target & 3) ? 1 : 0, dwords)) {
            ++recorder.window_loads_rejected;
            log_rejection("IM_LOAD", target, dwords);
            if (Dumping()) {
              REXLOG_INFO("RECDUMP rejected IM_LOAD {:08X} {} (sizes vs {} ps {}) at {:08X}/{:08X}",
                          target, dwords, sizes[0], sizes[1], at, end);
            }
          } else {
            PutShader(take, out, base, (target & 3) ? 1 : 0, target & ~3u,
                      0xA0000000u | (target & ~3u), dwords);
          }
        } else if (opcode == 0x2B) {
          // IM_LOAD_IMMEDIATE {type, dwords, microcode}.
          const uint32_t dwords = Load32(base, at + 8) & 0xFFFF;
          ++recorder.window_loads;
          if (!dwords || dwords + 2 > count ||
              !accepted((Load32(base, at + 4) & 3) ? 1 : 0, dwords)) {
            ++recorder.window_loads_rejected;
            log_rejection("IM_LOAD_IMMEDIATE", Load32(base, at + 4), dwords);
          } else {
            PutShader(take, out, base, (Load32(base, at + 4) & 3) ? 1 : 0, Physical(at + 12),
                      at + 12, dwords);
          }
        } else if (opcode == 0x2F) {
          // LOAD_ALU_CONSTANT {address, type << 16 | start, dwords}.
          static constexpr uint32_t kBases[] = {0x4000, 0x4800, 0x4900, 0x4908, 0x2000};
          const uint32_t address = Load32(base, at + 4) & 0x3FFFFFFF;
          const uint32_t offset_type = Load32(base, at + 8);
          const uint32_t kind = (offset_type >> 16) & 0xFF;
          const uint32_t dwords = Load32(base, at + 12) & 0xFFF;
          // Constants from the device's own shadow are read too late here (the game has set the
          // next draw's by now); the shadow comparison has them.
          const uint32_t device_physical = Physical(device);
          const bool from_device = address >= device_physical && address < device_physical + 0x4000;
          if (kind < std::size(kBases) && address < 0x20000000u && dwords <= 0x400 &&
              !from_device && (!initiator || check[0] || check[1])) {
            const uint32_t first = kBases[kind] + (offset_type & 0x7FF);
            const uint32_t n = first < 0x4A00 ? std::min(dwords, 0x4A00 - first) : 0;
            ++recorder.window_memory_loads;
            recorder.window_memory_load_dwords += n;
            ++recorder.window_memory_load_kinds[{first, n}];
            if (recorder.memory_loads_logged < 40 && first != 0x43F0) {
              ++recorder.memory_loads_logged;
              REXLOG_INFO("TDU2 recorder: LOAD_ALU_CONSTANT from game memory {:08X}: kind {} "
                          "registers {:04X}+{} (draw {} of frame {})",
                          address, kind, first, n, recorder.window_draws,
                          recorder.capture_frame);
            }
            take.push_back(RecHeader(kRecSet, out, n + 1));
            take.push_back(first);
            for (uint32_t i = 0; i < n; ++i) {
              take.push_back(Load32(base, 0xA0000000u | (address + 4 * i)));
            }
          }
        }
      }
      at += 4 * (type == 3 || type == 0 ? 1 + count : type == 1 ? 3 : 1);
    }
    stops[r] = at;
    if (Dumping()) {
      std::string line;
      for (uint32_t w = start + 4; w <= end;) {
        const uint32_t packet = Load32(base, w);
        const uint32_t t = packet >> 30, c = ((packet >> 16) & 0x3FFF) + 1;
        if (t == 0) {
          line += fmt::format(" t0:{:04X}x{}", packet & 0x7FFF, c);
          if ((packet & 0x7FFF) >= 0x4800 && (packet & 0x7FFF) < 0x48C0) {
            line += fmt::format("[{:08X} {:08X}]", Load32(base, w + 4), Load32(base, w + 8));
          }
        } else if (t == 3) {
          line += fmt::format(" op{:02X}", (packet >> 8) & 0x7F);
          if (((packet >> 8) & 0x7F) == 0x2F || ((packet >> 8) & 0x7F) == 0x2D) {
            line += fmt::format("[{:08X} {:08X} {:08X}]", Load32(base, w + 4), Load32(base, w + 8),
                                Load32(base, w + 12));
          }
        }
        w += 4 * (t == 3 || t == 0 ? 1 + c : t == 1 ? 3 : 1);
        if (line.size() > 1500) break;
      }
      REXLOG_INFO("RECDUMP draw commands (device {:08X}):{}", Physical(device), line);
    }
    // Only a walk that ends right at the last word written read commands all the way (past a
    // command buffer jump it reads stale words).
    if (at != end + 4) {
      ++recorder.window_commands_lost;
      take.clear();
      lost = true;
    }
    }
    if (lost) want_dump = true;
    bool good_switch = false;
    if (!want_dump && recorder.switches && recorder.good_switch_dumps_logged < 6) {
      ++recorder.good_switch_dumps_logged;
      want_dump = good_switch = true;
    }
    if (want_dump && (good_switch || recorder.window_dumps_logged < 80)) {
      if (!good_switch) ++recorder.window_dumps_logged;
      std::string pointers = describe_pointers();
      std::string line;
      for (size_t r = 0; r < range_count && line.size() < 1800; ++r) {
        if (r) line += " |";
        for (uint32_t w = ranges[r][0]; w <= ranges[r][1] && line.size() < 1800;) {
          bool in_block = false;
          for (const auto& [block_start, block_end] : recorder.blocks) {
            if (w >= block_start && w < block_end) {
              w = std::min((block_end + 3) & ~3u, ranges[r][1] + 4);
              in_block = true;
            }
          }
          if (in_block) {
            line += " [block]";
            continue;
          }
          const uint32_t packet = Load32(base, w);
          const uint32_t t = packet >> 30, c = ((packet >> 16) & 0x3FFF) + 1;
          if ((t == 0 && ((packet & 0x7FFF) >= 0x6000 || c > 0x400)) || (t == 3 && c > 0x1000) ||
              w + 4 * c > ranges[r][1]) {
            line += " ?";
            break;
          }
          if (t == 0) {
            line += fmt::format(" t0:{:04X}x{}", packet & 0x7FFF, c);
          } else if (t == 3) {
            const uint32_t op = (packet >> 8) & 0x7F;
            line += fmt::format(" op{:02X}", op);
            if (op == 0x27) {
              line += fmt::format("[{:08X} {}]", Load32(base, w + 4), Load32(base, w + 8) & 0xFFFF);
            } else if (op == 0x2B) {
              line += fmt::format("[imm{} {}]", Load32(base, w + 4) & 3, Load32(base, w + 8) & 0xFFFF);
            } else if (op == 0x36 || op == 0x22) {
              line += fmt::format("<DRAW {:08X}>", Load32(base, w + (op == 0x36 ? 4 : 8)));
            } else if (op == 0x2F) {
              line += fmt::format("[{:08X} {:08X} {}]", Load32(base, w + 4), Load32(base, w + 8),
                                  Load32(base, w + 12) & 0xFFF);
            }
          } else {
            line += fmt::format(" t{}", t);
          }
          w += 4 * (t == 3 || t == 0 ? 1 + c : t == 1 ? 3 : 1);
        }
      }
      REXLOG_INFO("TDU2 recorder: window of draw {} of frame {} (lr {:08X}, prim {} count {}; bound "
                  "vs {:08X} code {:08X} {} dw / other {} dw, ps {:08X} code {:08X} {} dw; {} draw "
                  "packets, {} ranges{}{}): {}:{}",
                  recorder.window_draws, recorder.capture_frame, recorder.draw_lr,
                  recorder.draw_prim, recorder.draw_count, recorder.draw_shader_objects[0],
                  VertexShaderAddress(base, recorder.draw_shader_objects[0]), sizes[0],
                  recorder.draw_shader_other_dwords, recorder.draw_shader_objects[1],
                  PixelShaderAddress(base, recorder.draw_shader_objects[1]), sizes[1], packets,
                  range_count, lost ? ", lost" : "", good_switch ? ", good" : "", pointers, line);
    }
  });
  if (!read) {
    LogFaultOnce("draw commands");
    return;
  }
  if (lost) {
    // The draw's words aren't readable: the bound objects' shaders (unpatched; better than the
    // last draw's).
    Guarded([&] {
      for (uint32_t type = 0; type < 2; ++type) {
        if (!recorder.draw_shader_objects[type]) continue;
        const uint32_t address = type ? PixelShaderAddress(base, recorder.draw_shader_objects[1])
                                      : VertexShaderAddress(base, recorder.draw_shader_objects[0]);
        const uint32_t dwords = recorder.draw_shader_dwords[type];
        if (address && dwords && dwords <= 0x2000) {
          PutShader(take, 0, base, type, address, 0xA0000000u | address, dwords);
        }
      }
    });
  }
  std::vector<uint32_t>& out = recorder.capture;
  out.push_back(RecHeader(kRecTakeBegin, 0, 0));
  out.insert(out.end(), take.begin(), take.end());
  out.push_back(RecHeader(kRecTakeEnd, 0, 1));
  out.push_back(lost && REXCVAR_GET(tdu2_record_drop_lost_draws) ? 1 : 0);
}

// tdu2_record_dirty_verify: registers of a skipped range that differ from what was seen.
void VerifySkipped(Recorder& recorder, const uint8_t* base, uint32_t device,
                   const tdu2::state::Region& region) {
  if (!REXCVAR_GET(tdu2_record_dirty_verify)) return;
  ++recorder.verify_skipped;
  for (uint32_t i = 0; i < region.count; ++i) {
    const uint32_t r = region.first_register + i;
    const uint32_t v = Load32(base, device + region.device_offset + 4 * i);
    if (recorder.shadow_seen[r] == v) continue;
    if (r >= 0x4800 && r < 0x48C0 && !(v & 3) && !((v ^ GetEncoder().mirror[r]) & ~3u)) continue;
    ++recorder.verify_changed;
  }
}

// Brings the frame list up to the device's current state (at every recorded call's entry; the
// XDK's own flushes inside clears and resolves clear the dirty masks, so the state they consume
// is taken before them).
void Sync(Recorder& recorder, const uint8_t* base, uint32_t device, bool in_end_tiling = false) {
  std::vector<uint32_t>& out = recorder.capture;
  // The vertices the game wrote after the last BeginVertices.
  if (recorder.vertices_pending) {
    const size_t header = out.size();
    out.push_back(RecHeader(kRecVertices, 0, recorder.vertices_dwords));
    out.resize(header + 1 + recorder.vertices_dwords);
    uint32_t* slot = out.data() + header + 1;
    if (!recorder.vertices_pointer ||
        !Guarded([&] {
          for (uint32_t i = 0; i < recorder.vertices_dwords; ++i) {
            slot[i] = Load32(base, recorder.vertices_pointer + 4 * i);
          }
        })) {
      LogFaultOnce("BeginVertices data");
      out.resize(header);
    }
    recorder.vertices_pending = false;
  }
  if (recorder.resolve_commands) {
    TakeResolveCommands(recorder, base, device);
    recorder.resolve_commands = 0;
  }
  if (recorder.draw_commands) {
    TakeCommands(recorder, base, device);
    recorder.draw_commands = 0;
  }
  if (recorder.end_tiling_pending && !in_end_tiling) {
    out.push_back(RecHeader(kRecEndTiling, 0, 0));
    recorder.end_tiling_pending = false;
  }
  // Frames end at the game's present (tdu2_rec_present), numbered by the presents before them:
  // the guest swap count moves at times that cut some frames before their last resolve.
  const uint64_t frame = recorder.presents;
  if (!recorder.capture_started || frame != recorder.capture_frame) {
    if (recorder.capture_started) {
      ++recorder.window_frames;
      // The backend may wait for it at its swap while the encoder finishes it.
      rex::system::native_frames::Announce(recorder.capture_frame);
    }
    recorder.capture_started = true;
    recorder.capture_frame = frame;
    out.insert(out.end(), {RecHeader(kRecFrame, 0, 2), uint32_t(frame), uint32_t(frame >> 32)});
  }
  // Constants by the dirty masks (a set bit: 16 registers, MSB first).
  const uint32_t constant_regions[2][3] = {{kDeviceVertexConstantsDirty, 0x4000, 1920},
                                           {kDevicePixelConstantsDirty, 0x4400, 6016}};
  for (const auto& [dirty_offset, first, offset] : constant_regions) {
    uint64_t dirty = Load64(base, device + dirty_offset);
    while (dirty) {
      const uint32_t chunk = uint32_t(std::countl_zero(dirty));
      dirty &= ~(uint64_t(1) << (63 - chunk));
      out.push_back(RecHeader(kRecConst, 0, 17));
      out.push_back(first + 16 * chunk);
      for (uint32_t i = 0; i < 16; ++i) out.push_back(Load32(base, device + offset + 64 * chunk + 4 * i));
    }
  }
  // The smaller ranges by comparison (all of every call's registers compared was ~13% of the
  // render thread). Those the XDK marks dirty when it changes them are skipped while their mask is
  // clear: device+0x18 for the fetch constants, device+0x10 for bool/loop constants and the
  // context runs at 0x2000, 0x2100 and 0x2300 (none of them changed with its mask clear over 63
  // million calls, 2026-11-01). 0x2180 and 0x2200 change with every mask clear: always compared.
  const bool dirty_skip = REXCVAR_GET(tdu2_record_dirty_skip);
  const bool context_clean = dirty_skip && !Load64(base, device + kDeviceContextDirty);
  const bool fetch_clean = dirty_skip && !Load64(base, device + kDeviceFetchDirty);
  for (const tdu2::state::Region& region : tdu2::state::kRegions) {
    switch (region.first_register) {
      case 0x4000:
      case 0x4400:
        continue;
      case 0x4800:
        if (fetch_clean) {
          VerifySkipped(recorder, base, device, region);
          continue;
        }
        break;
      case 0x4900:
      case 0x2000:
      case 0x2100:
      case 0x2300:
        if (context_clean) {
          VerifySkipped(recorder, base, device, region);
          continue;
        }
        break;
      default:
        break;
    }
    CaptureDeltas(recorder, base, device + region.device_offset, region.first_register,
                  region.count);
  }
}

// At a draw with --tdu2_record_check: registers of the device shadow the mirror does not have.
void Check(Recorder& recorder, const uint8_t* base, uint32_t device) {
  for (size_t r = 0; r < std::size(tdu2::state::kRegions); ++r) {
    const tdu2::state::Region& region = tdu2::state::kRegions[r];
    for (uint32_t i = 0; i < region.count; ++i) {
      if (GetEncoder().mirror[region.first_register + i] !=
          Load32(base, device + region.device_offset + 4 * i)) {
        ++recorder.window_missed[r];
      }
    }
  }
}

void LogWindow(Recorder& recorder) {
  const auto now = std::chrono::steady_clock::now();
  if (now - recorder.window_start < std::chrono::seconds(5) || !recorder.window_frames) return;
  const double frames = double(recorder.window_frames);
  recorder.window_words = GetEncoder().published_words.exchange(0);
  std::string missed;
  for (size_t r = 0; r < std::size(tdu2::state::kRegions); ++r) {
    if (recorder.window_missed[r]) {
      missed += fmt::format(" {} {:.1f}", tdu2::state::kRegions[r].name,
                            recorder.window_missed[r] / double(recorder.window_draws));
    }
  }
  REXLOG_INFO(
      "TDU2 recorder: {:.0f} words ({:.1f} KB)/frame, {:.0f} draws/frame, {:.3f} ms/frame "
      "recording; {:.1f} draws/frame without their command words, shader loads {:.0f}/frame "
      "({:.1f} rejected, {:.2f} before the packet of other sizes, {:.2f} extra draw packets); "
      "room calls {:.2f}/frame ({:.2f} inside a kick, {:.2f} none, {:.2f} taken); resolves {:.0f}/frame ({:.2f} across a segment switch, {:.2f} without a "
      "range, {:.2f} without a draw); dynamic vertices copied {:.0f} KB/frame; constant blocks "
      "from game memory {:.1f}/frame ({:.0f} dwords;{}); missed registers/draw:{}",
      recorder.window_words / frames, recorder.window_words * 4 / frames / 1024,
      recorder.window_draws / frames, recorder.window_ns / frames / 1e6,
      recorder.window_commands_lost / frames,
      recorder.window_loads / frames,
      recorder.window_loads_rejected / frames, recorder.window_before_mismatched / frames,
      recorder.window_extra_packets / frames, recorder.window_room_begin / frames,
      recorder.window_room_nested / frames, recorder.window_room_none / frames, recorder.window_room_taken / frames,
      recorder.window_resolves / frames,
      recorder.window_resolve_switches / frames, recorder.window_resolve_no_range / frames,
      recorder.window_resolve_no_draw / frames, recorder.window_dynamic_bytes / frames / 1024,
      recorder.window_memory_loads / frames, recorder.window_memory_load_dwords / frames,
      [&] {
        std::string kinds;
        for (const auto& [key, n] : recorder.window_memory_load_kinds) {
          kinds += fmt::format(" {:04X}+{}: {:.1f}", key.first, key.second, n / frames);
        }
        return kinds;
      }(),
      missed.empty() ? std::string(" none") : missed);
  recorder.window_memory_load_kinds.clear();
  recorder.window_dynamic_bytes = 0;
  recorder.window_memory_loads = recorder.window_memory_load_dwords = 0;
  recorder.window_before_mismatched = 0;
  recorder.window_extra_packets = 0;
  recorder.window_room_begin = recorder.window_room_none = recorder.window_room_taken = 0;
  recorder.window_room_nested = 0;
  recorder.window_frames = recorder.window_words = recorder.window_draws = recorder.window_ns = 0;
  recorder.window_commands_lost = recorder.window_loads = recorder.window_loads_rejected = 0;
  recorder.window_resolves = recorder.window_resolve_no_range = recorder.window_resolve_no_draw =
      recorder.window_resolve_switches = 0;
  std::fill(std::begin(recorder.window_missed), std::end(recorder.window_missed), 0);
  if (recorder.verify_skipped) {
    REXLOG_INFO("TDU2 recorder: dirty verify: {} ranges skipped, {} registers changed in them",
                recorder.verify_skipped, recorder.verify_changed);
  }
  if (!recorder.window_waits.empty()) {
    std::string waits;
    for (const auto& [caller, counts] : recorder.window_waits) {
      waits += fmt::format(" {:08X}: {:.2f} ({:.2f} this frame's, {:.2f} spun)", caller,
                           counts[0] / frames, counts[1] / frames, counts[2] / frames);
    }
    REXLOG_INFO("TDU2 recorder: fence waits/frame by caller:{}", waits);
    recorder.window_waits.clear();
  }
  recorder.window_start = now;
}

// Runs `emit` after bringing the state up to date, timing the recorder's work.
template <typename Emit>
void Record(PPCContext& ctx, uint8_t* base, bool draw, Emit&& emit) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  // Timing every call (three clock reads) cost ~5% of the render thread: one in kTimedCalls.
  constexpr uint64_t kTimedCalls = 32;
  const bool timed = ++recorder.calls % kTimedCalls == 0;
  const auto start = timed ? std::chrono::steady_clock::now()
                           : std::chrono::steady_clock::time_point();
  recorder.next_shader_dwords[0] = recorder.next_shader_dwords[1] = 0;
  recorder.next_shader_other_dwords = 0;
  if (draw) {
    Guarded([&] {
      recorder.next_shader_dwords[0] =
          VertexShaderDwords(base, Load32(base, ctx.r3.u32 + kDeviceVertexShader)) >> 2;
      recorder.next_shader_other_dwords =
          VertexShaderOtherDwords(base, Load32(base, ctx.r3.u32 + kDeviceVertexShader)) >> 2;
      recorder.next_shader_dwords[1] =
          PixelShaderDwords(base, Load32(base, ctx.r3.u32 + kDevicePixelShader)) >> 2;
    });
  }
  BeginCapture(recorder);
  // EndTiling's own calls (its resolves) are inside it.
  const uint32_t lr = uint32_t(ctx.lr);
  recorder.current_lr = lr;
  recorder.device = ctx.r3.u32;
  Sync(recorder, base, ctx.r3.u32, lr >= 0x883BBCA8 && lr < 0x883BC158);
  recorder.switches = 0;
  recorder.blocks.clear();
  // Encoding here: the emit's checks read the mirror as of this call.
  if (!recorder.worker_mode) EncodeHere(recorder);
  bool mark_draw = false;
  if (draw) {
    mark_draw = Guarded([&] {
      recorder.draw_commands = Load32(base, ctx.r3.u32 + kDeviceCommandPointer);
      recorder.draw_limit = Load32(base, ctx.r3.u32 + kDeviceCommandLimit);
      recorder.draw_lr = lr;
      recorder.draw_shader_objects[0] = Load32(base, ctx.r3.u32 + kDeviceVertexShader);
      recorder.draw_shader_objects[1] = Load32(base, ctx.r3.u32 + kDevicePixelShader);
      recorder.draw_shader_dwords[0] = VertexShaderDwords(base, recorder.draw_shader_objects[0]) >> 2;
      recorder.draw_shader_dwords[1] = PixelShaderDwords(base, recorder.draw_shader_objects[1]) >> 2;
      recorder.draw_shader_other_dwords =
          VertexShaderOtherDwords(base, recorder.draw_shader_objects[0]) >> 2;
    });
    if (!mark_draw) recorder.draw_commands = 0;
  }
  fl::FrameList& call = recorder.call;
  call.Clear(recorder.capture_frame);
  recorder.vertices_slot = SIZE_MAX;
  recorder.mark_resolve = false;
  const bool emitted = Guarded([&] { emit(call); });
  if (!emitted) {
    call.words.clear();
    static std::atomic<uint32_t> logged{0};
    if (logged.fetch_add(1) < 8) {
      REXLOG_WARN("TDU2 recorder: unreadable guest memory in the call from {:08X} (r4 {:08X} r5 "
                  "{:08X} r6 {:08X} r7 {:08X} r8 {:08X})",
                  uint32_t(ctx.lr), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
    }
  }
  std::vector<uint32_t>& out = recorder.capture;
  if (mark_draw) {
    out.push_back(RecHeader(kRecMarkDraw, 0, 0));
    if (call.words.size() > 5 && fl::HeaderCommand(call.words[0]) == fl::kDraw) {
      recorder.draw_prim = call.words[2];
      recorder.draw_count = call.words[5];
    }
  }
  if (recorder.mark_resolve) out.push_back(RecHeader(kRecMarkResolve, 0, 0));
  if (emitted && recorder.vertices_slot != SIZE_MAX) {
    out.insert(out.end(), {RecHeader(kRecMarkVertices, 0, 1), uint32_t(recorder.vertices_slot)});
    recorder.vertices_pending = true;
  }
  if (!call.words.empty()) {
    out.push_back(RecHeader(kRecWords, 0, uint32_t(call.words.size())));
    out.insert(out.end(), call.words.begin(), call.words.end());
  }
  EndCapture(recorder, false);
  if (draw) {
    ++recorder.window_draws;
    if (REXCVAR_GET(tdu2_record_check)) Check(recorder, base, ctx.r3.u32);
  }
  if (timed) {
    recorder.window_ns += kTimedCalls * uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                     std::chrono::steady_clock::now() - start)
                                                     .count());
    LogWindow(recorder);
  }
}

// --- The verification dump (tdu2_record_dump_frame) ---

uint32_t g_sequence = 0;
uint64_t g_sequence_frame = 0;

bool Dumping() {
  const int32_t first = REXCVAR_GET(tdu2_record_dump_frame);
  if (first <= 0) return false;
  const uint64_t frame = rex::kernel::xboxkrnl::GetGuestSwapCount();
  if (frame != g_sequence_frame) {
    g_sequence_frame = frame;
    g_sequence = 0;
  }
  return frame >= uint64_t(first) && frame <= uint64_t(first) + 2;
}

// Per state region, a hash of the device shadow's values (tdu2_state_regions.h).
std::string RegionHashes(const uint8_t* base, uint32_t device) {
  std::string out;
  uint32_t values[1024];
  for (const tdu2::state::Region& region : tdu2::state::kRegions) {
    for (uint32_t i = 0; i < region.count; ++i) {
      values[i] = Load32(base, device + region.device_offset + 4 * i);
    }
    out += fmt::format(" {:08X}", tdu2::state::Hash(values, region.count));
  }
  return out;
}

void LogDrawUnguarded(const char* kind, PPCContext& ctx, uint8_t* base, uint32_t prim,
                      uint32_t count, uint32_t dma);

void LogDraw(const char* kind, PPCContext& ctx, uint8_t* base, uint32_t prim, uint32_t count,
             uint32_t dma) {
  if (!Guarded([&] { LogDrawUnguarded(kind, ctx, base, prim, count, dma); })) {
    LogFaultOnce("the verification dump");
  }
}

void LogDrawUnguarded(const char* kind, PPCContext& ctx, uint8_t* base, uint32_t prim,
                      uint32_t count, uint32_t dma) {
  const uint32_t device = ctx.r3.u32;
  REXLOG_INFO("RECSTATE {} {}{}", rex::kernel::xboxkrnl::GetGuestSwapCount(), g_sequence,
              RegionHashes(base, device));
  if (REXCVAR_GET(tdu2_record_dump_values_count) == int32_t(count)) {
    for (const tdu2::state::Region& region : tdu2::state::kRegions) {
      for (uint32_t i = 0; i < region.count; i += 8) {
        std::string line;
        for (uint32_t j = i; j < std::min(i + 8, region.count); ++j) {
          line += fmt::format(" {:08X}", Load32(base, device + region.device_offset + 4 * j));
        }
        REXLOG_INFO("RECVAL {} {:04X}{}", g_sequence, region.first_register + i, line);
      }
    }
  }
  REXLOG_INFO(
      "RECDUMP {} {} {} prim {} count {} dma {:08X} vs {:08X} ps {:08X} surf {:08X} c0 {:08X} "
      "d {:08X} f95 {:08X} {:08X} r5 {:08X} isize {}",
      rex::kernel::xboxkrnl::GetGuestSwapCount(), g_sequence++, kind, prim, count, dma,
      VertexShaderAddress(base, Load32(base, device + kDeviceVertexShader)),
      PixelShaderAddress(base, Load32(base, device + kDevicePixelShader)),
      Load32(base, device + kDeviceSurfaceInfo), Load32(base, device + kDeviceColorInfo),
      Load32(base, device + kDeviceDepthInfo), Load32(base, device + 1152 + 4 * 0xBE),
      Load32(base, device + 1152 + 4 * 0xBF), ctx.r5.u32,
      (Load32(base, Load32(base, device + kDeviceIndexBuffer)) & 0x80000000u) ? 4 : 2);
}

// The index data a DrawIndexedVertices reads: guest physical address and index size.
std::pair<uint32_t, uint32_t> IndexData(const uint8_t* base, uint32_t device,
                                        uint32_t start_index) {
  const uint32_t index_buffer = Load32(base, device + kDeviceIndexBuffer);
  if (!index_buffer) return {0, 2};
  // Bit 31 of the flags word: 32-bit indices.
  const uint32_t index_size = (Load32(base, index_buffer) & 0x80000000u) ? 4 : 2;
  return {Physical(Load32(base, index_buffer + 24) + start_index * index_size), index_size};
}

}  // namespace

// FNV-1a over guest physical memory as it is now.
uint32_t HashGuest(const uint8_t* base, uint32_t physical, uint32_t bytes) {
  const uint8_t* data = base + (0xA0000000u | (physical & 0x1FFFFFFFu));
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < bytes; ++i) hash = (hash ^ data[i]) * 16777619u;
  return hash;
}

// The same in 8-byte words (bytes rounded down to 8), for the larger samples; v2 hashes alike.
uint32_t HashGuestWords(const uint8_t* base, uint32_t physical, uint32_t bytes) {
  const uint8_t* data = base + (0xA0000000u | (physical & 0x1FFFFFFFu));
  uint64_t hash = 14695981039346656037ull;
  for (uint32_t i = 0; i + 8 <= bytes; i += 8) {
    uint64_t value;
    std::memcpy(&value, data + i, 8);
    hash = (hash ^ value) * 1099511628211ull;
  }
  return uint32_t(hash ^ (hash >> 32));
}

// Diagnostics (tdu2_record_hash_indices / _vertices): after the draw command just put, a hash of
// its index data (0: none) and of each vertex buffer its fetch constants name, {slot, address,
// bytes, hash}, for the replay to check the data didn't change in between.
void AppendHashes(fl::FrameList& list, const uint8_t* base, uint32_t index_bytes, uint32_t dma) {
  const bool indices = REXCVAR_GET(tdu2_record_hash_indices);
  const bool vertices = REXCVAR_GET(tdu2_record_hash_vertices);
  if (!indices && !vertices) return;
  std::vector<uint32_t>& words = list.words;
  const size_t header = words.size() - 8;
  words.push_back(dma && index_bytes ? HashGuest(base, dma, index_bytes) : 0);
  if (vertices) {
    Recorder& recorder = GetRecorder();
    const size_t count_at = words.size();
    words.push_back(0);
    for (uint32_t slot = 0; slot < 95; ++slot) {
      const uint32_t word0 = GetEncoder().mirror[0x4800 + 2 * slot];
      const uint32_t word1 = GetEncoder().mirror[0x4801 + 2 * slot];
      if ((word0 & 3) != 3) continue;
      const uint32_t address = word0 & 0x1FFFFFFCu;
      const uint32_t bytes = std::min(((word1 >> 2) & 0xFFFFFFu) * 4, 65536u) & ~7u;
      if (!address || !bytes) continue;
      // Once a frame list per buffer (the data the replay should see is the first draw's).
      const uint64_t key = (uint64_t(address) << 32) | bytes;
      if (recorder.vertex_hash_frame != list.frame) {
        recorder.vertex_hash_frame = list.frame;
        recorder.vertex_hashes.clear();
      }
      auto it = recorder.vertex_hashes.find(key);
      if (it == recorder.vertex_hashes.end()) {
        it = recorder.vertex_hashes.emplace(key, HashGuestWords(base, address, bytes)).first;
      }
      words.insert(words.end(), {slot, address, bytes, it->second});
      ++words[count_at];
    }
    // Textures (fetch constants 0-31, type 2): the first 64 KB at their base, as slot 96 + k.
    for (uint32_t k = 0; k < 32; ++k) {
      const uint32_t word0 = GetEncoder().mirror[0x4800 + 6 * k];
      const uint32_t word1 = GetEncoder().mirror[0x4801 + 6 * k];
      if ((word0 & 3) != 2) continue;
      const uint32_t address = word1 & 0x1FFFF000u;
      if (!address) continue;
      const uint64_t key = (uint64_t(address) << 32) | 65536u;
      auto it = recorder.vertex_hashes.find(key);
      if (it == recorder.vertex_hashes.end()) {
        it = recorder.vertex_hashes.emplace(key, HashGuestWords(base, address, 65536)).first;
      }
      words.insert(words.end(), {96 + k, address, 65536u, it->second});
      ++words[count_at];
    }
  }
  words[header] = fl::Header(fl::kDraw, uint32_t(words.size() - header - 1));
}

// The vertex buffers on fetch slot 94 (the game's per-object dynamic streams) change after the
// draw, before the frame is replayed (seen with tdu2_record_hash_vertices): the draw takes a copy
// (kVertexData, right after its kDraw).
constexpr uint32_t kDynamicVerticesSlot = 94;
constexpr uint32_t kDynamicVerticesMaxBytes = 512 * 1024;

void PutDynamicVertices(fl::FrameList& list, const uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record_copy_dynamic_vertices)) return;
  Recorder& recorder = GetRecorder();
  const uint32_t word0 = GetEncoder().mirror[0x4800 + 2 * kDynamicVerticesSlot];
  const uint32_t word1 = GetEncoder().mirror[0x4801 + 2 * kDynamicVerticesSlot];
  if ((word0 & 3) != 3) return;
  const uint32_t dwords = (word1 >> 2) & 0xFFFFFFu;
  if (!dwords || dwords * 4 > kDynamicVerticesMaxBytes) return;
  // Only buffers seen changing (the slot also has static ones): a sample's hash, compared with
  // the last one seen; changes in two frames in a row mark the buffer dynamic for the next 60
  // frames (buffers being loaded change once).
  uint64_t sample = 0;
  if (!Guarded([&] {
        // 16 pieces of 64 bytes spread over the buffer (some are rewritten in part).
        const uint8_t* data = base + (0xA0000000u | (word0 & 0x1FFFFFFCu));
        const uint32_t bytes = dwords * 4, chunk = std::min(bytes, 64u) & ~7u;
        for (uint32_t piece = 0; piece < 16; ++piece) {
          const uint32_t at = uint32_t(uint64_t(bytes - chunk) * piece / 15) & ~7u;
          for (uint32_t i = 0; i < chunk; i += 8) {
            uint64_t value;
            std::memcpy(&value, data + at + i, 8);
            sample = (sample ^ value) * 0x100000001B3ull;
          }
        }
      })) {
    return;
  }
  const uint32_t physical = word0 & 0x1FFFFFFCu;
  auto& seen = recorder.dynamic_buffers[(uint64_t(physical) << 32) | dwords];
  if (seen.frame != list.frame) {
    const bool changed = seen.frame != UINT64_MAX && seen.hash != sample;
    if (changed && seen.changed_frame + 1 == list.frame) seen.dynamic_until = list.frame + 60;
    if (changed) seen.changed_frame = list.frame;
    seen.hash = sample;
    seen.frame = list.frame;
  }
  if (recorder.dynamic_buffers.size() > 65536) recorder.dynamic_buffers.clear();
  if (seen.dynamic_until < list.frame || seen.frame == UINT64_MAX) return;
  std::vector<uint32_t>& words = list.words;
  const size_t header = words.size();
  words.push_back(fl::Header(fl::kVertexData, 3 + dwords));
  words.insert(words.end(), {kDynamicVerticesSlot, word0, word1});
  // As the guest stores it (one copy; the replay puts it back as is).
  const uint32_t address = 0xA0000000u | (word0 & 0x1FFFFFFCu);
  words.resize(header + 4 + dwords);
  if (!Guarded([&] { std::memcpy(words.data() + header + 4, base + address, dwords * 4); })) {
    words.resize(header);
    return;
  }
  recorder.window_dynamic_bytes += dwords * 4;
}

// DrawIndexedVertices (sub_883B5150: r4 primitive, r5 base vertex (written to 0x2102), r6 start
// index, r7 index count).
void tdu2_rec_draw_indexed(PPCContext& ctx, uint8_t* base) {
  std::pair<uint32_t, uint32_t> index = {0, 2};
  if (!Guarded([&] { index = IndexData(base, ctx.r3.u32, ctx.r6.u32); })) {
    LogFaultOnce("an index buffer");
  }
  const auto [dma, index_size] = index;
  Record(ctx, base, true, [&](fl::FrameList& list) {
    list.Put(fl::kDraw,
             {0, ctx.r4.u32 & 0x3F, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, dma, index_size});
    AppendHashes(list, base, ctx.r7.u32 * index_size, dma);
    PutDynamicVertices(list, base);
  });
  if (Dumping()) LogDraw("indexed", ctx, base, ctx.r4.u32 & 0x3F, ctx.r7.u32, dma);
}

// DrawVertices (sub_883B4D60: r4 primitive, r5 start, r6 count).
void tdu2_rec_draw(PPCContext& ctx, uint8_t* base) {
  Record(ctx, base, true, [&](fl::FrameList& list) {
    list.Put(fl::kDraw, {1, ctx.r4.u32 & 0x3F, 0, ctx.r5.u32, ctx.r6.u32, 0, 0});
    AppendHashes(list, base, 0, 0);
    PutDynamicVertices(list, base);
  });
  if (Dumping()) LogDraw("auto", ctx, base, ctx.r4.u32 & 0x3F, ctx.r6.u32, 0);
}

// The XDK's command segment switch (sub_883B78B0, r3 device): the old segment's last word...
void tdu2_rec_segment_begin(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  recorder.in_kick = true;
  const uint32_t k = recorder.switches++;
  if (k < Recorder::kMaxSwitches) {
    recorder.switch_lr[k] = uint32_t(ctx.lr);
    recorder.switch_new_start[k] = recorder.switch_new_limit[k] = 0;
    Guarded([&] {
      recorder.switch_old_end[k] = Load32(base, ctx.r3.u32 + kDeviceCommandPointer);
      recorder.switch_old_limit[k] = Load32(base, ctx.r3.u32 + kDeviceCommandLimit);
    });
  }
}

// ...and at 883B799C (r3 the new write pointer) the new one's start.
void tdu2_rec_segment_end(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  recorder.in_kick = false;
  const uint32_t k = recorder.switches - 1;
  if (recorder.switches && k < Recorder::kMaxSwitches) {
    recorder.switch_new_start[k] = ctx.r3.u32;
    // r31 still holds the device here (restored after this point).
    Guarded([&] { recorder.switch_new_limit[k] = Load32(base, ctx.r31.u32 + kDeviceCommandLimit); });
    // Nothing moved (the kick had nothing to do, or only aligned the pointer in place): no
    // switch to walk across. A pointer that moved without the limit is the kick's 32-byte
    // alignment, whose gap the walk must skip, so that one stays.
    if (recorder.switch_new_start[k] == recorder.switch_old_end[k] &&
        recorder.switch_new_limit[k] == recorder.switch_old_limit[k]) {
      --recorder.switches;
    }
  }
}

// The XDK's room function (sub_883B6AE8: r3 device, r4 dwords): when the kick didn't switch
// segments, this takes a new one (device+48 = its start - 4, new limits at +52/+56) - the switch
// the hooks above don't see, which left ~0.1 draws a frame a frame with unreadable words (and
// their shader loads missing, so the draws after them kept a stale shader: the flashes).
void tdu2_rec_room_begin(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  ++recorder.window_room_begin;
  if (recorder.in_kick) {
    // The kick's own room call: the kick's hooks record that switch.
    ++recorder.window_room_nested;
    return;
  }
  recorder.room_recording = true;
  const uint32_t k = recorder.switches++;
  if (k < Recorder::kMaxSwitches) {
    recorder.switch_lr[k] = uint32_t(ctx.lr);
    recorder.switch_new_start[k] = recorder.switch_new_limit[k] = 0;
    Guarded([&] {
      recorder.switch_old_end[k] = Load32(base, ctx.r3.u32 + kDeviceCommandPointer);
      recorder.switch_old_limit[k] = Load32(base, ctx.r3.u32 + kDeviceCommandLimit);
    });
  }
}

// ...and its exit (883B6C10: r3 the new segment's start, 0 for none; r31 the device).
void tdu2_rec_room_end(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  if (!recorder.room_recording || !recorder.switches) return;
  recorder.room_recording = false;
  const uint32_t k = recorder.switches - 1;
  if (!ctx.r3.u32) {
    // No segment taken: nothing to walk across.
    ++recorder.window_room_none;
    --recorder.switches;
    return;
  }
  ++recorder.window_room_taken;
  if (k < Recorder::kMaxSwitches) {
    Guarded([&] {
      recorder.switch_new_start[k] = Load32(base, ctx.r31.u32 + kDeviceCommandPointer);
      recorder.switch_new_limit[k] = Load32(base, ctx.r31.u32 + kDeviceCommandLimit);
    });
  }
}

// The XDK's command-ring data allocator (sub_883B6A00, r4 dwords)...
void tdu2_rec_alloc_begin(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  recorder.block_dwords = ctx.r4.u32;
}

// ...and its result (r3: the block, or 0).
void tdu2_rec_alloc_end(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  if (ctx.r3.u32 && recorder.blocks.size() < 64) {
    recorder.blocks.emplace_back(ctx.r3.u32 - 16, ctx.r3.u32 + 4 * recorder.block_dwords);
  }
}

// The XDK present (sub_883BADC0, r3 device): the frame's last calls are done, so it ends here
// (the next call starts the next frame list).
void tdu2_rec_present(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  BeginCapture(recorder);
  ++recorder.presents;
  Guarded([&] { recorder.present_fence = Load32(base, ctx.r3.u32 + kDeviceFenceIssued); });
  Sync(recorder, base, ctx.r3.u32);
  recorder.switches = 0;
  recorder.blocks.clear();
  EndCapture(recorder, true);
}

// The XDK's fence wait (sub_883B7CF8: r3 device, r4 fence): counted by caller (LogWindow).
// The present (sub_883BADC0) waits for the fence it saved at the previous present (device+15152,
// loaded into r4 at 883BB3A4): the GPU side at most one frame behind. tdu2_frames_in_flight 2 makes
// it wait for the one before that instead (the fences stay honest: the game still sees the replay's
// progress through them).
REXCVAR_DEFINE_INT32(tdu2_frames_in_flight, 1, "TDU2",
                     "Frames the game may run ahead of the GPU side at its present (1 as the XDK, 2)");
void tdu2_present_wait_fence(PPCContext& ctx, uint8_t* base) {
  (void)base;
  static uint32_t older = 0;
  const uint32_t previous = ctx.r4.u32;
  if (REXCVAR_GET(tdu2_frames_in_flight) >= 2 && previous && older) ctx.r4.u32 = older;
  older = previous;
}

// The fence wait's poll loop (sub_883B7CF8 at 883B7DB0, after it has kicked the command buffer:
// r31 device, r30 fence): the XDK spins on the completed fence word, which held a core at 100%
// whatever the frame rate (43% of the render thread at a 120 cap). The thread sleeps instead until
// the GPU side writes a CPU-visible result (rex::system::SignalGpuWrite) and the fence is done;
// after 100 ms the XDK's own loop takes over again.
REXCVAR_DEFINE_BOOL(tdu2_fence_block, true, "TDU2",
                    "Sleep in the XDK's fence wait until the GPU side writes the fence instead of "
                    "spinning");
REXCVAR_DEFINE_INT32(tdu2_fence_spin_us, 0, "TDU2",
                     "Microseconds the fence wait yield-spins before it sleeps (0 sleeps at once)");
void tdu2_fence_spin_wait(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_fence_block)) return;
  const uint32_t device = ctx.r31.u32, fence = ctx.r30.u32;
  const auto pending = [&] {
    const uint32_t issued = Load32(base, device + kDeviceFenceIssued);
    const uint32_t completed = Load32(base, Load32(base, device + kDeviceFenceCompleted));
    return issued - fence < issued - completed;
  };
  // A short yield-spin first: a blocked thread wakes tens of microseconds late, and uncapped that
  // lateness is on the critical path (the replay thread idles until the next list comes).
  const auto now = std::chrono::steady_clock::now();
  const auto spin_until = now + std::chrono::microseconds(REXCVAR_GET(tdu2_fence_spin_us));
  while (std::chrono::steady_clock::now() < spin_until) {
    if (!pending()) return;
    std::this_thread::yield();
  }
  const auto deadline = now + std::chrono::milliseconds(100);
  while (std::chrono::steady_clock::now() < deadline) {
    // Sleeps until the completed fence word changes (the GPU side wakes only this word's waiters).
    const auto* word = reinterpret_cast<const volatile uint32_t*>(
        base + Load32(base, device + kDeviceFenceCompleted));
    const uint32_t seen = *word;
    if (!pending()) return;
    rex::system::WaitForGpuWord(word, seen, std::chrono::microseconds(2000));
  }
}

void tdu2_rec_fence_wait(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  const uint32_t fence = ctx.r4.u32;
  Guarded([&] {
    const uint32_t issued = Load32(base, ctx.r3.u32 + kDeviceFenceIssued);
    const uint32_t completed = Load32(base, Load32(base, ctx.r3.u32 + kDeviceFenceCompleted));
    auto& counts = recorder.window_waits[uint32_t(ctx.lr)];
    ++counts[0];
    if (int32_t(fence - recorder.present_fence) > 0) ++counts[1];
    if (issued - fence < issued - completed) ++counts[2];
  });
}

// BeginVertices (sub_883B42B8: r4 primitive, r5 vertex count, r6 stride; returns where the game
// writes the vertices, in the command buffer): the draw goes into the frame list with room for
// the vertices, copied at the next call (tdu2_rec_begin_vertices_return gives the pointer).
void tdu2_rec_draw_up(PPCContext& ctx, uint8_t* base) {
  Record(ctx, base, true, [&](fl::FrameList& list) {
    const uint32_t dwords = std::min(ctx.r5.u32 * ctx.r6.u32 / 4, 65536u);
    std::vector<uint32_t>& words = list.words;
    words.push_back(fl::Header(fl::kDraw, 9 + dwords));
    words.insert(words.end(), {2, ctx.r4.u32 & 0x3F, 0, 0, ctx.r5.u32, 0, 0, ctx.r6.u32, dwords});
    Recorder& recorder = GetRecorder();
    recorder.vertices_slot = words.size();
    recorder.vertices_dwords = dwords;
    recorder.vertices_pointer = 0;
    words.resize(words.size() + dwords, 0);
  });
  if (Dumping()) LogDraw("up", ctx, base, ctx.r4.u32 & 0x3F, ctx.r5.u32, 0);
}

// Resolve (sub_883B94B8: r4 flags, r5 source rect, r6 destination texture, r7 point, r8 level,
// r9 slice, r10 clear color, f1 clear depth).
void tdu2_rec_resolve(PPCContext& ctx, uint8_t* base) {
  const uint32_t texture = ctx.r6.u32;
  Record(ctx, base, false, [&](fl::FrameList& list) {
    GetRecorder().resolve_commands = Load32(base, ctx.r3.u32 + kDeviceCommandPointer);
    GetRecorder().resolve_limit = Load32(base, ctx.r3.u32 + kDeviceCommandLimit);
    std::vector<uint32_t>& words = list.words;
    GetRecorder().mark_resolve = true;
    words.push_back(fl::Header(fl::kResolve, 15));
    words.push_back(ctx.r4.u32);
    for (uint32_t i = 0; i < 4; ++i) {
      words.push_back(ctx.r5.u32 ? Load32(base, ctx.r5.u32 + 4 * i) : ~0u);
    }
    for (uint32_t i = 0; i < 6; ++i) {
      words.push_back(texture ? Load32(base, texture + 28 + 4 * i) : 0);
    }
    words.push_back(ctx.r7.u32 ? Load32(base, ctx.r7.u32) : 0);
    words.push_back(ctx.r7.u32 ? Load32(base, ctx.r7.u32 + 4) : 0);
    words.push_back(ctx.r8.u32);
    words.push_back(ctx.r9.u32);
  });
  if (Dumping()) {
    // The callers, by the guest stack's back chain (each frame's caller saves lr at -8 of it).
    std::string callers = fmt::format("{:08X}", uint32_t(ctx.lr));
    // (The chain ends at the stack's top, a 64 KB boundary past its last page: not read.)
    for (uint32_t sp = ctx.r1.u32, depth = 0; depth < 8; ++depth) {
      const uint32_t next = Load32(base, sp);
      if (next <= sp || next - sp > 0x10000 || !(next & 0xFFFF)) break;
      sp = next;
      callers += fmt::format(" {:08X}", Load32(base, sp - 8));
    }
    REXLOG_INFO(
        "RECDUMP {} {} resolve flags {:08X} dest {:08X} base {:08X} level {} slice {} callers {}",
        rex::kernel::xboxkrnl::GetGuestSwapCount(), g_sequence++, ctx.r4.u32, texture,
        texture ? Physical(Load32(base, texture + 32) & 0xFFFFF000u) : 0, ctx.r8.u32, ctx.r9.u32,
        callers);
  }
}

// SetSurfaces (sub_883A5E58: r4 {depth, color 0-3}, r5 flags): the surfaces' registers reach the
// frame list with the next call's state.
void tdu2_rec_surfaces(PPCContext& ctx, uint8_t* base) {
  if (!Dumping()) return;
  const uint32_t set = ctx.r4.u32;
  const uint32_t depth = Load32(base, set), color = Load32(base, set + 4);
  REXLOG_INFO("RECDUMP {} {} surfaces c0 {:08X} d {:08X} flags {}",
              rex::kernel::xboxkrnl::GetGuestSwapCount(), g_sequence++,
              color ? Load32(base, color + 28) : 0, depth ? Load32(base, depth + 28) : 0,
              ctx.r5.u32);
}

// Clear (sub_883BD8E0: r4 rect count, r5 rects, r6 flags, r7 D3DCOLOR, f1 depth, r9 stencil -
// the float takes r8's slot).
void tdu2_rec_clear(PPCContext& ctx, uint8_t* base) {
  Record(ctx, base, false, [&](fl::FrameList& list) {
    const uint32_t color = ctx.r7.u32;
    const auto channel = [&](uint32_t shift) {
      return std::bit_cast<uint32_t>(float((color >> shift) & 0xFF) / 255.0f);
    };
    const bool rect = ctx.r4.u32 && ctx.r5.u32;
    list.Put(fl::kClear,
             {ctx.r6.u32, channel(16), channel(8), channel(0), channel(24),
              std::bit_cast<uint32_t>(float(ctx.f1.f64)), ctx.r9.u32,
              rect ? Load32(base, ctx.r5.u32) : ~0u, rect ? Load32(base, ctx.r5.u32 + 4) : ~0u,
              rect ? Load32(base, ctx.r5.u32 + 8) : ~0u, rect ? Load32(base, ctx.r5.u32 + 12) : ~0u});
  });
  if (Dumping()) {
    REXLOG_INFO("RECDUMP {} {} clear flags {:X} color {:08X}",
                rex::kernel::xboxkrnl::GetGuestSwapCount(), g_sequence++, ctx.r6.u32, ctx.r7.u32);
  }
}

// BeginTiling (sub_883BB940: r4 flags, r5 tile count, r6 tile rects {x1, y1, x2, y2}): the
// command has the count and up to 4 rects.
void tdu2_rec_begin_tiling(PPCContext& ctx, uint8_t* base) {
  const uint32_t tiles = std::min(ctx.r5.u32, 4u);
  Record(ctx, base, false, [&](fl::FrameList& list) {
    std::vector<uint32_t>& words = list.words;
    words.push_back(fl::Header(fl::kBeginTiling, 1 + 4 * tiles));
    words.push_back(tiles);
    for (uint32_t i = 0; i < 4 * tiles; ++i) words.push_back(Load32(base, ctx.r6.u32 + 4 * i));
  });
  if (Dumping()) {
    std::string rects;
    Guarded([&] {
      for (uint32_t i = 0; i < 4 * tiles; ++i) {
        rects += fmt::format(" {}", Load32(base, ctx.r6.u32 + 4 * i));
      }
    });
    REXLOG_INFO("RECDUMP {} {} begin_tiling flags {:X} tiles {}{}",
                rex::kernel::xboxkrnl::GetGuestSwapCount(), g_sequence++, ctx.r4.u32, ctx.r5.u32,
                rects);
  }
}

// EndTiling (sub_883BBCA8): its command goes in after the resolves it makes (Sync).
void tdu2_rec_end_tiling(PPCContext& ctx, uint8_t* base) {
  if (REXCVAR_GET(tdu2_record)) {
    Recorder& recorder = GetRecorder();
    std::lock_guard lock(recorder.mutex);
    recorder.end_tiling_pending = true;
  }
  if (Dumping()) {
    REXLOG_INFO("RECDUMP {} {} end_tiling", rex::kernel::xboxkrnl::GetGuestSwapCount(),
                g_sequence++);
  }
}

// Right after the renderer core's BeginVertices call (889D323C, its only caller): r3 is where the
// game writes the vertices.
void tdu2_rec_begin_vertices_return(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_record)) return;
  Recorder& recorder = GetRecorder();
  std::lock_guard lock(recorder.mutex);
  if (recorder.vertices_pending) recorder.vertices_pointer = ctx.r3.u32;
}

// tdu2 - casino offline (docs/CASINO.md): hooks for the Casino DLC.
//
// The DLC layer (edLiveCommerceHandlerTDU, sub_88DE7DC0) counts a DLC item as owned when it is
// physically present, i.e. registered by a loaded pack: sub_88F5FC90(manager, type, hashcode).
// The Casino pack loads but registers no GameModes items (type 7; the casino is GameModes 1,
// /:HasCasino), so the casino door asks for Xbox LIVE. With --tdu2_casino_dlc_present the check
// answers "present" for that item only (every GameModes item made the title report a content
// package version mismatch: GameModes 2 is another, absent mode).

#include <cstdint>
#include <mutex>
#include <set>
#include <string>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(tdu2_casino_dlc_present, false, "TDU2",
                    "Casino experiment: report the casino DLC item (GameModes 1) as present");
REXCVAR_DEFINE_BOOL(tdu2_casino_offline_session, false, "TDU2",
                    "Casino experiment: let the slot machines start without an online session");
REXCVAR_DEFINE_BOOL(tdu2_casino_slot_calibrate, false, "TDU2",
                    "Casino experiment: show the slot symbols in order, a screen per spin");

// --tdu2_casino (the settings menu's CASINO, on by default; defined with the app) turns on every
// casino option. Read here: this module's options are not registered yet when the app applies
// its settings at startup.
bool CasinoEnabled() {
  static const bool enabled = rex::cvar::GetFlagByName("tdu2_casino") == "true";
  return enabled;
}

namespace {
constexpr uint32_t kDlcTypeGameModes = 7;
constexpr uint64_t kCasinoHashcode = 1;
}

// Entry of sub_88F5FC90 (r3 manager, r4 type, r5 hashcode); returning true returns r3.
bool tdu2_casino_dlc_present(PPCContext& ctx, uint8_t* base) {
  (void)base;
  if (!(REXCVAR_GET(tdu2_casino_dlc_present) || CasinoEnabled()) || ctx.r4.u32 != kDlcTypeGameModes ||
      ctx.r5.u64 != kCasinoHashcode) {
    return false;
  }
  ctx.r3.u64 = 1;
  return true;
}

// Entry of sub_88F69BB0(message id), the game's popup by text id (623 callers): with
// --tdu2_game_log each popup is logged with its call chain, to find which check raised it.
void tdu2_popup(PPCContext& ctx, uint8_t* base) {
  if (rex::cvar::GetFlagByName("tdu2_game_log") != "true") return;
  const auto load32 = [base](uint32_t address) {
    uint32_t value;
    __builtin_memcpy(&value, base + address, 4);
    return __builtin_bswap32(value);
  };
  std::string chain = fmt::format("{:08X}", uint32_t(ctx.lr));
  const uint32_t stack_top = ctx.r13.u32 ? load32(ctx.r13.u32 + 0x70) : 0;
  uint32_t frame = ctx.r1.u32;
  for (int i = 0; i < 6 && frame && frame < stack_top; ++i) {
    const uint32_t back = load32(frame);
    if (back <= frame || back >= stack_top || (back & 7)) break;
    chain += fmt::format(" {:08X}", load32(back - 8));
    frame = back;
  }
  REXLOG_INFO("GAME popup {:04X} ({}), callers {}", ctx.r3.u32, ctx.r3.u32, chain);
}

// Before sub_88DE7DC0 stores its verdict (the call to sub_88DE75A8 at 0x88DE7FE4: r4 type, r5
// hashcode, r6 state 0 none / 1 NO_OFFER / 2 PURCHASED / 3 NOT_PURCHASED, r7 present, r8
// purchased). Online, the state comes from the marketplace offers, and the local casino offer
// (LOCAL_DLC_0x494708040F000008) doesn't carry the database hashcode 1, so the door said "No
// offer available". With --tdu2_casino_dlc_present the casino item is reported purchased.
void tdu2_casino_dlc_purchased(PPCContext& ctx, uint8_t* base) {
  (void)base;
  if (!(REXCVAR_GET(tdu2_casino_dlc_present) || CasinoEnabled()) || ctx.r4.u32 != kDlcTypeGameModes ||
      ctx.r5.u64 != kCasinoHashcode) {
    return;
  }
  ctx.r6.u64 = 2;  // PURCHASED
  ctx.r7.u64 = 1;  // physically present
  ctx.r8.u64 = 1;  // purchased
}

// Casino session traces (--tdu2_game_log). The casino object is *0x890C3B4C (state at +8, 29 =
// in the casino; a flag at +49). sub_88A438A8(ui, value r4, dialog kind r5) opens the casino's
// dialogs; CRC_A_CASINO_SESSION_ID's handler (sub_88A45E30) moves the casino on through it
// (value 6, kind 4) only in state 29 with the flag clear, sub_88B20390() >= 0 and the answer
// header's last u16 0xFFFF.
namespace {
uint32_t CasinoLoad32(uint8_t* base, uint32_t address) {
  uint32_t value;
  __builtin_memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}

bool CasinoTrace() { return rex::cvar::GetFlagByName("tdu2_game_log") == "true"; }

std::string CasinoState(uint8_t* base) {
  const uint32_t casino = CasinoLoad32(base, 0x890C3B4C);
  if (casino < 0x40000000u) return fmt::format("casino {:08X}", casino);
  return fmt::format("casino {:08X} state {} flag {}", casino, CasinoLoad32(base, casino + 8),
                     base[casino + 49]);
}
}  // namespace

// Entry of sub_88A438A8.
void tdu2_casino_dialog(PPCContext& ctx, uint8_t* base) {
  if (!CasinoTrace()) return;
  REXLOG_INFO("GAME casino dialog: value {} kind {} (lr {:08X}), {}", ctx.r4.s32, ctx.r5.s32,
              uint32_t(ctx.lr), CasinoState(base));
}

// sub_88A45E30 at 0x88A45F8C: r31 the casino object, the unpacked answer at r1 + 80.
void tdu2_casino_session_answer(PPCContext& ctx, uint8_t* base) {
  if (!CasinoTrace()) return;
  const uint32_t answer = ctx.r1.u32 + 80;
  REXLOG_INFO("GAME casino session answer: result {} mask {:08X} count {} header end {:04X}, {}",
              int32_t(CasinoLoad32(base, answer + 28)), CasinoLoad32(base, answer + 32),
              CasinoLoad32(base, answer + 36) >> 16, CasinoLoad32(base, answer + 24) >> 16,
              CasinoState(base));
}

// sub_88A45E30 at 0x88A45FB0, after sub_88B20390 (r3).
void tdu2_casino_session_check(PPCContext& ctx, uint8_t* base) {
  if (!CasinoTrace()) return;
  REXLOG_INFO("GAME casino session check: sub_88B20390 = {}", ctx.r3.s32);
}


// Entry of sub_88A457E8(session), the slot machines' "valid session" check (sub_88D12050 shows
// "No valid session found." when it fails): the session's flag at +52 is 1 (set by a session
// answer with result 0), its count at +60 is under the limit at 0x892DF1E0 and the online state
// (sub_88A45620) is 3. With --tdu2_casino_offline_session it passes; returning true returns r3.
bool tdu2_casino_session_valid(PPCContext& ctx, uint8_t* base) {
  const uint32_t session = ctx.r3.u32;
  static int logged = 0;  // the check runs every frame at a machine
  if (CasinoTrace() && logged++ < 20) {
    REXLOG_INFO("GAME casino session valid?: flag {} count {} limit {}",
                int32_t(CasinoLoad32(base, session + 52)), int32_t(CasinoLoad32(base, session + 60)),
                int32_t(CasinoLoad32(base, 0x892DF1E0)));
  }
  if (!(REXCVAR_GET(tdu2_casino_offline_session) || CasinoEnabled())) return false;
  ctx.r3.u64 = 1;
  return true;
}

// Entry of sub_88CE94A0(machine, reels, count): the reels are taken only when count equals the
// machine's reel count (+880: 3 on Test Drive and Classic, 5 on High Life), which the stand-in
// can't tell from the request. It always sends 5 reels; with --tdu2_casino_offline_session the
// count is cut to the machine's own. Logged under --tdu2_game_log.
void tdu2_casino_slot_reels(PPCContext& ctx, uint8_t* base) {
  const uint32_t machine = ctx.r3.u32;
  const int32_t reels = int32_t(CasinoLoad32(base, machine + 880));
  if (CasinoTrace()) {
    REXLOG_INFO("GAME slot reels: machine {:08X} has {} reels, answer has {}", machine, reels,
                ctx.r5.s32);
  }
  if ((REXCVAR_GET(tdu2_casino_offline_session) || CasinoEnabled()) && reels > 0 && ctx.r5.s32 > reels) {
    ctx.r5.u64 = uint64_t(reels);
  }
}

// Entry of sub_88CEBEF8(machine, wins, count): wins are matched against the pay lines at
// *(machine + 608) + 264 (count at +268, entries at +272).
void tdu2_casino_slot_wins(PPCContext& ctx, uint8_t* base) {
  if (!CasinoTrace()) return;
  static int logged = 0;
  const uint32_t machine = ctx.r3.u32;
  const uint32_t table = CasinoLoad32(base, machine + 608);
  const int32_t lines = table >= 0x40000000u ? int32_t(CasinoLoad32(base, table + 268)) : -1;
  const uint32_t entries = table >= 0x40000000u ? CasinoLoad32(base, table + 272) : 0;
  std::string dump;
  if (logged++ < 3 && entries >= 0x40000000u) {
    for (uint32_t i = 0; i < 48; ++i) dump += fmt::format(" {:08X}", CasinoLoad32(base, entries + 4 * i));
  }
  REXLOG_INFO("GAME slot wins: machine {:08X} pay lines {} answer wins {}{}", machine, lines,
              ctx.r5.s32, dump.empty() ? "" : ", lines:" + dump);
}

// tdu2_casino_slots.cpp: draws the spin with --tdu2_casino_slot_payouts.
void CasinoSlotPayout(uint32_t machine, uint32_t def, uint32_t answer, uint8_t* base);

// sub_88A29C58 (the slot answer handler) at 0x88A29C80: r3 the answer's status (4 OK, 1 error).
void tdu2_casino_slot_status(PPCContext& ctx, uint8_t* base) {
  (void)base;
  if (!CasinoTrace()) return;
  REXLOG_INFO("GAME slot answer: status {}", int32_t(int16_t(ctx.r3.u16)));
}

// sub_88A28F60 (applies a slot result) at 0x88A28F78: r3 the machine in use (sub_88A27208, 0 =
// none: the result is dropped), r30 the unpacked answer (reels at +36, 16 bytes each, the stop at
// +6). The machine's definition is at machine + 608 (sub_88CFDxxx reads it): NbLines +224, +228,
// LineType +232, NbRelaunch +236, NbDifferentSymbol +240, JackpotID +244, kind +260,
// ResolveArray +264 (count +268, 24-byte entries at +272: Ruleset, RulesetCode, HihglightIndex,
// JackpotCode, u16 Prize). With --tdu2_casino_slot_calibrate the rows show the symbols in order
// (reel by reel, top to bottom), continuing on the next spin.
void tdu2_casino_slot_machine(PPCContext& ctx, uint8_t* base) {
  const uint32_t answer = ctx.r30.u32;
  const uint32_t def = ctx.r3.u32 ? CasinoLoad32(base, ctx.r3.u32 + 608) : 0;
  const int32_t symbols = def >= 0x40000000u ? int32_t(CasinoLoad32(base, def + 240)) : 0;
  if (def >= 0x40000000u) CasinoSlotPayout(ctx.r3.u32, def, answer, base);
  if (REXCVAR_GET(tdu2_casino_slot_calibrate) && symbols > 0) {
    // The first three values of a reel are its top, middle and bottom symbols: fill them with
    // consecutive symbols, moving on by a whole screen each spin.
    static uint32_t spin = 0;
    static uint32_t last_machine = 0;
    if (ctx.r3.u32 != last_machine) spin = 0;  // each machine starts at symbol 0
    last_machine = ctx.r3.u32;
    const uint32_t reels = CasinoLoad32(base, ctx.r3.u32 + 880);
    for (uint32_t reel = 0; reel < 5; ++reel) {
      for (uint32_t row = 0; row < 3; ++row) {
        const uint16_t symbol = uint16_t((spin * 3 * reels + 3 * reel + row) % uint32_t(symbols));
        base[answer + 36 + 16 * reel + 4 + 2 * row] = uint8_t(symbol >> 8);
        base[answer + 36 + 16 * reel + 5 + 2 * row] = uint8_t(symbol);
      }
    }
    ++spin;
  }
  if (!CasinoTrace()) return;
  if (def >= 0x40000000u) {
    static std::mutex mutex;
    static std::set<uint32_t> logged;
    std::lock_guard<std::mutex> lock(mutex);
    if (logged.insert(def).second) {
      const uint32_t count = CasinoLoad32(base, def + 268);
      const uint32_t entries = CasinoLoad32(base, def + 272);
      std::string rules;
      for (uint32_t i = 0; i < count && i < 40 && entries >= 0x40000000u; ++i) {
        const uint32_t e = entries + 24 * i;
        rules += fmt::format(" [{} {} hl {} jp {:X} prize {}]", int32_t(CasinoLoad32(base, e + 4)),
                             int32_t(CasinoLoad32(base, e + 8)), int32_t(CasinoLoad32(base, e + 12)),
                             CasinoLoad32(base, e + 16), CasinoLoad32(base, e + 20) >> 16);
      }
      REXLOG_INFO("GAME slot machine {:08X} def {:08X}: lines {} +228 {} line type {} relaunch {} "
                  "symbols {} jackpot {} kind {}, rules{}", ctx.r3.u32, def,
                  int32_t(CasinoLoad32(base, def + 224)), int32_t(CasinoLoad32(base, def + 228)),
                  int32_t(CasinoLoad32(base, def + 232)), int32_t(CasinoLoad32(base, def + 236)),
                  symbols, int32_t(CasinoLoad32(base, def + 244)),
                  int32_t(CasinoLoad32(base, def + 260)), rules);
    }
  }
  REXLOG_INFO("GAME slot result: machine {:08X}, win {} reels {} wins {}", ctx.r3.u32,
              CasinoLoad32(base, answer + 28), CasinoLoad32(base, answer + 32) >> 16,
              CasinoLoad32(base, answer + 32) & 0xFFFF);
  if (ctx.r3.u32) return;
  // sub_88A27208: the game modes list *0x890C7A30 (count +24, 16-byte entries at +20: object,
  // active), the casino slot mode (+560 == 7001), its context (+572 - 224), the machine at
  // context + 468 (tag 'SLOT' at +128).
  const uint32_t modes = CasinoLoad32(base, 0x890C7A30);
  if (modes < 0x40000000u) {
    REXLOG_INFO("GAME slot result: no game modes list ({:08X})", modes);
    return;
  }
  const int32_t count = int32_t(CasinoLoad32(base, modes + 24));
  const uint32_t entries = CasinoLoad32(base, modes + 20);
  for (int32_t i = 0; i < count && i < 16 && entries >= 0x40000000u; ++i) {
    const uint32_t mode = CasinoLoad32(base, entries + 16 * i);
    const uint32_t active = CasinoLoad32(base, entries + 16 * i + 4);
    if (mode < 0x40000000u) continue;
    const uint32_t id = CasinoLoad32(base, mode + 560);
    const uint32_t link = CasinoLoad32(base, mode + 572);
    const uint32_t machine = link >= 0x40000000u ? CasinoLoad32(base, link - 224 + 468) : 0;
    const uint32_t tag = machine >= 0x40000000u ? CasinoLoad32(base, machine + 128) : 0;
    REXLOG_INFO("GAME slot result: mode {} {:08X} active {} id {} context {:08X} machine {:08X} "
                "tag {:08X}", i, mode, active, int32_t(id), link, machine, tag);
  }
}

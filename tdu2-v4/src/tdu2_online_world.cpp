// tdu2 - the open world while signed in: the casino needs a LIVE sign-in (tdu2_casino), and in
// an online session the game keeps its AI drivers (the bots: the Bots table's named drivers,
// vehicle type 6) out of the world, as other players would fill it. The traffic manager's
// update (sub_88F16DA8) asks sub_88F16280 every frame whether a network session runs
// (sub_88C67720, or more than one player in the P2P session) and, while it does, turns the bots
// off (sub_88F16710). The bots also wait for manager + 14030 to clear, which sub_88B8D510 does
// a moment into free ride, except online with a working connection (sub_88DD30E0(0, -1) == 0).
// With --tdu2_online_ai both take the offline way while the player is alone.

#include <cstdint>
#include <cstring>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(tdu2_online_ai, true, "TDU2",
                    "Keep the AI drivers (bots) in the world while signed in for the casino; the "
                    "game removes them in an online session");

namespace {

uint32_t Load32(uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}

bool Trace() { return rex::cvar::GetFlagByName("tdu2_game_log") == "true"; }

// Players in the P2P session: *(0x890C3CE0) + 0x892E8 (sub_88F16280).
int32_t SessionPlayers(uint8_t* base) {
  const uint32_t service = Load32(base, 0x890C3CE0);
  return service ? int32_t(Load32(base, service + 0x892E8)) : 0;
}

}  // namespace

// sub_88F16DA8 at 0x88F16DD0: r3 = sub_88F16280(), stored at manager + 14028; nonzero keeps the
// bots off.
void tdu2_online_ai_gate(PPCContext& ctx, uint8_t* base) {
  static uint32_t seen = 0xFFFFFFFFu;
  const uint32_t online = ctx.r3.u32 & 0xFF;
  const int32_t players = SessionPlayers(base);
  if (Trace() && online != seen) {
    REXLOG_INFO("GAME online AI: session gate {} ({} players){}", online, players,
                online && players <= 1 && REXCVAR_GET(tdu2_online_ai) ? ", bots kept" : "");
    seen = online;
  }
  if (online && players <= 1 && REXCVAR_GET(tdu2_online_ai)) ctx.r3.u64 = 0;
  // The other conditions of the bots (manager r31): +14029 / +14030 / +14031 must be clear and
  // the bots' own switch (*(+14008) + 1).
  if (Trace()) {
    const uint32_t m = ctx.r31.u32;
    const uint32_t bots_state = Load32(base, m + 14008);
    const uint32_t flags = uint32_t(base[m + 14029]) << 16 | uint32_t(base[m + 14030]) << 8 |
                           base[m + 14031];
    const uint32_t bots_on = bots_state ? base[bots_state + 1] : 0xFF;
    static uint32_t seen_flags = 0xFFFFFFFFu, seen_on = 0xFFFFFFFFu;
    if (flags != seen_flags || bots_on != seen_on) {
      REXLOG_INFO("GAME online AI: flags 14029/30/31 {:06X}, bots switch {}", flags, bots_on);
      seen_flags = flags;
      seen_on = bots_on;
    }
  }
}

// sub_88B8D510 at 0x88B8D580: r3 = sub_88DD30E0(0, -1), 0 while online; then manager + 14030
// (bots held back) stays set. Nonzero lets it clear, as offline.
void tdu2_online_ai_release(PPCContext& ctx, uint8_t* base) {
  if (ctx.r3.u32 != 0 || !REXCVAR_GET(tdu2_online_ai) || SessionPlayers(base) > 1) return;
  static bool logged = false;
  if (Trace() && !logged) {
    REXLOG_INFO("GAME online AI: bots released as offline");
    logged = true;
  }
  ctx.r3.u64 = 1;
}

// tdu2 - casino offline (docs/CASINO.md): slot machine payouts.
//
// The original casino server decided every spin. With --tdu2_casino_slot_payouts the game draws
// it itself when the stand-in's answer arrives (tdu2_casino_slot_machine in tdu2_casino.cpp
// calls CasinoSlotPayout before the machine takes the answer), so the stand-in only answers.
//
// Machines (definition kind, def + 260): 0 Test Drive, 1 Fashion, 2 video poker, 3 Beach,
// 4 Classic, 5 High Life. Symbols are numbered cheapest first; a reel's first three answer values
// are its top, middle and bottom symbols. A win is (Ruleset, RulesetCode, line), matched against
// the machine's rules (sub_88CEBEF8); codes and amounts come from the in-game pay tables. Each
// machine's symbol weights and the chance to keep a winning grid (otherwise it is drawn again)
// give about 95% back over time.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_BOOL(tdu2_casino_slot_payouts, false, "TDU2",
                    "Casino experiment: draw slot spins and pay wins in the game");
REXCVAR_DEFINE_BOOL(tdu2_casino_slot_force_jackpot, false, "TDU2",
                    "Casino test: every slot spin lands the top symbol on the middle line "
                    "(the jackpot)");

namespace {

uint32_t Load32(uint8_t* base, uint32_t address) {
  uint32_t value;
  std::memcpy(&value, base + address, 4);
  return __builtin_bswap32(value);
}

void Store16(uint8_t* base, uint32_t address, uint16_t value) {
  base[address] = uint8_t(value >> 8);
  base[address + 1] = uint8_t(value);
}

void Store32(uint8_t* base, uint32_t address, uint32_t value) {
  Store16(base, address, uint16_t(value >> 16));
  Store16(base, address + 2, uint16_t(value));
}

bool Trace() { return rex::cvar::GetFlagByName("tdu2_game_log") == "true"; }

struct Win {
  uint16_t ruleset, code, line;
  uint32_t pay;
};

std::mutex mutex;
uint32_t request_bet = 0;
uint16_t request_lines = 1;
// Second chance machines (Beach, video poker) spin with action 5: draw 0, then draw 1 with the
// reels / cards the player holds.
uint16_t request_draw = 0;
bool request_held[5] = {};
// Set by a spin request, cleared by its payout: the stand-in also answers standing up (action 2)
// with a spin result, which must not pay the last win again.
bool request_pending = false;

// The last draw per machine, for the second one.
struct LastDraw {
  uint16_t grid[5][3] = {};
  uint16_t deck[52] = {};
};
std::unordered_map<uint32_t, LastDraw> last_draws;

// Line shapes: the row (0 top, 1 middle, 2 bottom) of each reel.
constexpr uint8_t kLineMiddle[1][5] = {{1, 1, 1, 1, 1}};
constexpr uint8_t kLinesRows[3][5] = {{1, 1, 1, 1, 1}, {0, 0, 0, 0, 0}, {2, 2, 2, 2, 2}};
constexpr uint8_t kLinesCross[3][5] = {{1, 1, 1, 1, 1}, {0, 1, 2, 2, 2}, {2, 1, 0, 0, 0}};
// High Life's 9 lines, from the line markers on both sides of its reels (2, 4, 6 start at the
// top, 8, 1, 9 in the middle, 7, 5, 3 at the bottom; line 6 drawn top, middle x3, top).
constexpr uint8_t kLinesFive[9][5] = {{1, 1, 1, 1, 1}, {0, 0, 0, 0, 0}, {2, 2, 2, 2, 2},
                                      {0, 0, 1, 2, 2}, {2, 2, 1, 0, 0}, {0, 1, 1, 1, 0},
                                      {2, 1, 1, 1, 2}, {1, 0, 0, 0, 1}, {1, 2, 2, 2, 1}};

struct Machine {
  uint32_t reels;
  std::vector<double> weights;
  const uint8_t (*lines)[5];
  uint32_t line_count;
  double keep_win;
};

const Machine* MachineOf(int32_t kind) {
  static const Machine test_drive{3, {30, 14, 10, 7, 5, 4}, kLineMiddle, 1, 0.999};
  static const Machine fashion{3, {8, 5, 3, 1}, kLineMiddle, 1, 0.836};
  static const Machine beach{3, {14, 12, 8, 10, 8, 6, 4, 2}, kLinesCross, 3, 0.643};
  static const Machine classic{3, {12, 11, 10, 9, 8, 7, 5, 3}, kLinesRows, 3, 0.221};
  static const Machine high_life{5, {12, 16, 14, 12, 8, 5, 3, 1}, kLinesFive, 9, 0.467};
  switch (kind) {
    case 0: return &test_drive;
    case 1: return &fashion;
    case 3: return &beach;
    case 4: return &classic;
    case 5: return &high_life;
    default: return nullptr;
  }
}

// The best win of one line's symbols, if any.
bool LineWin(int32_t kind, const uint8_t* s, uint16_t line, Win& win) {
  win = {0, 0, line, 0};
  switch (kind) {
    case 0: {  // light, wheel, stopwatch, flag, trophy, car piece
      static constexpr uint16_t kCode[6] = {6, 4, 3, 2, 1, 0};
      static constexpr uint32_t kPay[6] = {500, 1500, 2000, 5000, 15000, 50000};
      const int cars = (s[0] == 5) + (s[1] == 5) + (s[2] == 5);
      const int trophies = (s[0] == 4) + (s[1] == 4) + (s[2] == 4);
      if (s[0] == s[1] && s[1] == s[2]) win = {0, kCode[s[0]], line, kPay[s[0]]};
      else if (cars == 2) win = {0, 5, line, 750};
      else if (trophies == 2) win = {0, 7, line, 250};
      else if (cars == 1) win = {1, 0, line, 50};
      break;
    }
    case 1: {  // T-shirt, sweater, brown suit, black suit
      static constexpr uint32_t kPay[4] = {50, 100, 500, 3000};
      if (s[0] == s[1] && s[1] == s[2]) win = {0, uint16_t(3 - s[0]), line, kPay[s[0]]};
      break;
    }
    case 3:
    case 4: {  // 3 fruit / flowers, 3 BARs / surfboards, then the two best symbols
      static constexpr uint32_t kClassic[8] = {35, 50, 75, 100, 200, 750, 2500, 10000};
      static constexpr uint32_t kBeach[8] = {150, 250, 1500, 500, 1000, 3000, 10000, 75000};
      const uint32_t* pay = kind == 4 ? kClassic : kBeach;
      bool low = true, middle = true;
      for (int i = 0; i < 3; ++i) {
        low &= s[i] <= 2;
        middle &= s[i] >= 3 && s[i] <= 5;
      }
      if (s[0] == s[1] && s[1] == s[2]) win = {0, uint16_t(7 - s[0]), line, pay[s[0]]};
      else if (middle) win = {1, 0, line, kind == 4 ? 40u : 30u};
      else if (low) win = {2, 0, line, kind == 4 ? 10u : 15u};
      break;
    }
    case 5: {  // chips, pink, blue, green, speedboat, cruiser, yacht, coin; counted from the left
      static constexpr uint32_t kPay[3][8] = {
          {5, 10, 15, 20, 100, 150, 250, 1000},
          {50, 100, 200, 300, 1500, 2500, 5000, 15000},
          {1000, 2500, 4000, 10000, 50000, 100000, 250000, 1000000}};
      static constexpr uint16_t kCode[3][8] = {{15, 23, 22, 21, 19, 18, 17, 16},
                                               {11, 14, 13, 12, 10, 9, 8, 7},
                                               {20, 6, 5, 4, 3, 2, 1, 0}};
      int n = 1;
      while (n < 5 && s[n] == s[0]) ++n;
      if (n >= 3) win = {0, kCode[n - 3][s[0]], line, kPay[n - 3][s[0]]};
      bool boats = true, cocktails = true;
      for (int i = 0; i < 5; ++i) {
        boats &= s[i] >= 4 && s[i] <= 6;
        cocktails &= s[i] >= 1 && s[i] <= 3;
      }
      if (boats && win.pay < 4000) win = {1, 0, line, 4000};
      if (cocktails && win.pay < 150) win = {2, 0, line, 150};
      break;
    }
  }
  return win.pay != 0;
}

// Video poker: cards are suit * 13 + rank (rank 0 the ace); codes 1 pair .. 9 royal flush.
bool PokerWin(const uint16_t* cards, Win& win) {
  static constexpr uint32_t kPay[10] = {0, 5, 10, 25, 150, 250, 300, 1000, 15000, 200000};
  int counts[13] = {};
  bool flush = true;
  for (int i = 0; i < 5; ++i) {
    ++counts[cards[i] % 13];
    flush &= cards[i] / 13 == cards[0] / 13;
  }
  int pairs = 0, threes = 0, fours = 0, distinct = 0;
  for (int c : counts) {
    pairs += c == 2;
    threes += c == 3;
    fours += c == 4;
    distinct += c != 0;
  }
  bool straight = false, royal = false;
  if (distinct == 5) {
    for (int low = 0; low <= 8; ++low) {  // A2345 .. 9TJQK
      bool run = true;
      for (int r = low; r < low + 5; ++r) run &= counts[r] == 1;
      straight |= run;
    }
    royal = counts[0] && counts[9] && counts[10] && counts[11] && counts[12];  // TJQKA
    straight |= royal;
  }
  uint16_t code = 0;
  if (straight && flush) code = royal ? 9 : 8;
  else if (fours) code = 7;
  else if (threes && pairs) code = 6;
  else if (flush) code = 5;
  else if (straight) code = 4;
  else if (threes) code = 3;
  else if (pairs == 2) code = 2;
  else if (pairs == 1) code = 1;
  win = {0, code, 0, kPay[code]};
  return code != 0;
}

}  // namespace

// Entry of sub_88DBD940, which packs a spin request (CRC_R_CASINO_GAME_SLOT_MACHINE action 3):
// r3 + 28 the bet, + 32 the active lines.
void tdu2_casino_slot_request(PPCContext& ctx, uint8_t* base) {
  std::lock_guard<std::mutex> lock(mutex);
  request_bet = Load32(base, ctx.r3.u32 + 28);
  request_lines = uint16_t(Load32(base, ctx.r3.u32 + 32) >> 16);
  request_draw = 0;
  std::fill(std::begin(request_held), std::end(request_held), false);
  request_pending = true;
  if (Trace()) REXLOG_INFO("GAME slot spin request: bet {} lines {}", request_bet, request_lines);
}

// Entry of sub_88DBEA38, which packs a second chance spin (action 5): r3 + 28 the bet, + 32 the
// lines, + 112 the draw (0 or 1), + 68 the count of hold flags at + 72 (8 bytes each, the flag
// at + 4).
void tdu2_casino_slot_relaunch_request(PPCContext& ctx, uint8_t* base) {
  std::lock_guard<std::mutex> lock(mutex);
  const uint32_t request = ctx.r3.u32;
  request_bet = Load32(base, request + 28);
  request_lines = uint16_t(Load32(base, request + 32) >> 16);
  request_draw = uint16_t(Load32(base, request + 112) >> 16);
  const uint32_t count = Load32(base, request + 68) >> 16;
  request_pending = true;
  std::string held;
  for (uint32_t i = 0; i < 5; ++i) {
    request_held[i] = i < count && (Load32(base, request + 72 + 8 * i + 4) >> 16) != 0;
    held += request_held[i] ? '1' : '0';
  }
  if (Trace()) {
    REXLOG_INFO("GAME slot second chance request: bet {} lines {} draw {} held {}", request_bet,
                request_lines, request_draw, held);
  }
}

// Draws the spin into the unpacked answer: reels at answer + 36 (16 bytes each, rows at
// +4/+6/+8), the win count at +34, wins at +116 (12 bytes each: Ruleset +4, RulesetCode +6,
// line +8), the amount won at +28.
bool CasinoEnabled();  // tdu2_casino.cpp

void CasinoSlotPayout(uint32_t machine, uint32_t def, uint32_t answer, uint8_t* base) {
  if (!REXCVAR_GET(tdu2_casino_slot_payouts) && !CasinoEnabled()) return;
  static std::mt19937 rng{std::random_device{}()};
  const int32_t kind = int32_t(Load32(base, def + 260));
  const uint32_t reels = Load32(base, machine + 880);
  std::lock_guard<std::mutex> lock(mutex);
  LastDraw& last = last_draws[machine];
  if (!request_pending) {
    // No spin asked for (standing up): keep the reels as they were, without wins.
    for (uint32_t r = 0; r < 5; ++r)
      for (int row = 0; row < 3; ++row)
        Store16(base, answer + 36 + 16 * r + 4 + 2 * row, last.grid[r][row]);
    Store16(base, answer + 34, 0);
    Store32(base, answer + 28, 0);
    if (Trace()) REXLOG_INFO("GAME slot payout: kind {} no spin request, nothing paid", kind);
    return;
  }
  request_pending = false;
  const bool second = request_draw == 1;
  std::vector<Win> wins;
  uint16_t grid[5][3] = {};
  if (kind == 2) {
    // The first draw deals the top of a shuffled deck; the second replaces the cards not held
    // with the next ones.
    if (!second) {
      for (uint16_t i = 0; i < 52; ++i) last.deck[i] = i;
      std::shuffle(last.deck, last.deck + 52, rng);
    }
    uint16_t cards[5];
    for (int r = 0, next = 5; r < 5; ++r)
      cards[r] = second && !request_held[r] ? last.deck[next++] : last.deck[r];
    for (int r = 0; r < 5; ++r) grid[r][0] = grid[r][1] = grid[r][2] = cards[r];
    Win win;
    if (PokerWin(cards, win)) wins.push_back(win);
  } else {
    const Machine* m = MachineOf(kind);
    if (!m || m->reels != reels) return;
    std::discrete_distribution<int> symbol(m->weights.begin(), m->weights.end());
    std::uniform_real_distribution<double> chance(0.0, 1.0);
    const uint32_t lines = std::clamp<uint32_t>(request_lines, 1, m->line_count);
    for (int attempt = 0; attempt < 100; ++attempt) {
      for (uint32_t r = 0; r < reels; ++r) {
        for (int row = 0; row < 3; ++row) {
          grid[r][row] = second && request_held[r] ? last.grid[r][row] : uint16_t(symbol(rng));
        }
        if (REXCVAR_GET(tdu2_casino_slot_force_jackpot))
          grid[r][1] = uint16_t(m->weights.size() - 1);
      }
      wins.clear();
      for (uint32_t l = 0; l < lines; ++l) {
        uint8_t cells[5] = {};
        for (uint32_t r = 0; r < reels; ++r) cells[r] = uint8_t(grid[r][m->lines[l][r]]);
        Win win;
        if (LineWin(kind, cells, uint16_t(l), win)) wins.push_back(win);
      }
      if (wins.empty() || chance(rng) < m->keep_win) break;
    }
  }
  std::memcpy(last.grid, grid, sizeof(grid));
  for (uint32_t r = 0; r < 5; ++r)
    for (int row = 0; row < 3; ++row) Store16(base, answer + 36 + 16 * r + 4 + 2 * row, grid[r][row]);
  // On a second chance machine (NbRelaunch, def + 236) the first draw shows its wins (their reels
  // lock themselves) and the second one pays.
  const bool pays = Load32(base, def + 236) == 0 || second;
  const uint32_t count = uint32_t(std::min<size_t>(wins.size(), 20));
  uint32_t total = 0;
  std::string text;
  Store16(base, answer + 34, uint16_t(count));
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t entry = answer + 116 + 12 * i;
    Store16(base, entry + 4, wins[i].ruleset);
    Store16(base, entry + 6, wins[i].code);
    Store16(base, entry + 8, wins[i].line);
    total += wins[i].pay;
    text += fmt::format(" [{} {} line {} pays {}]", wins[i].ruleset, wins[i].code, wins[i].line,
                        wins[i].pay);
  }
  if (!pays) total = 0;
  Store32(base, answer + 28, total);
  if (Trace()) {
    REXLOG_INFO("GAME slot payout: kind {} bet {} lines {} draw {} won {}{}", kind, request_bet,
                request_lines, request_draw, total, text);
  }
}

// sub_88CE2680 after a jackpot at 0x88CE2C98: r3 = sub_88A16930(prize), nonzero when the prize
// (machine + 1040: 48 the Test Drive car, 61 the Fashion outfit) is already owned; otherwise the
// game queues lobby event (6, 0 car / 1 outfit) and records the prize (sub_88A30B10).
void tdu2_casino_prize_owned(PPCContext& ctx, uint8_t* base) {
  (void)base;
  if (Trace()) REXLOG_INFO("GAME slot prize: already owned {}", ctx.r3.u32 & 0xFF);
}

// Entry of sub_88A162B8, which queues a casino lobby event (r3 kind, r4, r5); it drops the event
// while the byte at 0x893A9998 is set or the queue at 0x893D47F0 is not ready.
void tdu2_casino_lobby_event(PPCContext& ctx, uint8_t* base) {
  if (!Trace()) return;
  const uint32_t busy = base[0x893A9998] , ready = base[0x893D47F0];
  REXLOG_INFO("GAME casino lobby event: kind {} {} {}, busy {} ready {}", ctx.r3.s32, ctx.r4.s32,
              ctx.r5.s32, busy, ready);
}

// sub_88A2A440 (is a casino unlockable owned?) at 0x88A2A4E4: r30 the unlockable found by name;
// its type (u64 at *(r30 + 44)) 46 / 49 are the casino cars, owned only when the player's garage
// holds car 432 / 437; any other type counts as owned once unlocked.
void tdu2_casino_unlock_found(PPCContext& ctx, uint8_t* base) {
  if (!Trace()) return;
  const uint32_t type = Load32(base, Load32(base, ctx.r30.u32 + 44) + 4);
  REXLOG_INFO("GAME casino unlockable: type {} (46 / 49 = casino car 432 / 437)", type);
}

// sub_88A2A440 at 0x88A2A548: the garage holds the casino car (r11 its slot).
void tdu2_casino_unlock_car_owned(PPCContext& ctx, uint8_t* base) {
  (void)base;
  if (Trace()) REXLOG_INFO("GAME casino unlockable: the car is in the garage (slot {})", ctx.r11.s32);
}

# Casino offline (started 2026-11-02)

Goal: the Casino DLC's slot machines (and maybe roulette) without the dead online servers.
Addresses are the v4 DLL's (`game_v4\TestDrive2_DLL.xex`, base 0x88000000). Tools:
`tools\xexdump\xexdump.exe <xex> --at <addr> <n>`; string and address cross-references with the
scratch scripts `xref.py` (strings) / `aref.py` (addresses), lis + d-form scans of `game_v4\image.bin`.

## What the casino is

- Casino data loads with the DLC (`Dlc_Casino.big`, see V4_AND_DLC.md). The casino is its own
  island (`Islands\Casino\...`, cinematics `spt_casino_arrival` / `spt_hawai_departure` /
  `spt_ibiza_arrival`).
- Games: slot machines (`cas_slot_machine`), roulette (`cas_roulette`, `MngCasinoRoulette`),
  poker (`cas_poker`, cash games / sit-and-go / tournaments). No blackjack.

## Outcomes come from the server

The client sends requests and gets answers, by 16-bit CRC ids (name table registered at
0x88DBDE00 via sub_885320F0(table, id, name)):

| Message | Id |
|---|---|
| CRC_R_CASINO_GAME_SLOT_MACHINE | 0x0DFF |
| CRC_A_CASINO_GAME_SLOT_MACHINE | 0xC289 |
| CRC_R_CASINO_SLOT_MACHINE_GET_JACKPOT | 0x2075 |
| CRC_A_CASINO_SLOT_MACHINE_GET_JACKPOT | 0x57FB |

- Request ids are used in the slot game's code (0x88A27680, 0x88A2782C, 0x88A27940, 0x88A27A24,
  0x88A27B08, 0x88A27DA0, 0x88A29018) and at 0x887AD47C.. (another module).
- Client dispatcher around 0x88A4B240 (sub_88533390(msg, id) tests a message's id): a failed or
  timed-out slot request goes to sub_88A292E0; the slot answer goes to **sub_88A29C58(slot
  manager = (obj at r26+15180) - 144 + 0x11D250, msg)**.
- sub_88A29C58: the message's status at msg+1580 (sub_88533420): 1 = error path (sub_88A294D0),
  4 = OK: builds an answer struct on the stack (ctor sub_882C1868), unpacks it (sub_88DBD728) and
  hands it to **sub_88A28F60(manager, &answer)**, which applies the spin.
- Answer struct (from ctor/unpacker; packer is sub_88DBD810):
  - +0x00 message header (vtable 0x88138394, 9, ...)
  - +0x1C u32 (credits won or balance? to find)
  - +0x20 u16 count (<= 5) of 16-byte entries at +0x24 (vtable 0x881152BC + six u16): reels?
  - +0x22 u16 count (<= 20) of 12-byte entries at +0x74 (vtable 0x881152C8 + two u16): lines?
  - +0x164 16 bytes
- Plan: hook the request send, build this struct (outcome from the machine's own pay table)
  and call sub_88A28F60 directly; same for the jackpot request. Meaning of the fields: read
  sub_88A28F60 and the casino DB tables (DBCasinoLevel/Reward/...).

## Developer switches in the DLL

Console commands registered around 0x88F41D30 (sub_884BBBF8(console, name, handler, ...)):
`CASINOFAKESTANDALONE` (handler 0x88F3DAE8, sets byte 0x893A9990), `CASINOFAKETRIAL`
(0x88F3DA50, sets 0x893A9998), `CASINO_FORBID_SLOT_MACHINE`, `CASINO_FORCE_DLC`,
`SETCASINOGAMEAUTOBETBOT`, `CASINOSPEEDY`, ... The two flags are read in ~100 places (the
standalone "TDU2 Casino" product mode); unclear yet whether it helps offline. Script queries
`/:IsCasino`, `/:IsCasinoStandAlone`, `/:HasCasino`, `/:IsBootCasino` (0x88F68E74..).

## Open

- How the player reaches the casino and what blocks it offline (needs an in-game try).
- sub_88A28F60's use of the answer; pay tables; balance/chips storage (casino save data is also
  server-side: CRC_*_SAVEGAME_CASINO_GET/SET_PLAYER_DATA).

## In-game tries (2026-11-02, user play-tests)

1. Offline (local profile): driving to the casino building (on the main island) shows "You need
   to be signed in to Xbox LIVE in order to access extended content" (DLC panel).
2. `--xam_report_live_signin=true` (SDK: profile reported as signed into LIVE): the title says
   "Your gamer profile does not have the correct permissions to access Xbox LIVE functionality".
   SDK change: `XamUserCheckPrivilege` now grants every privilege while that cvar is on (logs
   each privilege asked once: 243-254).
3. With privileges granted: at the title "The Test Drive Unlimited 2 server is not available at
   this time". So with LIVE the game goes for its server login at startup.
4. `--xam_trace_signin_callers=true` (SDK diagnostic: each distinct guest call chain of
   XamUserGetSigninState): only three chains, all at startup (XDK online library 885FF090 /
   886DD328 and the game's poller thread 8891A448 -> 8891BE3C, a state machine that caches the
   result in its object +200/+208). Nothing new at the casino door: the casino reads cached state.
5. `--tdu2_casino_fake_standalone=true` (project: holds byte 0x893A9990 = 1 once frames are
   drawn): the game becomes the stand-alone **"TDU2 Casino Online"** product (own title screen,
   "Press START"); Start shows "You need to be signed into Xbox LIVE to access Xbox LIVE game play
   features" and goes back to the title.

Conclusion: both ways in end at the TDU2 server login. Next: find the login state machine (what
sets "server not available", the poller at 8891A448 and the online manager behind 88DDF814 /
88F9C734) and make it report a logged-in session without a server, then answer the casino's
requests (spin, jackpot, casino player data) locally.

## Getting the game to its server (2026-11-02, later)

Tools added:
- `--tdu2_game_log=true` (project, `src/tdu2_game_log.cpp`, hooks at sub_885F04B8 and
  sub_88534640): the game's own log lines (login, network, casino) in our log as `GAME ...`.
- SDK `--xam_trace_net=true`: first calls of the network functions (socket, connect, sendto,
  recvfrom, XNet*).
- SDK `--xam_net_redirect=208.95.185.198=127.0.0.1`: outgoing connections/datagrams to an address
  go elsewhere; replies from the target are reported as from the original address.
- SDK `--xam_title_servers=208.95.185.198`: `XamCreateEnumeratorHandle` (app 0xFC, message
  0x58039 = XTitleServerCreateEnumerator) returns these servers (XTITLE_SERVER_INFO, 208 bytes);
  with it `XNetServerToInAddr` / `XNetInAddrToServer` map a server to itself, `XNetConnect`
  succeeds and `XNetGetConnectStatus` reports connected.
- SDK fixes: `XNetGetEthernetLinkStatus` / `XNetGetTitleXnAddr` report a connected, online network
  while `xam_report_live_signin` is on; `XSocket::SendTo` byte-swapped the address and port (sent
  to 1.0.0.127:10275 instead of 127.0.0.1:9000), `RecvFrom` the port.
- `tools/tdu2_server/listen.py [port] [log]`: logs TCP connections and UDP datagrams.

What the game does (game log):
- `Set ORB = 208.95.185.198 [ 9000 ]` at startup: the ORB server (Eden's), UDP port 9000.
- Login (`GMLoginNew`, sub_88B26E30 "[LOGIN] Proxy connection"): online manager *0x89084ED4,
  vtable 0x88022EFC, slot 13 = sub_885FBD98: XTitleServerCreateEnumerator(8 servers) +
  XEnumerate; sub_885FBEF8 picks one at random, XNetServerToInAddr (service 0x49470800),
  XNetConnect, polls XNetGetConnectStatus; connected -> the ORB address = that server, port 9000.
  Failing any step = state 24, "server not available".
- With all of the above: `GetRPCHandlersEx() sent to Orb(208.95.185.198:9000)`, a 72-byte UDP
  datagram from port 8889 every 5 s, received by the listener (`runs/c8_listen.log`):
  `50 9a 00 00 00 01 00 00 13 88 00 3c 3e 4a 00 00 00 01 00 00 00 00 00 00 00 01 2a cb 5f 79 ...`
  (12-byte header, 0x003C = the 60 bytes after it; the last 48 look encrypted or random). After
  30 s without an answer: `GetRPCHandlersEx() => EDNETSERVICE_STATE_ERROR`, then it retries.
- Run line: `play_v4.ps1 -Extra @("--xam_report_live_signin=true", "--tdu2_game_log=true",
  "--xam_net_redirect=208.95.185.198=127.0.0.1", "--xam_title_servers=208.95.185.198")` with
  `python tools/tdu2_server/listen.py 9000 <log>` running.

Next: decode the packet format from the sender (edNetProxyClient / edLiveServerDeclaration,
GetRPCHandlersEx near 0x88602DFC), answer GetRPCHandlersEx from the stand-in server, then login
(CRC_R_LOGIN), then the casino's requests.

## The ORB protocol, first answers (2026-11-02)

Decoded from the edNet code (no encryption):
- One UDP datagram = one outer message, big-endian: u16 id, then fields.
  `0x509A` request: u32 request number, u32 timeout ms, embedded message (sender sub_88535E58);
  `0xD572` one-way: embedded message; `0x984E` answer: u32 request number, embedded message;
  `0xA4BC` answer: u32 number, two u32, embedded; `0x08E7` ack: u32 number (dispatcher
  sub_88539440, answer parse sub_88535C50).
- Embedded message: u16 length, then the inner message: u16 id, then fields (buffer helpers:
  sub_88533390 check id, sub_88533420 read u16, sub_88533650 read u32, sub_88533828 embedded).
- **Message id = fold16(CRC-32(signature))**, fold16(x) = (x >> 16 ^ x) & 0xFFFF, the signature
  being the RPC declaration string in the DLL (sub_88534450: hash sub_88532288). For example
  `coreresquests::r_get_request_handlers_ex(uint user_id_in,ulonglong session_id_in,ushort
  request_crc_in[COREREQUESTS_MAX_GETRPC_HANDLERS_EX],object context=NULL)` = 0x3E4A.
  `tools/tdu2_server/messages.txt`: 658 ids with their signatures or names.
- GetRPCHandlersEx answer (0x2DC2): per requested id `(u16 id, u32 ip, u16 port)`; the game
  takes the ORB's own address for every service and the port from the answer (88DC32E0).

`tools/tdu2_server/server.py` answers GetRPCHandlersEx (every service on the ORB itself) and
logs everything else decoded. Result (`runs/d1`, `runs/d1_server.log`):
`edLiveServerDeclaration::GetRPCHandlersEx() => OK`, `**GetRPCHandlersEx() Took = 17 Ms**
result = SUCCESS`, then the game asks for `ednetresourceorb::r_open_file(netconfig_x360.xml)`
(1 s retries; "NetConfig Download FAILED" after ~11 s), logs through `coreresquests::r_log`,
"Connecting to game server : 4000", `SendLogin` -> `CRC_R_LOGIN` (0xBB4F, 20 s timeout).

Next: answer the file open (or let it fail cleanly), then CRC_R_LOGIN, then the requests after it.

## Login works; the casino door is now the DLC check (2026-11-02)

- Login answer (handler near 0x88DCD94C, `CRC_A_LOGIN` 0xD043): `u8 1` (success), u32, u32 user
  id, **u32 rights**, u64 session id. The rights mask is stored at 0x892DA1D8 + 96; the game tests
  five bits, each allowing a feature when set: 0x2 casino (else "casino locked", 88D44F4C), 0x4,
  0x20, 0x80, 0x100 (`GServiceOnline::CheckRight`, 88DD3264). The stand-in grants 0x1A6.
- `ednetresourceorb::r_open_file(netconfig_x360.xml)` answered with errcode 1 (fails at once).
- After login the game sends stats, casino statistics, clan, photo, weather and MyLife requests
  (no answers yet) and plays on normally; the casino door still shows "You need to be signed in
  to Xbox LIVE in order to access extended content", and the title showed a content error.
- The DLC layer (`edLiveCommerceHandlerTDU`, 0x88DE7xxx): sub_88DE7DC0(type, hashcode) logs
  `_IsDlcPhysicallyPresent` (sub_88F5FC90: the (type, hashcode) items of the loaded packs, list
  at +1728) and, once logged in (byte 0x890D2468 + 77), looks the item up in the Marketplace
  offers (list at 0x892DA274 + 992, filled by `BeginEnumeration(profile_index, category)` and
  `_GetMarketplaceCounts`, which fail: "Overlapped Error 0x80004005"). Offers carry a hashcode
  matched to the game's DB; `DlcInfos(..., _bPurchased=...)` reports the result.
- Next: emulate the Marketplace offer enumeration in the SDK (the casino offer as purchased), or
  find exactly which (type, hashcode) the casino door asks for and why the loaded casino pack
  doesn't register it.

## Online without errors; the casino door now needs its game master (2026-11-02, evening)

- The login answer's u64 is the **content version**, not a session id: GMLoginNew (88B279DC)
  compares its low 32 bits with the DLC manager's (+12 of *0x890D1930; 4 with the Mandatory 04
  set). Higher installed -> "Content package version mismatch" (text 0x1D72); lower ->
  "You are missing some content packages" (0x1CDD). The stand-in now sends exactly 4.
- Rights bit **0x1** is online play: missing, the game announces a ban after login (88C180E0
  announces missing 0x100 = 0x1DF8, 0x2 = 0x1DF6, 0x1 = 0x1DF9, 0x4 = 0x1DF7). Rights 0x1A7.
- The server now acknowledges every request at once (0x08E7).
- `--tdu2_casino_dlc_present=true` (src/tdu2_casino.cpp, return_on_true hook at the entry of
  sub_88F5FC90): the casino DLC item (GameModes 1, /:HasCasino) is reported present. Reporting all
  GameModes items caused the mismatch screen too (GameModes 2 is another, absent mode).
- With the marketplace failing (XLIVEBASE message 0x58009 = XContentGetMarketplaceCounts, not
  implemented in the SDK), the game falls back to offers built from the installed packages:
  `LOCAL_DLC_0x494708040F000008` (GameModes) is the casino.
- `tdu2_popup` hook (sub_88F69BB0 = text by id, 623 callers) logs each text id with its callers
  under the game log: it found the mismatch (88B279FC) and ban (88C18188) messages.
- Watch out: the server runs as `python3.11.exe`; stop it by command line (`server.py`), not by
  the name `python.exe` (and not from a command whose own line contains `server.py`). Several
  "no change" results this session were an old server still bound to the port.
- Result: the title logs in without any notice, the online marker is green, and the casino door
  says "The Test Drive Unlimited 2 server is not available at this time". The game switched to
  `CP2PGameService::ChangeSessionMode(GameMasterQuery)` and sent nothing new to the stand-in
  (only an unknown request 0xC7E3 once, and 0x0663, answer 0x7629 = a 264-entry table, likely
  owned cars). Earlier logs show `edLiveLobbyHandler::Configure XSessionSearch failed (0x7a)`:
  the casino's game master is probably found through Xbox LIVE matchmaking (XSession*), which
  the SDK doesn't implement.
- Next: trace GameMasterQuery (CP2PGameService, 88D99BF4) and what makes the casino panel
  (sub_88AFF3F0) pick "server not available"; then XSessionSearch / XSessionCreate for the game
  master, and the CREATEORJOIN_GAMEMASTER requests on the stand-in.
- Stand-alone casino mode (`--tdu2_casino_fake_standalone=true`) with the stand-in: logs in, then
  the loading screen waits on unanswered requests (clan info timing out after ~20 s, MyLife stats,
  0x0663). With acks only it eventually loaded, but into Ibiza free roam, not the casino; with
  empty answers to every unknown request it hung. The stand-in now answers clan info (no clan),
  MyLife stats (none) and 0x0663 (none) and only acks the rest. Stand-alone mode doesn't skip the
  game master, so it's set aside; the main game's casino door is the way in.

## Inside the casino: game master, session, slot machines (2026-11-02, night)

- Game master: `CRC_R_CREATEORJOIN_GAMEMASTER_FREERIDESESSION_EX` (0xC7E3) comes one-way; the
  stand-in answers with its own request `A_CREATEORJOIN` (0xA638: u8 1 = create, then the
  embedded 0xBCD8 description with game id 1001; id 0 is refused). Netconfig download (state 2)
  and `--tdu2_casino_dlc_present` (also the purchased verdict at 0x88DE7FE4) open the door.
- Casino message frame: u16 id, **f32 1.0**, u16 action (requests) / status (answers), 22-byte
  header (three 4-byte values, u32 game id, three u16; the last u16 is the slot machine the
  player sits at, 0xFFFF none), fields. The answer dispatcher (sub_88A4ADB8) drops any answer
  whose float isn't 1.0 (this hid every answer at first). Answers echo the request's header.
- `CRC_A_CASINO_SESSION_ID` (0xC1DB, handler sub_88A45E30): status 4, header, u16 result
  (**0 = valid**: sets the session flag at +52 that clears "Searching for session" and that the
  slot machines check), u32 feature mask, u16 count. While seated, a session answer without the
  player's machine in the header drops the seat: "Unknown error of the Casino server"
  (sub_88A438A8 value 6, kind 4). The game refreshes the session every ~15 s.
- Slot machines (`CRC_R_CASINO_GAME_SLOT_MACHINE` 0x0DFF -> 0xC289, handler sub_88A29C58):
  - action 0 sits down: status 1 answer, header, u16 0 (sub_88A294D0 switches the game mode to
    7001 and links the machine; without it, spin results are dropped: sub_88A27208 = 0).
  - action 3 spins (fields seen: `00 00`, `00 02 00 01`): status 4 answer, header, u32 win, u16
    reels (must equal the machine's +880, 3 on Test Drive), u16 wins (<= 20), per reel 6 u16
    (only the second is used: the stop; the others 0, sub_88CECFF0), per win 3 u16 (matched
    against the machine's pay lines, sub_88CEBEF8: 4 to 10 per machine), string (<= 16 bytes).
  - action 2 stands up; `CRC_R_CASINO_SLOT_MACHINE_GET_JACKPOT` (0x2075 -> 0x57FB) needs only
    a status.
- `--tdu2_casino_offline_session=true` lets the slot machines' check (sub_88A457E8: session flag,
  count under the limit, online state sub_88A45620 == 3) pass.
- Traces under `--tdu2_game_log`: casino dialogs, session answers, slot status / machine / reels /
  pay lines. Kill the game gently (CloseMainWindow) or the log loses its last lines.
- Result: the Test Drive slot machine sits down and spins repeatedly (no wins yet).
- Next: wins (the pay line table and the 3-u16 win entries; the u32 win and the chip balance),
  the other machine types (5-reel, Fashion, Classic), then the in-process C++ stand-in.
- Machine types seen working (user play-test): Test Drive (3 reels), Classic (3), Fashion (3),
  Beach (3; Second turn + Lock/Unlock: hold reels and re-spin), High Life (5), video poker (5
  cards; Second turn + Lock/Unlock to hold cards). Video poker needs a real deck (no duplicate
  cards), held cards kept on the second turn, and poker hand scoring.
- Test Drive pay table (in-game "Gains", 10 entries = the machine's 10 "pay lines", so the pay
  line table is the list of winning combinations): 3 trophies 15,000; 3 flags 5,000; 3 stopwatches
  2,000; 3 wheels 1,500; 3 lights 500; the whole car (front, middle, rear) 50,000 + JACKPOT (wins
  the Audi R8 Spyder with a cutscene); 2 car pieces (any) 750; 2 trophies 250; 1 car piece (any)
  50. Whether the amounts scale with the bet is still open.
- Classic pay table (10 entries): 3 diamonds 10,000 + JACKPOT; 3 sevens 2,500; 3 triple BARs 750;
  3 double BARs 200; 3 BARs 100; 3 strawberries 75; 3 raspberries 50; 3 cherries 35; any 3 BARs
  40; any 3 fruit 10. Classic plays up to 3 lines (rows), switched with Left/Right; each active
  line raises the bet. So a spin's wins are per line: the 3-u16 win entries are likely (line,
  combination, ...), and the spin request's fields (`00 00` or `00 02 00 01`) likely carry the
  active lines.
- High Life pay table (26 entries, matching its 26 "pay lines" in the trace; 5 reels, 9 crossed
  lines switched with Left/Right):
  - 3 of a kind: coin 1,000; yacht 250; cruiser 150; speedboat 100; green cocktail 20; blue 15;
    pink 10.
  - 4 of a kind: coin 15,000; yacht 5,000; cruiser 2,500; speedboat 1,500; green 300; blue 200;
    pink 100.
  - 5 of a kind: coin 1,000,000 + JACKPOT; yacht 250,000; cruiser 100,000; speedboat 50,000;
    green 10,000; blue 4,000; pink 2,500; 5 any (boats?) 4,000; 5 any (cocktails?) 150.
  - Chips (likely a scatter, anywhere): 3 = 5, 4 = 50, 5 = 1,000.
- Fashion (male; a female twin exists for female characters, presumably the same): ₵10 a spin,
  3 reels showing outfit pieces; a full matching outfit pays: black suit 3,000 + JACKPOT (likely
  awards the outfit), brown suit 500, navy sweater + white trousers 100, red "777" T-shirt +
  shorts 50. 4 entries, matching the 4 "pay lines" one machine reported in the trace.
- Beach pay table (10 entries): 3 suns 75,000 + JACKPOT; 3 coconuts 10,000; 3 triple surfboards
  3,000; 3 double surfboards 1,000; 3 single surfboards 500; 3 triple flowers 1,500; 3 double
  flowers 250; 3 single flowers 150; any 3 surfboards 30; any 3 flowers 15. Crossed lines (the
  help picture shows rows and diagonals). Second chance: after the first draw the player locks
  reels (reels in a winning combination lock themselves) and redraws the rest; with every reel
  locked the second draw changes nothing and pays. So the second-draw request must carry the
  locked reels, and the answer must keep their stops.
- Video poker pay table (9 entries): royal flush 200,000 + JACKPOT; straight flush 15,000; four
  of a kind 1,000; full house 300; flush 250; straight 150; three of a kind 25; two pair 10; a
  pair 5 (the example is a pair of sixes, so any pair). Second turn: hold cards, redraw the rest
  from the same deck.
- Planned payouts (in-process, reading each machine's data): random stops over the whole reel
  strip; per active line, look up the symbols in the machine's combination table (scatters
  anywhere); keep locked reels on a second draw; video poker deals from a shuffled 52-card deck
  and scores poker hands; jackpots that award a car or outfit need their own handling.
- Machine definitions (machine + 608, logged under the game log): NbLines +224, bet per line +228
  (Test Drive 100, Classic 2, Beach 15, High Life 10, Fashion 10, video poker 5), LineType +232
  (0 rows, 1 crossed), NbRelaunch +236 (second turn), NbDifferentSymbol +240, JackpotID +244,
  kind +260 (0 Test Drive, 1 Fashion, 2 video poker, 3 Beach, 4 Classic, 5 High Life),
  ResolveArray +264 (24-byte rules: Ruleset, RulesetCode, HihglightIndex, JackpotCode, u16 Prize;
  no amounts or symbol patterns: the server owned those).
- No reel strips: a reel's first three answer values are its top, middle and bottom symbols.
  Symbols are numbered cheapest first (calibration, `--tdu2_casino_slot_calibrate`): Test Drive
  light, wheel, stopwatch, flag, trophy, car piece; Classic cherry, raspberry, strawberry, BAR,
  2 BAR, 3 BAR, 7, diamond; Beach 1/2/3 flowers, 1/2/3 surfboards, coconut, sun; High Life chips,
  pink, blue, green, speedboat, cruiser, yacht, coin; video poker 52 cards, suit * 13 + rank
  (hearts first, then spades; ace low).
- Spin request (action 3) fields: u32 bet, u16 active lines. Actions 4 and 6 are copies of the
  result the game sends to spectators (P2P), not server requests.
- Payouts (`--tdu2_casino_slot_payouts`, src/tdu2_casino_slots.cpp): the game draws the grid
  (weighted symbols, winning grids kept with a per-machine chance; ~95% return), evaluates the
  active lines and writes the wins (Ruleset, RulesetCode, line) and total into the answer.
  Untested guesses: the code order of Test Drive and High Life rules, the High Life line shapes,
  the meaning of the win's third value (line) and of the u32 (taken as the amount won).
- First payout test (user): Test Drive 1 car piece 50, Classic any BAR 40 on line 1 (lines: 1
  middle, 2 top, 3 bottom), Fashion sweater 100 (the side panels are fixed jackpot art; the
  three reels are the middle column's segments) all showed in the win counter, so the answer's
  u32 is the amount won and a win's third value is the 0-based line. High Life's lines 4-9 were
  wrong (line 6 is top, middle x3, top); now taken from the line markers.
- Second chance machines (Beach, video poker) spin with action 5 (sub_88A276F0, packer
  sub_88DBEA38): u32 bet, u16 lines, u16 hold count, u16 draw (0 first, 1 second), then a u16
  hold flag per reel / card (the second draw's bet is 0). The payouts keep held reels / cards
  (poker draws the rest from the same deck) and pay only on the second draw.
- Standing up (action 2) is answered with a spin result too; the payout only fills an answer that
  follows a spin request (action 3 / 5), so leaving a machine no longer pays the last win again.
- Jackpots (tested with `--tdu2_casino_slot_force_jackpot`, which lands the top symbol on the
  middle line): the win matcher sub_88CEBEF8 stores the rule's JackpotCode at machine + 1036 and
  Prize at + 1040. The game awards prizes itself, no server message: sub_88CE2680 (0x88CE2C6C)
  asks sub_88A16930(prize) whether it is owned; if not, prize 48 (Test Drive car) queues lobby
  event (6, 0) and prize 61 (Fashion outfit) (6, 1) with sub_88A162B8, then records it
  (sub_88A30B10). sub_88A16930 maps the prize to a MngCasinoUnlockable entry (CASINO_CAR_1,
  VIPACCESS, CASINO_CAR_VIP, STICKER_SET_WON, FURNITURE_SET_WON; handlers in the table at
  0x8817DC60) and sub_88A2A440 checks it: type 46 / 49 are the casino cars, owned when the garage
  holds car 432 / 437; other types count as owned once unlocked. On the user's save car 432 is
  in garage slot 1, so the jackpot paid 50,000 and played the machine's cinematic but skipped
  the car and the lobby cinematic, as the original does.
- In the game (`--tdu2_orb_in_process`, src/tdu2_orb.cpp): the ORB stand-in is ported to C++ and
  answers through the SDK's virtual hosts (rex/net/virtual_host.h: datagrams sent to a
  registered address and port go to a handler, whose replies are queued on the sending socket and
  seen by recvfrom, select and FIONREAD). No Python server and no --xam_net_redirect: login,
  netconfig, the casino session and the slot machines all worked (user test 2026-11-02). Launch
  flags: --xam_report_live_signin --xam_title_servers=208.95.185.198 --tdu2_casino_dlc_present
  --tdu2_casino_offline_session --tdu2_casino_slot_payouts --tdu2_orb_in_process.
- Default (2026-11-02): `tdu2_casino` (settings menu GAME page, on) replaces the launch flags:
  the app sets the LIVE sign-in and the server address before the kernel starts, and the game
  module's casino options read it (CasinoEnabled; they are not registered yet at that point).
- The world while signed in (src/tdu2_online_world.cpp, `tdu2_online_ai`, on): online the game
  keeps its bots (the Bots table's named drivers) out, in two places. The traffic manager
  (0x891EF100) asks sub_88F16280 every frame whether a network session runs and turns the bots off
  while it does; and its +14030 (bots held back, set at free ride start) is cleared by
  sub_88B8D510 only when sub_88DD30E0(0, -1) reports no working connection. Both take the offline
  way while the player is alone in the session; test boots: bots on online as offline.

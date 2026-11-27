// tdu2 - the ORB server in the game (docs/CASINO.md): with --tdu2_orb_in_process the datagrams
// TDU2 sends to its dead ORB server (208.95.185.198:9000) are answered here, through the SDK's
// virtual hosts (rex/net/virtual_host.h), instead of by tools/tdu2_server/server.py over the
// network. No other process and no server socket: what a phone build needs. It answers what the
// Python stand-in answers (login, files, casino session, slot machines, game master); the slot
// spins themselves are drawn in the game (tdu2_casino_slots.cpp).
//
// Wire format (the game's edNet code, v4 DLL):
// - A datagram is one outer message: u16 id, then fields, big-endian.
//   - 0x509A request: u32 request number, u32 timeout (ms), embedded message.
//   - 0xD572 one-way: embedded message.
//   - 0x984E answer: u32 request number, embedded message.
//   - 0x08E7 ack: u32 request number.
// - An embedded message is u16 length, then the inner message: u16 id, then its fields.
// - Message ids are fold16(CRC-32(signature string)), the signatures being the game's RPC
//   declarations (tools/tdu2_server/messages.txt).

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/net/virtual_host.h>

REXCVAR_DEFINE_BOOL(tdu2_orb_in_process, false, "TDU2",
                    "Answer the ORB server (casino, login) in the game instead of over the "
                    "network (no tools/tdu2_server, no --xam_net_redirect)");

bool CasinoEnabled();  // tdu2_casino.cpp

namespace {

constexpr uint32_t kOrbAddress = 0xD05FB9C6;  // 208.95.185.198
constexpr uint16_t kOrbPort = 9000;

bool Trace() { return rex::cvar::GetFlagByName("tdu2_game_log") == "true"; }

uint16_t MessageId(std::string_view signature) {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  uint32_t crc = 0xFFFFFFFFu;
  for (unsigned char ch : signature) crc = table[(crc ^ ch) & 0xFF] ^ (crc >> 8);
  crc ^= 0xFFFFFFFFu;
  return uint16_t((crc >> 16) ^ crc);
}

constexpr uint16_t kOuterRequest = 0x509A, kOuterOneWay = 0xD572, kOuterAnswer = 0x984E,
                   kOuterAck = 0x08E7;

const uint16_t kRGetRequestHandlersEx = MessageId(
    "coreresquests::r_get_request_handlers_ex(uint user_id_in,ulonglong session_id_in,"
    "ushort request_crc_in[COREREQUESTS_MAX_GETRPC_HANDLERS_EX],object context=NULL)");
const uint16_t kAGetRequestHandlersEx = MessageId(
    "coreresquests::a_get_request_handlers_ex((ushort request_crc_in,uint ip_address,"
    "ushort port)[COREREQUESTS_MAX_GETRPC_HANDLERS_EX])");
const uint16_t kROpenFile = MessageId(
    "ednetresourceorb::r_open_file(byte facility,uint user_id,string filename,"
    "byte bupdload_wanted,ed32 uploadtotalsize)");
const uint16_t kAOpenFile = MessageId(
    "ednetresourceorb::a_open_file(byte errcode,uint fileid,uint totalsize,uint maxretry,"
    "uint timeout)");
const uint16_t kRGetFile = MessageId("ednetresourceorb::r_getfile(uint fileid,uint offset)");
const uint16_t kAGetFile = MessageId(
    "ednetresourceorb::a_getfile(byte errcode,uint fileid,uint offset,ushort nexttimewait,"
    "buffer datas=NULL)");
// Fixed ids (no signature). Clan info: u8, u8 has-clan. MyLife stats: u8 1 = success, u32 user.
// 0x0663: u32 user, u32 count of server-owned cars.
constexpr uint16_t kRClanGetInfo = 0x539A, kAClanGetInfo = 0xFA1A;
constexpr uint16_t kRStatsGetAllMyLife = 0xF8B0, kAStatsGetAllMyLife = 0xA330;
constexpr uint16_t kROwnedList = 0x0663, kAOwnedList = 0x7629;
// Game master: the client's CRC_R_CREATEORJOIN_GAMEMASTER_FREERIDESESSION_EX (one-way) is
// answered with the server's own request 0xA638: u8 1 = create (the game hosts), then the
// session description, with a game id the game accepts.
constexpr uint16_t kRCreateOrJoinGm = 0xC7E3, kACreateOrJoinGm = 0xA638;
constexpr uint32_t kGameId = 1001;
// Login: byte 1 = success, u32, u32 user id, u32 rights (online, casino, stickers, ...), u64
// content version (the installed DLC pack, 4).
constexpr uint16_t kRLogin = 0xBB4F, kALogin = 0xD043;
constexpr uint32_t kUserId = 1;
constexpr uint32_t kRights = 0x1 | 0x2 | 0x4 | 0x20 | 0x80 | 0x100;
constexpr uint64_t kContentVersion = 4;
// Casino messages: u16 id, f32 1.0, u16 action / status, the request's 22-byte header, fields.
constexpr size_t kCasinoHeader = 22;
constexpr uint16_t kCasinoOk = 4;
constexpr uint16_t kRCasinoSessionId = 0x612E, kACasinoSessionId = 0xC1DB;
constexpr uint16_t kRSlot = 0x0DFF, kASlot = 0xC289;
constexpr uint16_t kSlotSeated = 1;
constexpr uint16_t kSlotReels = 5;
constexpr uint16_t kRSlotJackpot = 0x2075, kASlotJackpot = 0x57FB;

// netconfig_x360.xml must download (any content) or the casino door says "server not
// available".
const std::map<std::string, std::string>& Files() {
  static const std::map<std::string, std::string> files = {
      {"netconfig_x360.xml",
       "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<netconfig>\n</netconfig>\n"},
  };
  return files;
}
constexpr uint32_t kGetFileChunk = 1024;

struct Writer {
  std::vector<uint8_t> bytes;
  Writer& U8(uint32_t v) {
    bytes.push_back(uint8_t(v));
    return *this;
  }
  Writer& U16(uint32_t v) { return U8(v >> 8).U8(v); }
  Writer& U32(uint32_t v) { return U16(v >> 16).U16(v); }
  Writer& U64(uint64_t v) { return U32(uint32_t(v >> 32)).U32(uint32_t(v)); }
  Writer& F32(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    return U32(bits);
  }
  Writer& Bytes(const uint8_t* data, size_t size) {
    bytes.insert(bytes.end(), data, data + size);
    return *this;
  }
  Writer& Bytes(const std::vector<uint8_t>& data) { return Bytes(data.data(), data.size()); }
};

uint32_t Read16(const uint8_t* p) { return uint32_t(p[0]) << 8 | p[1]; }
uint32_t Read32(const uint8_t* p) { return Read16(p) << 16 | Read16(p + 2); }

class Orb {
 public:
  void Datagram(const uint8_t* data, size_t size, rex::net::VirtualReplies& replies) {
    std::lock_guard<std::mutex> lock(mutex_);
    replies_ = &replies;
    if (size < 2) return;
    const uint32_t outer = Read16(data);
    if (outer == kOuterRequest && size >= 12) {
      const uint32_t number = Read32(data + 2);
      const size_t length = std::min<size_t>(Read16(data + 10), size - 12);
      // Every request is acknowledged at once (events need nothing more).
      Send(Writer().U16(kOuterAck).U32(number).bytes);
      Request(number, std::vector<uint8_t>(data + 12, data + 12 + length));
    } else if (outer == kOuterOneWay && size >= 4) {
      const size_t length = std::min<size_t>(Read16(data + 2), size - 4);
      std::vector<uint8_t> inner(data + 4, data + 4 + length);
      if (inner.size() >= 2 && Read16(inner.data()) == kRCreateOrJoinGm) Request(0, inner);
    }
  }

 private:
  void Send(std::vector<uint8_t> packet) { replies_->push_back(std::move(packet)); }

  void Answer(uint32_t number, const std::vector<uint8_t>& inner) {
    Send(Writer().U16(kOuterAnswer).U32(number).U16(uint32_t(inner.size())).Bytes(inner).bytes);
  }

  // A request from the server to the game (numbered apart from the game's).
  void ServerRequest(const std::vector<uint8_t>& inner) {
    Send(Writer()
             .U16(kOuterRequest)
             .U32(++server_requests_)
             .U32(5000)
             .U16(uint32_t(inner.size()))
             .Bytes(inner)
             .bytes);
  }

  static std::vector<uint8_t> CasinoAnswer(uint16_t id, const std::vector<uint8_t>& request,
                                           const std::vector<uint8_t>& fields,
                                           uint16_t status = kCasinoOk) {
    Writer w;
    w.U16(id).F32(1.0f).U16(status);
    for (size_t i = 0; i < kCasinoHeader; ++i) w.U8(8 + i < request.size() ? request[8 + i] : 0);
    return w.Bytes(fields).bytes;
  }

  std::vector<uint8_t> SlotResult() {
    Writer w;
    w.U32(0).U16(kSlotReels).U16(0);
    for (int r = 0; r < kSlotReels; ++r) w.U16(0).U16(rng_() % 3).U16(0).U16(0).U16(0).U16(0);
    return w.U16(0).bytes;
  }

  void Request(uint32_t number, const std::vector<uint8_t>& inner) {
    if (inner.size() < 2) return;
    const uint32_t id = Read16(inner.data());
    const uint8_t* p = inner.data();
    const size_t n = inner.size();
    if (Trace()) REXLOG_INFO("GAME orb: request {} {:04X} ({} bytes)", number, id, n);
    if (id == kRGetRequestHandlersEx) {
      // user id, session id, then the request ids to place: every one is served here.
      Writer w;
      w.U16(kAGetRequestHandlersEx);
      for (size_t i = 14; i + 1 < n; i += 2) w.U16(Read16(p + i)).U32(0).U16(kOrbPort);
      Answer(number, w.bytes);
    } else if (id == kROpenFile && n >= 9) {
      const size_t length = std::min<size_t>(Read16(p + 7), n - 9);
      const std::string name(reinterpret_cast<const char*>(p + 9), length);
      auto it = Files().find(name);
      if (it == Files().end()) {
        Answer(number, Writer().U16(kAOpenFile).U8(1).U32(0).U32(0).U32(0).U32(0).bytes);
      } else {
        const uint32_t file_id = uint32_t(file_ids_.size()) + 1;
        file_ids_[file_id] = name;
        Answer(number, Writer()
                           .U16(kAOpenFile)
                           .U8(0)
                           .U32(file_id)
                           .U32(uint32_t(it->second.size()))
                           .U32(3)
                           .U32(5000)
                           .bytes);
      }
      if (Trace()) REXLOG_INFO("GAME orb: file {} {}", name, it == Files().end() ? "not served" : "opened");
    } else if (id == kRGetFile && n >= 10) {
      const uint32_t file_id = Read32(p + 2), offset = Read32(p + 6);
      std::string content;
      if (auto f = file_ids_.find(file_id); f != file_ids_.end()) content = Files().at(f->second);
      const size_t start = std::min<size_t>(offset, content.size());
      const size_t length = std::min<size_t>(kGetFileChunk, content.size() - start);
      Answer(number, Writer()
                         .U16(kAGetFile)
                         .U8(content.empty() ? 1 : 0)
                         .U32(file_id)
                         .U32(offset)
                         .U16(0)
                         .U16(uint32_t(length))
                         .Bytes(reinterpret_cast<const uint8_t*>(content.data()) + start, length)
                         .bytes);
    } else if (id == kRClanGetInfo) {
      Answer(number, Writer().U16(kAClanGetInfo).U8(0).U8(0).bytes);
    } else if (id == kRStatsGetAllMyLife) {
      Answer(number, Writer().U16(kAStatsGetAllMyLife).U8(1).U32(kUserId).bytes);
    } else if (id == kROwnedList) {
      Answer(number, Writer().U16(kAOwnedList).U32(kUserId).U32(0).bytes);
    } else if (id == kRCreateOrJoinGm) {
      // Embedded parts: an empty object, then the session description (u16 0xBCD8, u64, u32
      // game id, ...), echoed back with our game id (0 is refused).
      std::vector<std::vector<uint8_t>> parts;
      for (size_t at = 2; at + 2 <= n;) {
        const size_t length = std::min<size_t>(Read16(p + at), n - at - 2);
        parts.emplace_back(p + at + 2, p + at + 2 + length);
        at += 2 + length;
      }
      std::vector<uint8_t> description =
          parts.size() > 1 ? parts[1] : (parts.empty() ? std::vector<uint8_t>() : parts[0]);
      if (description.size() >= 14 && description[0] == 0xBC && description[1] == 0xD8) {
        for (int i = 0; i < 4; ++i) description[10 + i] = uint8_t(kGameId >> (24 - 8 * i));
      }
      ServerRequest(Writer()
                        .U16(kACreateOrJoinGm)
                        .U8(1)
                        .U16(uint32_t(description.size()))
                        .Bytes(description)
                        .bytes);
    } else if (id == kRCasinoSessionId) {
      Answer(number, CasinoAnswer(kACasinoSessionId, inner,
                                  Writer().U16(0).U32(0xFFFFFFFF).U16(1).bytes));
    } else if (id == kRSlot) {
      const uint32_t action = n >= 8 ? Read16(p + 6) : 0xFFFF;
      if (action == 0) {
        Answer(number, CasinoAnswer(kASlot, inner, Writer().U16(0).bytes, kSlotSeated));
      } else {
        Answer(number, CasinoAnswer(kASlot, inner, SlotResult()));
      }
    } else if (id == kRSlotJackpot) {
      Answer(number, CasinoAnswer(kASlotJackpot, inner, {}));
    } else if (id == kRLogin) {
      Answer(number, Writer()
                         .U16(kALogin)
                         .U8(1)
                         .U32(0)
                         .U32(kUserId)
                         .U32(kRights)
                         .U64(kContentVersion)
                         .bytes);
      if (Trace()) REXLOG_INFO("GAME orb: login accepted, rights {:X}", kRights);
    }
    // Anything else is only acknowledged.
  }

  std::mutex mutex_;
  rex::net::VirtualReplies* replies_ = nullptr;
  std::map<uint32_t, std::string> file_ids_;
  uint32_t server_requests_ = 0x40000000;
  std::minstd_rand rng_{std::random_device{}()};
};

// Registered at load; answers only while --tdu2_orb_in_process is set.
[[maybe_unused]] const bool registered = [] {
  rex::net::RegisterVirtualHost(
      kOrbAddress, kOrbPort,
      [](const uint8_t* data, size_t size, rex::net::VirtualReplies& replies) {
        if (!REXCVAR_GET(tdu2_orb_in_process) && !CasinoEnabled()) return false;
        static Orb orb;
        orb.Datagram(data, size, replies);
        return true;
      });
  return true;
}();

}  // namespace

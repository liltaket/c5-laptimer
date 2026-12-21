#include "ota_proto.h"

#include <string.h>

namespace ota {
namespace {

void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
void put32(uint8_t* p, uint32_t v) { put16(p, (uint16_t)v), put16(p + 2, (uint16_t)(v >> 16)); }
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
uint32_t get32(const uint8_t* p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }

}  // namespace

const char* name(State s) {
    switch (s) {
    case State::Idle: return "idle";
    case State::Restarting: return "restarting";
    case State::Preparing: return "preparing";
    case State::Ready: return "ready";
    case State::Receiving: return "receiving";
    case State::Verifying: return "verifying";
    case State::Done: return "done";
    case State::Committing: return "committing";
    case State::Failed: return "failed";
    }
    return "unknown";
}

const char* name(Error e) {
    switch (e) {
    case Error::None: return "none";
    case Error::BadManifest: return "bad_manifest";
    case Error::BadSignature: return "bad_signature";
    case Error::Racing: return "racing";
    case Error::Battery: return "battery";
    case Error::OnTrial: return "on_trial";
    case Error::TooBig: return "too_big";
    case Error::WrongFrom: return "wrong_from";
    case Error::FromHash: return "from_hash";
    case Error::Flash: return "flash";
    case Error::Payload: return "payload";
    case Error::Size: return "size";
    case Error::Hash: return "hash";
    case Error::Image: return "image";
    case Error::NotNow: return "not_now";
    case Error::BadModulation: return "bad_modulation";
    case Error::Timeout: return "timeout";
    case Error::Memory: return "memory";
    }
    return "unknown";
}

void encodeInfo(const Info& i, uint8_t (&out)[kInfoBytes]) {
    memset(out, 0, sizeof out);
    out[0] = kVersion;
    out[1] = (uint8_t)i.state;
    out[2] = (uint8_t)i.error;
    out[3] = (uint8_t)((i.updateMode ? 1 : 0) | (i.onTrial ? 2 : 0) | (i.confirmed ? 4 : 0) | ((i.protocol & 0x1F) << 3));
    put32(out + 4, i.done);
    memcpy(out + 8, i.id, kIdBytes);
    memcpy(out + 16, i.version, strnlen(i.version, kInfoVersion));
}

bool decodeInfo(const uint8_t* in, size_t n, Info& out) {
    out = Info();
    if (n < kInfoBytes || in[0] != kVersion || in[1] > (uint8_t)State::Failed || in[2] > (uint8_t)Error::Memory)
        return false;
    out.state = (State)in[1];
    out.error = (Error)in[2];
    out.updateMode = in[3] & 1;
    out.onTrial = in[3] & 2;
    out.confirmed = in[3] & 4;
    uint8_t proto = (uint8_t)(in[3] >> 3);
    out.protocol = proto ? proto : 1;
    out.done = get32(in + 4);
    memcpy(out.id, in + 8, kIdBytes);
    memcpy(out.version, in + 16, kInfoVersion);
    out.version[kInfoVersion] = 0;
    return true;
}

size_t encodeData(const Data& d, uint16_t seq, uint8_t* out, size_t cap) {
    if (d.len > kPieceBytes || (d.len && !d.bytes)) return 0;
    uint8_t body[lorapkt::kMaxBody];
    put16(body, d.net);
    put16(body + 2, d.boot);
    put16(body + 4, d.piece);
    body[6] = d.ackNow ? 1 : 0;
    if (d.len) memcpy(body + kDataHeader, d.bytes, d.len);
    return lorapkt::encode(lorapkt::kTypeOtaData, seq, body, kDataHeader + d.len, out, cap);
}

bool decodeData(const lorapkt::Packet& in, Data& out) {
    if (in.type != lorapkt::kTypeOtaData || in.len <= kDataHeader) return false;
    out.net = get16(in.body);
    out.boot = get16(in.body + 2);
    out.piece = get16(in.body + 4);
    out.ackNow = in.body[6] & 1;
    out.len = (uint8_t)(in.len - kDataHeader);
    out.bytes = in.body + kDataHeader;
    return true;
}

size_t encodeAckReq(uint16_t net, uint16_t boot, uint16_t seq, uint8_t* out, size_t cap) {
    uint8_t body[4];
    put16(body, net);
    put16(body + 2, boot);
    return lorapkt::encode(lorapkt::kTypeOtaAckReq, seq, body, sizeof body, out, cap);
}

bool decodeAckReq(const lorapkt::Packet& in, uint16_t* net, uint16_t* boot) {
    if (in.type != lorapkt::kTypeOtaAckReq || in.len != 4) return false;
    *net = get16(in.body);
    *boot = get16(in.body + 2);
    return true;
}

size_t encodeAck(const Ack& a, uint16_t seq, uint8_t* out, size_t cap) {
    uint8_t body[kAckBody];
    put16(body, a.net);
    put16(body + 2, a.boot);
    put16(body + 4, a.next);
    body[6] = a.room;
    put32(body + 7, a.bits);
    body[11] = (uint8_t)a.state;
    body[12] = (uint8_t)a.error;
    body[13] = a.heard;
    body[14] = a.badCrc;
    return lorapkt::encode(lorapkt::kTypeOtaAck, seq, body, sizeof body, out, cap);
}

bool decodeAck(const lorapkt::Packet& in, Ack& out) {
    if (in.type != lorapkt::kTypeOtaAck || in.len != kAckBody) return false;
    if (in.body[11] > (uint8_t)State::Failed || in.body[12] > (uint8_t)Error::Memory) return false;
    out.net = get16(in.body);
    out.boot = get16(in.body + 2);
    out.next = get16(in.body + 4);
    out.room = in.body[6];
    out.bits = get32(in.body + 7);
    out.state = (State)in.body[11];
    out.error = (Error)in.body[12];
    out.heard = in.body[13];
    out.badCrc = in.body[14];
    return true;
}

bool fastAllowed(const air::Modulation& m) {
    return air::valid(m) && m.sf >= 5 && m.sf <= 8 && (m.bwHz == 812500 || m.bwHz == 1625000);
}

void fastArgs(const air::Modulation& m, uint8_t (&out)[kFastArgs]) {
    out[0] = m.sf;
    put32(out + 1, m.bwHz);
}

bool fastArgs(const uint8_t* args, size_t n, air::Modulation* out) {
    if (n != kFastArgs) return false;
    air::Modulation m = {args[0], get32(args + 1)};
    if (!fastAllowed(m)) return false;
    *out = m;
    return true;
}

}  // namespace ota

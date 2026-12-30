#import <Foundation/Foundation.h>
#import <Network/Network.h>
#import <Security/Security.h>
#import <CommonCrypto/CommonHMAC.h>
#import <CommonCrypto/CommonDigest.h>
#include "Online.h"
#include "Transport.h"
#include <arpa/inet.h>
#include <chrono>
#include <vector>
#include <array>
#include <string>

namespace online {
namespace {
using namespace duel;
using Clock = std::chrono::steady_clock;
dispatch_queue_t network;
nw_listener_t listener;
nw_connection_t directPeer, relay, control;
std::array<uint8_t, 32> key;
std::string mode, identity;
bool stopped = false;
unsigned pending = 0;
Clock::time_point directSeen, acknowledged;
constexpr size_t tagBytes = 16;
struct Wire {
    Packet packet;
    uint8_t tag[tagBytes];
};
static_assert(sizeof(Wire) == 128);
std::string env(const char* k) {
    auto v = getenv(k);
    return v ? v : "";
}
std::string hex(const void* p, size_t n) {
    std::string s;
    constexpr char digits[] = "0123456789abcdef";
    auto bytes = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) {
        s += digits[bytes[i] >> 4];
        s += digits[bytes[i] & 15];
    }
    return s;
}
bool setKey(std::string secret) {
    if (secret.size() < 24 || secret.size() > 80)
        return false;
    auto combined = identity + secret;
    CC_SHA256(combined.data(), CC_LONG(combined.size()), key.data());
    return true;
}
void sign(Wire& wire) {
    uint8_t mac[32];
    CCHmac(kCCHmacAlgSHA256, key.data(), key.size(), &wire.packet, sizeof(Packet), mac);
    memcpy(wire.tag, mac, tagBytes);
}
void writeBytes(nw_connection_t c, const void* bytes, size_t n) {
    if (!c || stopped)
        return;
    auto data = dispatch_data_create(bytes, n, network, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    nw_connection_send(c, data, NW_CONNECTION_DEFAULT_MESSAGE_CONTEXT, true,
                       ^(nw_error_t){
                       });
}
void receive(nw_connection_t conn, bool candidate, bool peer) {
    nw_connection_receive_message(conn, ^(dispatch_data_t data, nw_content_context_t, bool, nw_error_t e) {
        if (stopped)
            return;
        bool valid = false;
        if (!e && data && dispatch_data_get_size(data) == sizeof(Wire)) {
            const void* buf = nullptr;
            size_t n = 0;
            auto mapped = dispatch_data_create_map(data, &buf, &n);
            Wire w;
            memcpy(&w, buf, sizeof(w));
            (void)mapped;
            uint8_t tag[tagBytes];
            memcpy(tag, w.tag, tagBytes);
            sign(w);
            if (timingsafe_bcmp(tag, w.tag, tagBytes) == 0 && (!candidate || !directPeer)) {
                if (candidate)
                    directPeer = conn;
                valid = acceptPacket(w.packet, peer);
                if (valid && peer) {
                    if (directSeen == Clock::time_point{})
                        fprintf(stderr, "[Duel] liaison UDP directe établie\n");
                    directSeen = Clock::now();
                    if (w.packet.flags & DirectEcho)
                        acknowledged = directSeen;
                }
            }
        }
        if (candidate && pending)
            --pending;
        if (e || (candidate && !valid)) {
            if (directPeer == conn)
                directPeer = nil;
            nw_connection_cancel(conn);
            return;
        }
        receive(conn, false, peer);
    });
}
void beginUDP(nw_connection_t c, bool candidate, bool peer) {
    nw_connection_set_queue(c, network);
    nw_connection_start(c);
    receive(c, candidate, peer);
}
#include "Internet.inl"
void beginLAN() {
    auto params =
        nw_parameters_create_secure_udp(NW_PARAMETERS_DISABLE_PROTOCOL, NW_PARAMETERS_DEFAULT_CONFIGURATION);
    auto code = env("MELVINE_INVITE");
    if (mode == "host") {
        if (code.empty()) {
            uint8_t random[16];
            if (SecRandomCopyBytes(kSecRandomDefault, sizeof(random), random))
                return error("Invitation indisponible");
            code = hex(random, sizeof(random));
        }
        if (!setKey(code))
            return error("Code local incorrect");
        listener = nw_listener_create_with_port("39761", params);
        if (!listener)
            return error("Réseau local indisponible");
        nw_listener_set_queue(listener, network);
        nw_listener_set_state_changed_handler(listener, ^(nw_listener_state_t s, nw_error_t) {
            if (s == nw_listener_state_failed)
                error("Port local occupé ou réseau refusé");
        });
        nw_listener_set_new_connection_handler(listener, ^(nw_connection_t c) {
            if (directPeer || pending >= 8) {
                nw_connection_cancel(c);
                return;
            }
            ++pending;
            beginUDP(c, true, true);
        });
        nw_listener_start(listener);
        paired(0, code);
    } else {
        auto sep = code.find('/');
        auto host = code.substr(0, sep);
        in_addr ip{};
        if (sep == std::string::npos || inet_pton(AF_INET, host.c_str(), &ip) != 1 ||
            !setKey(code.substr(sep + 1)))
            return error("Invitation locale invalide");
        directPeer = nw_connection_create(nw_endpoint_create_host(host.c_str(), "39761"), params);
        if (!directPeer)
            return error("Adresse locale indisponible");
        beginUDP(directPeer, false, true);
        paired(1, "");
    }
}
} // namespace
void connectTransport(const std::string& build) {
    identity = build;
    mode = env("MELVINE_MODE");
    network = dispatch_queue_create("local.melvine.duel", DISPATCH_QUEUE_SERIAL);
    dispatch_async(network, ^{
        if (mode == "host" || mode == "join")
            beginLAN();
        else
            beginInternet();
    });
}
void sendPacket(Packet p) {
    dispatch_async(network, ^{
        if (stopped)
            return;
        Wire wire{p, {}};
        if (Clock::now() - directSeen < std::chrono::milliseconds(125))
            wire.packet.flags |= DirectEcho;
        sign(wire);
        sendInternet(wire);
    });
}
void disconnectTransport() {
    if (!network)
        return;
    dispatch_sync(network, ^{
        stopped = true;
        if (keepAlive)
            dispatch_source_cancel(keepAlive);
        if (listener)
            nw_listener_cancel(listener);
        if (directPeer)
            nw_connection_cancel(directPeer);
        if (relay)
            nw_connection_cancel(relay);
        if (control)
            nw_connection_cancel(control);
    });
}
} // namespace online

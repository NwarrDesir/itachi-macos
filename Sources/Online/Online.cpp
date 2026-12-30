#include <unistd.h>
#include "Online.h"
#include "Session.h"
#include "Transport.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <cstdlib>
#include <cstdio>
#include <filesystem>

extern bool (*g_hlPadPortHook)(int, uint16_t*, uint8_t*, uint8_t*, uint8_t*, uint8_t*);
static void (*hl_spu2_mute)(bool) = nullptr;
uint64_t readLocalPad();
namespace online {
using namespace duel;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace {
std::mutex gate;
std::condition_variable changed;
std::string reason, invite, buildID, opponent;
Timeline inputs;
Pad current[2];
int side = -1;
bool active = false, connected = false, entering = false, remoteReady = false, closing = false;
bool test = false;
uint32_t seq = 0, echo = 0, best = 1000, loading = 0;
Clock::time_point sent[256], heard, lastSend;
unsigned proposed = 0, peerDelay = 0;
bool internet = false;
uint32_t lastProgress = 0;
Clock::time_point advanced;
uint64_t state = 14695981039346656037ull;
unsigned calls = 0, humanMask = 0, activeMask = 0, compared = 0;
std::atomic<uint64_t> pads[2]{};
std::thread pulse;
std::string folder;
void mix(uint32_t value) { state = (state ^ value) * 1099511628211ull; }
uint32_t word(const uint8_t* ram, uint32_t offset) {
    uint32_t v;
    std::memcpy(&v, ram + offset, sizeof(v));
    return v;
}
void fail(std::string text) {
    if (reason.empty()) {
        reason = std::move(text);
        fprintf(stderr, "[Duel] %s\n", reason.c_str());
    }
    changed.notify_all();
}
void send(uint8_t flags = 0) {
    if (side < 0)
        return;
    Packet p;
    p.side = side;
    p.number = ++seq;
    p.echo = echo;
    p.delay = proposed;
    p.flags = flags | (entering ? Ready : 0);
    if (auto name = getenv("MELVINE_NAME"))
        std::snprintf(p.name, sizeof p.name, "%.15s", name);
    if (inputs.lag)
        inputs.fill(p);
    lastSend = sent[seq % 256] = Clock::now();
    sendPacket(p);
}
bool provide(int port, uint16_t* buttons, uint8_t* lx, uint8_t* ly, uint8_t* rx, uint8_t* ry) {
    if (unsigned(port) > 1)
        return false;
    auto packed = pads[port].load();
    Pad pad;
    std::memcpy(&pad, &packed, sizeof(pad));
    *buttons = pad.buttons;
    *lx = pad.lx;
    *ly = pad.ly;
    *rx = pad.rx;
    *ry = pad.ry;
    return true;
}
void publish() {
    for (int i = 0; i < 2; ++i) {
        uint64_t packed = 0;
        std::memcpy(&packed, &current[i], sizeof(Pad));
        pads[i] = packed;
    }
}
Pad sample(uint32_t n) {
    if (test) {
        Pad pad;
        if (!calls) {
            if ((n + side * 10) % 78 >= 28 && (n + side * 10) % 78 < 34)
                pad.buttons = 1 << 14;
        } else {
            if (n % 100 < 28)
                pad.buttons = side == 1 ? 128 : 32;
            if ((n + side * 12) % 40 < 7)
                pad.buttons |= side == 1 ? (1 << 13) : (1 << 14);
        }
        return pad;
    }
    auto bits = readLocalPad();
    return {uint16_t(~(bits >> 16)), uint8_t(bits >> 48), uint8_t(bits >> 56), uint8_t(bits >> 32),
            uint8_t(bits >> 40)};
}
} // namespace
bool enabled() { return active; }
void prepare(const std::string& build) {
    if (!getenv("MELVINE_MODE"))
        return;
    active = true;
    test = getenv("MELVINE_TEST_DUEL");
    buildID = build;
    auto mode = std::string(getenv("MELVINE_MODE"));
    internet = mode != "host" && mode != "join";
    char pattern[] = "/tmp/melvine-duel.XXXXXX";
    if (!mkdtemp(pattern))
        throw std::runtime_error("Stockage du duel indisponible");
    folder = pattern;
    setenv("HL_MC_ROOT", (folder + "/mc0").c_str(), 1);
    setenv("MELVINE_WORK_DIR", folder.c_str(), 1);
    setenv("HL_FIXED_CLOCK", "1767268800", 1);
    setenv("TZ", "UTC0", 1);
    tzset();
    setenv("HL_IOP_THREAD", "0", 1);
    setenv("HL_ONLINE_DETERMINISTIC", "1", 1);
    setenv("HL_SKIP_INTRO", "0", 1);
    setenv("HL_FAST_UNTIL", std::to_string(entry).c_str(), 1);
    for (auto key : {"HL_PADROUTE", "HL_CD_IMAGE", "HL_IOP_BATCH", "HL_VUWORKER", "MELVINE_ORIGINAL",
                     "MELVINE_GS", "MELVINE_VERIFY_METAL", "MELVINE_TIMING_STOP"})
        unsetenv(key);
    publish();
    g_hlPadPortHook = provide;
}
void start(void (*mute)(bool)) {
    hl_spu2_mute = mute;
    if (!active)
        return;
    if (hl_spu2_mute)
        hl_spu2_mute(true);
    connectTransport(buildID);
    pulse = std::thread([] {
        std::unique_lock lock(gate);
        while (!closing && reason.empty()) {
            auto now = Clock::now();
            if (connected && now - heard > 10s) {
                fail("Connexion interrompue");
                break;
            }
            if (entering && inputs.done != lastProgress) {
                lastProgress = inputs.done;
                advanced = now;
            }
            if (entering && !remoteReady && now - advanced > 120s) {
                fail("Adversaire toujours en chargement");
                break;
            }
            if (inputs.lag && now - advanced > 12s) {
                fail("Le duel ne progresse plus");
                break;
            }
            if (side >= 0 && now - lastSend >= (entering ? 32ms : 160ms))
                send(entering ? 0 : Probe);
            changed.wait_for(lock, 16ms);
        }
    });
}
void paired(int seat, std::string code) {
    std::lock_guard lock(gate);
    side = seat;
    invite = std::move(code);
    changed.notify_all();
    if (test && !invite.empty() && getenv("MELVINE_TEST_OUTPUT")) {
        auto path = std::filesystem::path(getenv("MELVINE_TEST_OUTPUT")) / "invitation";
        if (auto file = fopen(path.c_str(), "wx")) {
            fputs(invite.c_str(), file);
            fclose(file);
        }
    }
}
void error(std::string text) {
    std::lock_guard lock(gate);
    if (!closing)
        fail(std::move(text));
}
bool acceptPacket(const Packet& p, bool direct) {
    std::lock_guard lock(gate);
    if (closing || side < 0 || p.side != 1 - side)
        return false;
    if (p.protocol != version) {
        fail("Versions incompatibles");
        return false;
    }
    if (p.flags & Leave) {
        fail("Adversaire déconnecté");
        return false;
    }
    if (p.number > echo) {
        echo = p.number;
        heard = Clock::now();
        if (p.echo && p.echo <= seq && seq - p.echo < 256) {
            auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(heard - sent[p.echo % 256]).count();
            best = std::min(best, unsigned(elapsed));
        }
    }
    if (!connected) {
        connected = true;
        opponent.assign(p.name, strnlen(p.name, sizeof p.name));
        if (opponent.empty() ||
            opponent.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") !=
                std::string::npos)
            opponent = "Adversaire";
        fprintf(stderr, "[Duel] J%d connecté (%s)\n", side + 1, direct ? "direct" : "relais");
        send();
    } else if ((p.flags & Probe) && !entering)
        send();
    if (p.flags & Ready && p.delay > 0 && p.delay <= maxDelay) {
        remoteReady = true;
        if (peerDelay && peerDelay != p.delay)
            fail("Délai incompatible");
        peerDelay = p.delay;
        if (inputs.lag && p.first)
            inputs.take(p);
    }
    changed.notify_all();
    return true;
}
void fighter(const uint8_t* ram, uint32_t f, uint64_t tick) {
    if (!active || f < 0x100000 || f > 0x2000000 - 0xc00)
        return;
    ++calls;
    const auto kind = word(ram, f + 0x60) & 511;
    for (auto k : {0x30, 0x34, 0x38, 0x68, 0x6c, 0x70, 0x338})
        mix(word(ram, f + k));
    mix(kind);
    mix(word(ram, f + 0x18e) & 65535);
    mix(uint32_t(tick));
    if ((kind >> 5) == 0) {
        auto controller = word(ram, f + 0x24), gfx = word(ram, 0x617afc);
        if (controller >= 0x100000 && controller < 0x2000000 - 0x68) {
            auto pad = word(ram, controller + 0x64);
            for (unsigned i = 0; i < 2; ++i)
                if (pad == gfx + 0x1c + i * 0x78) {
                    humanMask |= 1u << i;
                    if (current[i].buttons && (word(ram, f + 0x18e) & 65535))
                        activeMask |= 1u << i;
                }
        }
    }
    if (test && (calls <= 4 || calls % 100 == 0))
        fprintf(stderr, "[Duel] t=%llu appels=%u kind=%x humains=%u action=%u état=%016llx\n", tick, calls,
                kind, humanMask, word(ram, f + 0x18e) & 65535, state);
}
bool field(uint8_t* ram, uint64_t tick) {
    if (!active)
        return true;
    std::unique_lock lock(gate);
    auto wait = [&](auto predicate) {
        while (!closing && reason.empty() && !inputs.failed && !predicate())
            changed.wait_for(lock, 50ms);
        if (inputs.failed)
            fail("États de combat différents");
        if (!reason.empty() && !test)
            changed.wait(lock, [] { return closing; });
        return !closing && reason.empty();
    };
    // The intro has fixed inputs. Only the first playable frame needs a peer.
    if (!session::worker() || tick >= entry) {
        if (!wait([] { return connected; }))
            return false;
    } else if (closing || !reason.empty())
        return false;
    loading = unsigned(tick);
    if (test && tick == 80 && getenv("MELVINE_TEST_SESSION"))
        return false;
    if (tick < entry) {
        current[0] = route(tick, 0);
        current[1] = route(tick, 1);
        publish();
        return true;
    }
    uint32_t n = uint32_t(tick - entry + 1);
    if (!entering) {
        entering = true;
        advanced = Clock::now();
        proposed = std::clamp(1u + (best + 9u) / 40u, internet ? 2u : 1u, maxDelay);
        send();
        if (!wait([] { return remoteReady; }))
            return false;
        // A slow load used to eat the first 12 s input timeout.
        advanced = Clock::now();
        inputs.start(std::max(proposed, peerDelay));
        fprintf(stderr, "[Duel] démarrage t=%llu délai=%u mode=%u\n", tick, inputs.lag, word(ram, 0x6c6d04));
        if (hl_spu2_mute)
            hl_spu2_mute(false);
    }
    if (n % 25 == 1) {
        mix(word(ram, 0x6c6d04));
        mix(word(ram, 0x60ff48));
        mix(calls);
        for (unsigned i = 0; i < 624; ++i)
            mix(word(ram, 0x627d40 + 8 * i));
    }
    inputs.push(n, sample(n), state);
    send();
    if (!wait([&] { return inputs.ready() && (!test || n != 1801 || inputs.verified == n); }))
        return false;
    compared = inputs.verified / 25 + 1;
    inputs.pop(side, current);
    publish();
    for (auto pad : current) {
        mix(pad.buttons);
        mix(pad.lx | pad.ly << 8 | pad.rx << 16 | uint32_t(pad.ry) << 24);
    }
    if (test && (n % 100 == 1 || n == 1801))
        fprintf(stderr, "[Duel] champ=%u t=%llu tests=%u appels=%u humains=%u actifs=%u état=%016llx\n", n,
                tick, compared, calls, humanMask, activeMask, state);
    if (test && n == 1801) {
        send();
        changed.wait_for(lock, 150ms, [] { return closing; });
        return false;
    }
    return true;
}
std::string status() {
    std::lock_guard lock(gate);
    if (!reason.empty())
        return reason;
    if (connected)
        return opponent;
    if (side == 0 || !invite.empty())
        return "En attente du joueur 2";
    return "Connexion en cours…";
}
std::string invitation() {
    std::lock_guard lock(gate);
    return invite;
}
int progress() {
    std::lock_guard lock(gate);
    return !connected ? 0 : inputs.done ? 100 : int(loading * 99 / entry);
}
bool failed() {
    std::lock_guard lock(gate);
    return !reason.empty();
}
void cancel() {
    std::lock_guard lock(gate);
    closing = true;
    changed.notify_all();
}
void stop() {
    if (!active) {
        session::stop();
        return;
    }
    if (session::worker())
        session::pump();
    {
        std::lock_guard lock(gate);
        if (!test)
            send(Leave);
        closing = true;
        changed.notify_all();
    }
    if (pulse.joinable())
        pulse.join();
    disconnectTransport();
    std::error_code ec;
    if (test && getenv("MELVINE_TEST_OUTPUT"))
        for (auto& file : std::filesystem::directory_iterator(folder, ec))
            if (file.path().extension() == ".ppm")
                std::filesystem::copy_file(
                    file.path(),
                    std::filesystem::path(getenv("MELVINE_TEST_OUTPUT")) / file.path().filename(), ec);
    std::filesystem::current_path("/", ec);
    std::filesystem::remove_all(folder, ec);
}
} // namespace online

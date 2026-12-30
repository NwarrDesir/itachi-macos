#include <unistd.h>
#include "ps2_runtime.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/gs_backend.h"
std::unique_ptr<GSRasterBackend> makeMetalBackend();
#include "ps2_host_backend.h"
#include "runtime/hl_image.h"

#include <mach-o/dyld.h>
#include <cstdlib>
#include <chrono>
#include <array>
#include <fstream>
#include "../Online/Online.h"
#include "../Online/Session.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
void hl_spu2_install();
void hl_spu2_mute(bool);
void installModeSelect(PS2Runtime*);
void updateProjection(PS2Runtime*, uint64_t);
namespace hl_game {
std::atomic<uint32_t> g_vsync{0};
}

namespace {
decltype(g_hlVsyncHook) previousVsync;
void onVsync(PS2Runtime* runtime, uint64_t tick) {
    session::waitWhilePlaying();
    hl_game::g_vsync.store(static_cast<uint32_t>(tick), std::memory_order_relaxed);
    if (online::enabled() && !online::field(runtime->memory().getRDRAM(), tick)) {
        runtime->requestStop();
        return;
    }
    static const unsigned from = std::getenv("MELVINE_TIMING_FROM")
                                     ? unsigned(std::strtoul(std::getenv("MELVINE_TIMING_FROM"), nullptr, 10))
                                     : 0;
    if (from && tick >= from && tick <= from + 1500) {
        static std::array<int64_t, 1501> times;
        times[tick - from] = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
        if (tick == from + 1500) {
            if (auto* file = std::fopen("fields.ns", "wb")) {
                std::fwrite(times.data(), sizeof(times), 1, file);
                std::fclose(file);
            }
        }
    }
    // The last drawable can still be queued when the timer stops.
    if (from && tick == from + 1508 && std::getenv("MELVINE_TIMING_STOP"))
        runtime->requestStop();
    if (tick == 1)
        installModeSelect(runtime);
    updateProjection(runtime, tick);
    if (previousVsync)
        previousVsync(runtime, tick);
}

fs::path resources() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0)
        throw std::runtime_error("Chemin de l’exécutable introuvable");
    return fs::canonical(path.c_str()).parent_path().parent_path() / "Resources";
}

void configureStorage(const fs::path& data) {
    const char* home = std::getenv("HOME");
    if (!home)
        throw std::runtime_error("Dossier utilisateur introuvable");
    const auto support = fs::path(home) / "Library/Application Support/Melvine";
    const auto card = std::getenv("HL_MC_ROOT") ? fs::absolute(std::getenv("HL_MC_ROOT")) : support / "mc0";
    const auto disc =
        std::getenv("HL_CD_IMAGE") ? fs::absolute(std::getenv("HL_CD_IMAGE")) : data / "melvine.iso";
    if (!fs::is_regular_file(disc))
        throw std::runtime_error("Image disque absente : " + disc.string());
    fs::create_directories(card);
    if (setenv("HL_CD_IMAGE", disc.c_str(), 1) || setenv("HL_MC_ROOT", card.c_str(), 1))
        throw std::runtime_error("Configuration du disque ou de la carte mémoire impossible");
    if (const char* work = std::getenv("MELVINE_WORK_DIR"))
        fs::current_path(work);
    else {
        fs::create_directories(support);
        fs::current_path(support);
    }
}
} // namespace

int main() try {
    const auto data = resources();
    if (std::getenv("MELVINE_MODE")) {
        std::string version;
        std::ifstream(data / "Duel.version") >> version;
        if (version.size() != 64)
            throw std::runtime_error("Version de duel absente");
        session::attach();
        online::prepare(version);
    }
    configureStorage(data);
    auto runtime = std::make_unique<PS2Runtime>();
    if (!runtime->initialize("Melvine"))
        throw std::runtime_error("Initialisation de la fenêtre impossible");
    previousVsync = g_hlVsyncHook;
    g_hlVsyncHook = onVsync;
    hl_spu2_install();
    if (!runtime->loadELF((data / "SLES_556.05").string()) || !hlImageActive())
        throw std::runtime_error("Échec du chargement du programme ou du disque");
    const char* backend = std::getenv("MELVINE_GS");
    if (!backend || std::string_view(backend) == "metal")
        runtime->gs().setRasterBackend(makeMetalBackend());
    else if (std::string_view(backend) != "cpu")
        throw std::runtime_error("MELVINE_GS doit valoir metal ou cpu");
    online::start(hl_spu2_mute);
    runtime->run();
    online::stop();
    runtime.reset();
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Melvine: " << error.what() << std::endl;
    return 1;
}

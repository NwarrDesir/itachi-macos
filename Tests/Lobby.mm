#import <AppKit/AppKit.h>
#include "../Sources/Online/Online.h"
#include "../Sources/Online/Board.h"
#include <vector>
#include <cstdio>

#undef NDEBUG
#include <cassert>
#ifdef ITACHI_STANDALONE
// Normally supplied by the IOP runtime.
bool (*g_hlPadPortHook)(int, uint16_t*, uint8_t*, uint8_t*, uint8_t*, uint8_t*) = nullptr;
#endif
using M = online::Menu;
static void checkNavigation() {
    M menu;
    menu.open();
    assert(menu.input(0x4000, 0x4000) == M::Move);
    for (int i = 0; i < 11; i++)
        assert(menu.input(0, 0x4000) == M::Stay);
    assert(menu.row == 1 && menu.input(0, 0x4000) == M::Move);
    assert(menu.row == 2);
    menu.input(0, 0);
    menu.input(0x40, 0);
    assert(menu.stage == M::Name);
    menu.append("xy");
    assert(menu.input(0x40, 0) == M::Reject);
    menu.append("z<*#_");
    assert(menu.draft == "xyz_");
    menu.erase();
    menu.input(0x40, 0);
    assert(menu.name == "xyz" && menu.stage == M::Code);
    menu.append("1234");
    assert(menu.input(0x40, 0) == M::Reject);
    menu.append("abcdef");
    menu.input(0x40, 0);
    assert(menu.invite == "1234ABCDEF" && menu.stage == M::Confirm);
    assert(menu.input(0x10, 0) == M::Back && menu.stage == M::Code);
    assert(menu.input(0x10, 0) == M::Back && menu.stage == M::Modes);
    assert(menu.input(0x10, 0) == M::Exit && menu.stage == M::Closed);
    for (int i = 0; i < 5; ++i) {
        menu.open();
        for (int j = 0; j < i; ++j)
            menu.input(0x4000, 0);
        menu.input(0x40, 0);
        assert(menu.invite.empty());
        if (i == 2 || i == 4) {
            assert(menu.stage == M::Code);
            if (i == 4) {
                menu.append("192.0.2.1/");
                assert(menu.input(0x40, 0) == M::Reject);
                menu.append("1234567890ABCDEF1234567890ABCDEF");
            } else
                menu.append("0123456789");
            menu.input(0x40, 0);
        }
        assert(menu.stage == M::Confirm && menu.row == i);
        menu.input(0x40, 0);
        assert(menu.stage == M::Launch);
        auto waiting = menu.lines();
        assert(waiting[3].find(i == 0 ? "Recherche" : "Connexion") != std::string::npos);
        if (i == 1 || i == 3) {
            menu.ticket = i == 1 ? "1234ABCDEF" : "192.0.2.11/0123456789abcdef0123456789abcdef";
            assert(menu.lines()[3].find(menu.ticket.substr(0, 24)) != std::string::npos);
            assert(menu.input(0x40, 0) == M::Copy);
            menu.copied = true;
            assert(menu.lines()[5].starts_with("Invitation copi"));
        }
        menu.opponent = "Rin";
        menu.progress = 55;
        assert(menu.lines()[2].find("Rin") != std::string::npos);
        assert(menu.lines()[5] == "55 %");
        assert(menu.input(0x40, 0) == M::Stay);
        assert(menu.input(0x10, 0) == M::Cancel && menu.stage == M::Modes);
        assert(menu.name == "xyz" && menu.row == i);
        menu.stage = M::Quit;
        assert(menu.input(0x10, 0) == M::Resume);
        menu.stage = M::Quit;
        assert(menu.input(0x40, 0) == M::Cancel);
        menu.stage = M::Notice;
        menu.problem = "Salon introuvable";
        assert(menu.lines()[2].find(menu.problem) != std::string::npos);
        assert(menu.input(0x40, 0) == M::Back && menu.stage == M::Modes);
    }
    menu.open();
    menu.input(0x1000, 0);
    menu.input(0x40, 0);
    menu.erase();
    menu.input(0x10, 0);
    assert(menu.stage == M::Modes && menu.name == "xyz");
}
int main() {
    @autoreleasepool {
        checkNavigation();
        std::vector<uint8_t> sheet(256 * 512, 255);
        assert(!board::paint(sheet.data()));
        std::fill_n(sheet.data() + 320 * 256, 48 * 256, 0);
        assert(board::paint(sheet.data()));
        auto first = sheet;
        assert(board::paint(sheet.data()) && sheet == first);
        // The last letter used to lose its outline at the edge of the scaled context.
        for (int y = 320; y < 368; ++y) {
            auto row = sheet.data() + y * 256;
            auto last = std::find_if(row + 195, row + 256, [](uint8_t i) { return i > 45; });
            if (last == row + 256)
                continue;
            int edge = 255;
            while (!row[edge])
                --edge;
            assert(edge < 245 && row[edge] <= 28);
        }
        for (int i = 0; i < sheet.size(); ++i)
            assert((sheet[i] != 255) == (i >= 320 * 256 && i < 368 * 256));
        online::toggle();
        assert(!online::visible());
        online::openMenu();
        assert(online::menuInput(0x4000, 0x4000) == M::Move);
        assert(online::menuLines()[2].find("color") != std::string::npos);
        assert(online::menuInput(0x10, 0) == M::Exit);
        puts("Menu OK — texture, navigation, pseudo, invitations et cinq parcours de connexion.");
    }
}

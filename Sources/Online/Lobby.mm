#import <AppKit/AppKit.h>
#import <GameController/GameController.h>
#include "Online.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <algorithm>
#include <mutex>
#include "Session.h"
uint64_t readLocalPad();

namespace {
std::mutex menuLock;
online::Menu menu;
unsigned keyPress = 0;
bool changedName = false, copyRequested = false, stopRequested = false, resumeRequested = false;
double copiedUntil = 0;
std::string prefix;
NSString* address() {
    struct ifaddrs* list = nullptr;
    NSString* v = @"127.0.0.1";
    if (getifaddrs(&list) == 0) {
        for (auto it = list; it; it = it->ifa_next) {
            if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || strncmp(it->ifa_name, "en", 2))
                continue;
            auto in = (sockaddr_in*)it->ifa_addr;
            if ((ntohl(in->sin_addr.s_addr) >> 16) == 0xa9fe)
                continue;
            char buf[INET_ADDRSTRLEN];
            if (inet_ntop(AF_INET, &in->sin_addr, buf, sizeof buf)) {
                v = @(buf);
                break;
            }
        }
        freeifaddrs(list);
    }
    return v;
}
// The dialogue parser treats angle brackets as commands.
std::string gameText(const std::string& text) {
    auto message = [NSString stringWithUTF8String:text.c_str()];
    auto bytes = [message dataUsingEncoding:NSISOLatin1StringEncoding allowLossyConversion:YES];
    if (!bytes.length)
        return "Connexion interrompue.";
    std::string out((const char*)bytes.bytes, std::min<NSUInteger>(bytes.length, 56));
    for (auto& c : out)
        if (c == '<' || c == '>' || (unsigned char)c < 32)
            c = ' ';
    return out;
}
void quitMenu() {
    if (!session::playing())
        return;
    keyPress = 0;
    menu.stage = online::Menu::Quit;
    session::play(false);
}
} // namespace
namespace online {
void openMenu() {
    std::lock_guard guard(menuLock);
    keyPress = 0;
    menu.open();
}
Menu::Lines menuLines() {
    std::lock_guard guard(menuLock);
    ++menu.animation;
    return menu.lines();
}
Menu::Action menuInput(unsigned pressed, unsigned down) {
    std::lock_guard guard(menuLock);
    auto before = menu.stage;
    auto result = menu.input(pressed | keyPress, down);
    keyPress = 0;
    if (before == Menu::Name && result == Menu::Accept)
        changedName = true;
    if (result == Menu::Cancel)
        stopRequested = true;
    if (result == Menu::Copy)
        copyRequested = true;
    if (result == Menu::Resume)
        resumeRequested = true;
    return result;
}
void mount() {
    if (enabled())
        return;
    auto saved = [NSUserDefaults.standardUserDefaults stringForKey:@"DuelNickname"];
    if (saved.length) {
        menu.stage = Menu::Name;
        menu.append(saved.UTF8String);
        if (menu.draft.size() >= 3)
            menu.name = menu.draft;
        menu.stage = Menu::Closed;
    }
}
bool visible() { return session::playing(); }
void toggle() {
    std::lock_guard guard(menuLock);
    quitMenu();
}
bool key(NSEvent* e) {
    if (enabled())
        return false;
    bool cmd = e.modifierFlags & NSEventModifierFlagCommand;
    std::lock_guard guard(menuLock);
    if (session::playing()) {
        if (e.keyCode != 100)
            return false;
        if (!e.isARepeat)
            quitMenu();
        return true;
    }
    if (menu.stage == Menu::Closed)
        return false;
    if (e.keyCode == 36 || e.keyCode == 76 || e.keyCode == 53 ||
        (cmd && e.keyCode == 8 && menu.stage == Menu::Launch)) {
        if (!e.isARepeat)
            keyPress |= e.keyCode == 53 ? 0x10 : 0x40;
        return true;
    }
    if (!menu.editing())
        return false;
    if (e.keyCode == 51)
        menu.erase();
    else {
        NSString* text = cmd && e.keyCode == 9
                             ? [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString]
                         : cmd ? nil
                               : e.characters;
        if (text.length)
            menu.append(text.UTF8String);
    }
    return true;
}
bool update() {
    if (enabled())
        return !failed();
    std::lock_guard guard(menuLock);
    if (changedName) {
        [NSUserDefaults.standardUserDefaults setObject:@(menu.name.c_str()) forKey:@"DuelNickname"];
        changedName = false;
    }
    if (stopRequested) {
        session::stop();
        stopRequested = copyRequested = resumeRequested = false;
    }
    if (menu.stage != Menu::Launch && menu.stage != Menu::Quit)
        return true;
    if (!session::running()) {
        copiedUntil = 0;
        prefix = menu.row == 3 ? std::string(address().UTF8String) + "/" : "";
        if (!session::launch(Menu::modes[menu.row], menu.name, menu.invite)) {
            menu.stage = Menu::Notice;
            menu.problem = "Connexion impossible.";
            return true;
        }
    }
    static bool held = false;
    auto pad = GCController.controllers.firstObject.extendedGamepad;
    bool both = pad.buttonMenu.pressed && pad.buttonOptions.pressed;
    if (both && !held)
        quitMenu();
    held = both;
    auto status = session::poll(session::playing() ? readLocalPad() : 0x80808080ffff7300ull);
    if (!status.error.empty()) {
        menu.stage = Menu::Notice;
        menu.problem = gameText(status.error);
        session::stop();
        copyRequested = resumeRequested = false;
        return true;
    }
    menu.opponent = status.opponent;
    menu.progress = status.progress;
    if (!status.invitation.empty() && menu.ticket.empty() &&
        status.invitation.find_first_not_of("0123456789ABCDEFabcdef") == std::string::npos &&
        status.invitation.size() == (menu.row == 3 ? 32 : 10))
        menu.ticket = prefix + status.invitation;
    auto now = NSProcessInfo.processInfo.systemUptime;
    if (copyRequested && !menu.ticket.empty() && menu.opponent.empty()) {
        auto pasteboard = NSPasteboard.generalPasteboard;
        [pasteboard clearContents];
        if ([pasteboard setString:@(menu.ticket.c_str()) forType:NSPasteboardTypeString])
            copiedUntil = now + 2;
    }
    copyRequested = false;
    menu.copied = now < copiedUntil;
    if (menu.stage == Menu::Launch && (resumeRequested || menu.progress >= 100))
        session::play(true);
    resumeRequested = false;
    return true;
}
} // namespace online

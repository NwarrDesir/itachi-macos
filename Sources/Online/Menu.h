#pragma once
#include <arpa/inet.h>
#include <array>
#include <string>
#include <string_view>

namespace online {
struct Menu {
    enum Stage { Closed, Modes, Name, Code, Confirm, Launch, Quit, Notice } stage = Closed;
    enum Action { Stay, Move, Accept, Back, Reject, Exit, Cancel, Copy, Resume };
    static constexpr int edit = 5;
    static constexpr const char* modes[] = {"quick", "create", "code", "host", "join"};
    static constexpr const char* labels[] = {"Combat rapide",
                                             "Cr\xe9"
                                             "er un salon",
                                             "Rejoindre un salon",
                                             "Cr\xe9"
                                             "er en local",
                                             "Rejoindre en local",
                                             "Changer de pseudo"};
    int row = 0;
    unsigned held = 0;
    std::string name, draft, invite;
    bool invalid = false, copied = false;
    std::string ticket, opponent, problem;
    unsigned progress = 0, animation = 0;
    void open() {
        row = 0;
        held = 0;
        stage = Modes;
        invalid = false;
        invite.clear();
    }
    bool editing() const { return stage == Name || stage == Code; }
    void append(std::string_view input) {
        if (!editing())
            return;
        auto& value = stage == Name ? draft : invite;
        std::string_view allowed = stage == Name
                                       ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_"
                                   : row == 2 ? "0123456789abcdefABCDEF"
                                              : "0123456789abcdefABCDEF./";
        for (char c : input) {
            if (value.size() >= (stage == Name ? 15 : row == 2 ? 10 : 48))
                break;
            if (allowed.find(c) == allowed.npos)
                continue;
            if (stage == Code && c >= 'a' && c <= 'f' && row == 2)
                c -= 32;
            if (stage == Code && c >= 'A' && c <= 'F' && row == 4)
                c += 32;
            value += c;
        }
        invalid = false;
    }
    void erase() {
        auto& value = stage == Name ? draft : invite;
        if (editing() && !value.empty())
            value.pop_back();
        invalid = false;
    }
    bool validInvitation() const {
        if (row == 2)
            return invite.size() == 10;
        auto pos = invite.find('/');
        in_addr ip{};
        return pos != invite.npos && inet_pton(AF_INET, invite.substr(0, pos).c_str(), &ip) == 1 &&
               invite.size() == pos + 33 &&
               invite.find_first_not_of("0123456789abcdef", pos + 1) == invite.npos;
    }
    Action input(unsigned pressed, unsigned down) {
        if (stage == Closed)
            return Stay;
        if (stage == Quit) {
            if (pressed & 0x10) {
                stage = Launch;
                return Resume;
            }
            if (pressed & 0x40) {
                stage = Modes;
                return Cancel;
            }
            return Stay;
        }
        if (stage == Notice) {
            if (pressed & 0x50) {
                stage = Modes;
                return Back;
            }
            return Stay;
        }
        if (stage == Launch) {
            if (pressed & 0x10) {
                stage = Modes;
                return Cancel;
            }
            if ((pressed & 0x40) && !ticket.empty() && opponent.empty())
                return Copy;
            return Stay;
        }
        if (pressed & 0x10) {
            invalid = false;
            if (stage == Modes) {
                stage = Closed;
                return Exit;
            }
            stage = stage == Confirm && (row == 2 || row == 4) ? Code : Modes;
            return Back;
        }
        if (!(pressed & 0x40)) {
            auto direction = (down | pressed) & 0x5000;
            if (!direction || stage != Modes) {
                held = 0;
                return Stay;
            }
            // The pad reports a held direction every tick. Delay the first repeat.
            if (pressed & 0x5000)
                held = 0;
            ++held;
            if (held != 1 && (held < 13 || (held - 13) % 4))
                return Stay;
            row = (row + ((direction & 0x1000) ? 5 : 1)) % 6;
            return Move;
        }
        switch (stage) {
        case Modes:
            invite.clear();
            if (row == edit || name.empty()) {
                draft = name;
                stage = Name;
                break;
            }
            stage = (row == 2 || row == 4) ? Code : Confirm;
            break;
        case Name:
            if (draft.size() < 3) {
                invalid = true;
                return Reject;
            }
            name = draft;
            stage = row == edit ? Modes : (row == 2 || row == 4) ? Code : Confirm;
            break;
        case Code:
            if (!validInvitation()) {
                invalid = true;
                return Reject;
            }
            stage = Confirm;
            break;
        case Confirm:
            ticket.clear();
            opponent.clear();
            problem.clear();
            copied = false;
            animation = progress = 0;
            stage = Launch;
            break;
        default:
            return Stay;
        }
        invalid = false;
        return Accept;
    }
    using Lines = std::array<std::string, 7>;
    Lines lines() const {
        Lines out{};
        out[0] = "<color603010>Jouer en ligne<BLACK>";
        if (stage == Modes) {
            if (!name.empty())
                out[0] += "  " + (name.size() > 11 ? name.substr(0, 10) + "..." : name);
            for (int i = 0; i < 6; ++i) {
                out[i + 1] = i == row ? "<color0808AE>- " : "  ";
                out[i + 1] += labels[i];
                if (i == row)
                    out[i + 1] += "<BLACK>";
            }
        } else if (stage == Name) {
            out[1] = "Choisis ton pseudo au clavier.";
            out[3] = "<color0808AE>" + draft + "-<BLACK>";
            out[5] = invalid ? "<color0808AE>Entre 3 \xe0 15 caract\xe8res.<BLACK>"
                             : "3 \xe0 15 lettres ou chiffres";
            out[6] = "Valide avec Entr\xe9"
                     "e.";
        } else if (stage == Code) {
            out[1] = row == 2 ? "Code du salon" : "Invitation locale";
            out[2] = "Colle le code avec Cmd + V.";
            out[3] = invite.substr(0, 24) + (invite.size() <= 24 ? "-" : "");
            if (invite.size() > 24)
                out[4] = invite.substr(24) + "-";
            out[6] = invalid ? "<color0808AE>Invitation incorrecte.<BLACK>"
                             : "Valide avec Entr\xe9"
                               "e.";
        } else if (stage == Confirm) {
            out[1] = std::string("<color0808AE>") + labels[row] + "<BLACK>";
            out[2] = "Pseudo   " + name;
            if (row == 1 || row == 2) {
                out[3] = "En connexion directe, ton";
                out[4] = "adversaire verra ton IP.";
            }
            out[6] = row == 0               ? "Chercher un adversaire ?"
                     : row == 1 || row == 3 ? "Ouvrir le salon ?"
                                            : "Rejoindre le salon ?";
        } else if (stage == Launch) {
            const std::string dots(1 + (animation / 12) % 3, '.');
            out[1] = labels[row];
            if (!opponent.empty()) {
                out[2] = "Adversaire   <color0808AE>" + opponent + "<BLACK>";
                out[4] =
                    progress >= 99 ? "En attente de l'adversaire" + dots : "Pr\xe9paration du combat" + dots;
                if (progress && progress < 99)
                    out[5] = std::to_string(progress) + " %";
            } else if (!ticket.empty()) {
                out[2] = row == 3 ? "Invitation locale" : "Code du salon";
                out[3] = "<color0808AE>" + ticket.substr(0, 24) + "<BLACK>";
                if (ticket.size() > 24)
                    out[4] = "<color0808AE>" + ticket.substr(24) + "<BLACK>";
                else
                    out[4] = "En attente du joueur 2" + dots;
                out[5] = copied ? "Invitation copi\xe9"
                                  "e !"
                                : "Valide pour copier le code.";
            } else {
                out[3] = (row == 0 ? "Recherche d'un adversaire" : "Connexion en cours") + dots;
            }
            out[6] = "Triangle pour annuler.";
        } else if (stage == Quit) {
            out[2] = "Quitter le combat ?";
            out[4] = "Le duel prendra fin pour";
            out[5] = "les deux joueurs.";
        } else if (stage == Notice) {
            out[2] = "<color0808AE>" + problem + "<BLACK>";
            out[6] = "Valide pour revenir au salon.";
        }
        // The PAL font displays '_' as a copyright sign.
        for (auto& line : out)
            for (char& ch : line)
                if (ch == '_')
                    ch = '-';
        return out;
    }
};
} // namespace online

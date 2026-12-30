#pragma once
#include "Duel.h"
#include <string>
namespace online {
void connectTransport(const std::string& build);
void sendPacket(duel::Packet p);
void disconnectTransport();
bool acceptPacket(const duel::Packet& p, bool direct);
void paired(int side, std::string code);
void error(std::string reason);
} // namespace online

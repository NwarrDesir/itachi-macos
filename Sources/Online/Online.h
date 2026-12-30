#pragma once
#ifdef __OBJC__
@class NSEvent;
#endif
#include <cstdint>
#include "Menu.h"
#include <string>
namespace online {
bool enabled();
void prepare(const std::string& build);
void start(void (*mute)(bool));
void stop();
void fighter(const uint8_t* ram, uint32_t offset, uint64_t tick);
bool field(uint8_t* ram, uint64_t tick);
std::string status();
std::string invitation();
int progress();
bool failed();
void cancel();
void openMenu();
Menu::Lines menuLines();
Menu::Action menuInput(unsigned pressed, unsigned down);
#ifdef __OBJC__
void mount();
void toggle();
bool update();
bool key(NSEvent* event);
bool visible();
#endif
} // namespace online

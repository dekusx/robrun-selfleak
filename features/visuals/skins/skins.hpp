#ifndef SKINS_HPP
#define SKINS_HPP

#include <windows.h>
#include <cstdint>

void sk_tick(DWORD now);
void sk_reset();
uint64_t sk_references();
uint64_t sk_computed_references();
uint64_t sk_screen_content();
int sk_pick_by_desc(int cat, uint64_t desc);
int sk_pick_weapon_by_desc(uint64_t base, uint64_t skin);

#endif

#ifndef VSKINS_HPP
#define VSKINS_HPP

#include <windows.h>
#include <cstdint>

void vs_tick(DWORD now);
void vs_reset();
uint64_t vs_current_base_desc(int kind);
int vs_pick_by_desc(int kind, uint64_t base_desc, uint64_t target_desc);
int vs_pick_same_slot(int kind, uint64_t base_desc, uint64_t target_desc);

#endif

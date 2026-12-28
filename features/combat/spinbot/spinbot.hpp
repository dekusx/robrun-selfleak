#ifndef SPINBOT_HPP
#define SPINBOT_HPP

#include <windows.h>
#include <cstdint>

extern volatile LONG g_sp_active;
extern volatile LONG g_sp_writes;
extern volatile LONG g_sp_self_writes;
extern volatile LONG g_sp_patched;
extern volatile LONG g_sp_patch_fail;
extern uint64_t g_sp_patch_addr;
extern volatile LONG g_sp_quat_mode;
extern volatile LONG g_sp_look_block;

void sp_look_quat(float yaw, float pitch, float q[4]);
int sp_quat_probe(uint64_t rot);
int sp_patch_apply();
void sp_patch_restore();
void sp_tick();

#endif

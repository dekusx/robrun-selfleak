#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "config/config.hpp"
#include "features/combat/spinbot/spinbot.hpp"
#include "game/game.hpp"
#include "mem/mem.hpp"
#include "sdk/sdk-offsets.hpp"
#include "shared/shared.hpp"

volatile LONG g_sp_active;
volatile LONG g_sp_writes;
volatile LONG g_sp_self_writes;
volatile LONG g_sp_patched;
volatile LONG g_sp_patch_fail;
uint64_t g_sp_patch_addr;
volatile LONG g_sp_quat_mode;
volatile LONG g_sp_look_block;

static const uint8_t k_sp_yaw_store_orig[RR_LEN_PLAYER_ROTATION_YAW_STORE] = RR_BYTES_PLAYER_ROTATION_YAW_STORE;
static const uint8_t k_sp_yaw_store_nop[RR_LEN_PLAYER_ROTATION_YAW_STORE] = { 0x0F, 0x1F, 0x44, 0x00, 0x00 };

void sp_look_quat(float yaw, float pitch, float q[4]) {
	float sy = sinf(yaw * 0.5f);
	float cy = cosf(yaw * 0.5f);
	float sx = sinf(pitch * 0.5f);
	float cx = cosf(pitch * 0.5f);
	q[0] = cy * sx;
	q[1] = cx * sy;
	q[2] = -sy * sx;
	q[3] = cy * cx;
}

int sp_quat_probe(uint64_t rot) {
	float yaw;
	float pitch;
	float real[4];
	float q[4];
	if (!rr_read_rot_input(rot, &yaw, &pitch) || !rr_read(rot + RR_OFF_ROT_INPUT_QUAT, real, sizeof(real)))
		return 0;

	for (int i = 0; i < 4; ++i) {
		if (!std::isfinite(real[i]))
			return 0;
	}

	for (int mode = 1; mode <= 2; ++mode) {
		sp_look_quat(yaw, mode == 1 ? pitch : -pitch, q);
		float d = q[0] * real[0] + q[1] * real[1] + q[2] * real[2] + q[3] * real[3];
		if (fabsf(d) > 0.999f)
			return mode;
	}

	return 0;
}

int sp_patch_apply() {
	uint8_t cur[RR_LEN_PLAYER_ROTATION_YAW_STORE];
	uint64_t base = 0;
	uint32_t size = 0;
	if (InterlockedCompareExchange(&g_sp_patched, 0, 0) && g_sp_patch_addr) {
		if (rr_read(g_sp_patch_addr, cur, sizeof(cur)) && memcmp(cur, k_sp_yaw_store_nop, sizeof(cur)) == 0)
			return 1;

		InterlockedExchange(&g_sp_patched, 0);
		g_sp_patch_addr = 0;
		rr_dlog("spin: patch lost, re-resolving");
	}

	if (!rr_module("GameAssembly.dll", &base, &size) || !base ||
		(uint64_t)RR_RVA_PLAYER_ROTATION_YAW_STORE + RR_LEN_PLAYER_ROTATION_YAW_STORE > size) {
		rr_dlog("spin: patch: GameAssembly.dll not resolved (base=%llX size=%X)",
			(unsigned long long)base, size);
		return 0;
	}

	g_sp_patch_addr = base + RR_RVA_PLAYER_ROTATION_YAW_STORE;
	if (!rr_read(g_sp_patch_addr, cur, sizeof(cur))) {
		rr_dlog("spin: patch: read failed at %llX", (unsigned long long)g_sp_patch_addr);
		return 0;
	}

	if (memcmp(cur, k_sp_yaw_store_nop, sizeof(cur)) == 0) {
		InterlockedExchange(&g_sp_patched, 1);
		return 1;
	}

	if (memcmp(cur, k_sp_yaw_store_orig, sizeof(cur)) != 0) {
		rr_dlog("spin: patch: site mismatch at %llX: %02X %02X %02X %02X %02X",
			(unsigned long long)g_sp_patch_addr, cur[0], cur[1], cur[2], cur[3], cur[4]);
		return 0;
	}

	if (!rr_write(g_sp_patch_addr, k_sp_yaw_store_nop, sizeof(k_sp_yaw_store_nop))) {
		rr_dlog("spin: patch: write failed at %llX", (unsigned long long)g_sp_patch_addr);
		return 0;
	}

	if (!rr_read(g_sp_patch_addr, cur, sizeof(cur)) || memcmp(cur, k_sp_yaw_store_nop, sizeof(cur)) != 0) {
		rr_dlog("spin: patch: readback mismatch at %llX, code page not writable",
			(unsigned long long)g_sp_patch_addr);
		return 0;
	}

	InterlockedExchange(&g_sp_patched, 1);
	rr_dlog("spin: patch applied at %llX", (unsigned long long)g_sp_patch_addr);
	return 1;
}

void sp_patch_restore() {
	uint8_t cur[RR_LEN_PLAYER_ROTATION_YAW_STORE];
	if (!InterlockedExchange(&g_sp_patched, 0) || !g_sp_patch_addr)
		return;

	if (!rr_read(g_sp_patch_addr, cur, sizeof(cur)) || memcmp(cur, k_sp_yaw_store_nop, sizeof(cur)) != 0)
		return;

	if (rr_write(g_sp_patch_addr, k_sp_yaw_store_orig, sizeof(k_sp_yaw_store_orig)) &&
		rr_read(g_sp_patch_addr, cur, sizeof(cur)) && memcmp(cur, k_sp_yaw_store_orig, sizeof(cur)) == 0)
		rr_dlog("spin: patch restored at %llX", (unsigned long long)g_sp_patch_addr);
	else
		rr_dlog("spin: patch restore FAILED at %llX", (unsigned long long)g_sp_patch_addr);
}

void sp_tick() {
	static int toggled;
	static int key_was;
	static int last_active = -1;

	int key = (GetAsyncKeyState(g_cfg.sp_key) & 0x8000) != 0;
	if (key && !key_was && game_focused() && !g_cfg.menu_open) {
		toggled = !toggled;
		rr_dlog("spin: key 0x%02X pressed, toggled=%d", g_cfg.sp_key, toggled);
	}

	key_was = key;
	if (!g_cfg.sp_on)
		toggled = 0;

	int active = g_cfg.sp_on && toggled && g_rcam.valid && g_nrender > 0;
	InterlockedExchange(&g_sp_active, active);
	if (active != last_active) {
		last_active = active;
		rr_dlog("spin: active=%d on=%d toggled=%d cam=%d n=%d",
			active, g_cfg.sp_on, toggled, g_rcam.valid, g_nrender);
	}
}

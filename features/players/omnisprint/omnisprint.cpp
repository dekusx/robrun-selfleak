#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "config/config.hpp"
#include "features/players/omnisprint/omnisprint.hpp"
#include "features/visuals/skins/skins.hpp"
#include "game/game.hpp"
#include "mem/mem.hpp"
#include "sdk/offsets.hpp"
#include "sdk/sdk-offsets.hpp"
#include "sdk/sdk.hpp"
#include "shared/shared.hpp"

#define OS_LOOKUP_RETRY_MS 4000
#define OS_STATUS_MS       250
#define OS_BIND_MS         500
#define OS_CAL_MAPS        8
#define OS_CAL_NEED        10
#define OS_PI              3.14159265f

static volatile LONG64 g_os_k_siu;
static volatile LONG64 g_os_siu;
static volatile LONG64 g_os_lookup_bim;
static volatile LONG g_os_lookup_running;
static volatile LONG g_os_quit;
static volatile LONG g_os_active;
static volatile LONG64 g_os_target_bits;
static volatile LONG g_os_limit_mdeg;
static volatile LONG g_os_map = -1;
static volatile LONG64 g_os_bim;
static volatile LONG64 g_os_pmim;
static volatile LONG64 g_os_tr;
static volatile LONG g_os_writes;
static volatile LONG g_os_fails;
static volatile LONG g_os_offset_deg;
static HANDLE g_os_writer;
static DWORD g_os_lookup_at;
static DWORD g_os_status_at;
static DWORD g_os_bind_at;
static int g_os_cal_hits[OS_CAL_MAPS];
static int g_os_side_deg;

static void os_set_status(const char* text) {
	strncpy(g_cfg.os_status, text, sizeof(g_cfg.os_status) - 1);
	g_cfg.os_status[sizeof(g_cfg.os_status) - 1] = 0;
}

static void pack2(volatile LONG64* dst, float a, float b) {
	uint32_t ua;
	uint32_t ub;
	memcpy(&ua, &a, 4);
	memcpy(&ub, &b, 4);
	InterlockedExchange64(dst, (LONG64)((uint64_t)ua | ((uint64_t)ub << 32)));
}

static void unpack2(LONG64 v, float* a, float* b) {
	uint32_t ua = (uint32_t)(uint64_t)v;
	uint32_t ub = (uint32_t)((uint64_t)v >> 32);
	memcpy(a, &ua, 4);
	memcpy(b, &ub, 4);
}

static void map_apply(int map, float x, float z, float out[2]) {
	float a = (map & 4) ? z : x;
	float c = (map & 4) ? x : z;
	out[0] = (map & 1) ? -a : a;
	out[1] = (map & 2) ? -c : c;
}

static DWORD WINAPI lookup_thread(LPVOID p) {
	(void)p;
	uint64_t k = (uint64_t)InterlockedCompareExchange64(&g_os_k_siu, 0, 0);
	uint64_t bim = (uint64_t)InterlockedCompareExchange64(&g_os_lookup_bim, 0, 0);
	if (!PL(k)) {
		k = rr_resolve_class_in("Game.Battle.Inputs",
			"SprintInputUpdater",
			"_wasSprintTriggered");
		if (PL(k))
			InterlockedExchange64(&g_os_k_siu, (LONG64)k);
	}

	if (PL(k) && PL(bim)) {
		uint64_t inst = rr_find_instance_of(k, RR_OFF_SIU_BATTLE_INPUT, nullptr, bim);
		if (PL(inst)) {
			InterlockedExchange64(&g_os_siu, (LONG64)inst);
		}
	}

	InterlockedExchange(&g_os_lookup_running, 0);
	return 0;
}

static void start_lookup(DWORD now, uint64_t bim) {
	if (InterlockedCompareExchange(&g_os_lookup_running, 0, 0))
		return;

	if (g_os_lookup_at && now - g_os_lookup_at < OS_LOOKUP_RETRY_MS)
		return;

	g_os_lookup_at = now;
	InterlockedExchange64(&g_os_lookup_bim, (LONG64)bim);
	InterlockedExchange(&g_os_lookup_running, 1);
	HANDLE h = CreateThread(nullptr, 0, lookup_thread, nullptr, 0, nullptr);
	if (h)
		CloseHandle(h);
	else
		InterlockedExchange(&g_os_lookup_running, 0);
}

static DWORD WINAPI writer(LPVOID p) {
	(void)p;
	while (!InterlockedCompareExchange(&g_os_quit, 0, 0)) {
		if (!InterlockedCompareExchange(&g_os_active, 0, 0)) {
			Sleep(1);
			continue;
		}

		uint64_t bim = (uint64_t)InterlockedCompareExchange64(&g_os_bim, 0, 0);
		uint64_t pmim = (uint64_t)InterlockedCompareExchange64(&g_os_pmim, 0, 0);
		uint64_t tr = (uint64_t)InterlockedCompareExchange64(&g_os_tr, 0, 0);
		int map = InterlockedCompareExchange(&g_os_map, 0, 0);
		if (!PL(bim) || !PL(pmim) || !PL(tr) || map < 0) {
			Sleep(1);
			continue;
		}

		float dx;
		float dz;
		float yaw;
		unpack2(InterlockedCompareExchange64(&g_os_target_bits, 0, 0), &dx, &dz);
		if (!rr_read(tr + RR_OFF_CTM_YAW, &yaw, sizeof(yaw)) || !std::isfinite(yaw)) {
			InterlockedIncrement(&g_os_fails);
			Sleep(1);
			continue;
		}

		float fx = sinf(yaw);
		float fz = cosf(yaw);
		float dot = fx * dx + fz * dz;
		if (dot > 1.0f)
			dot = 1.0f;

		if (dot < -1.0f)
			dot = -1.0f;

		float ang = acosf(dot);
		float lim = (float)InterlockedCompareExchange(&g_os_limit_mdeg, 0, 0) * 0.001f * (OS_PI / 180.0f);
		float sx;
		float sz;
		if (ang > lim) {
			float a = (fx * dz - fz * dx) < 0.0f ? lim : -lim;
			sx = sinf(yaw + a);
			sz = cosf(yaw + a);
		} else {
			sx = dx;
			sz = dz;
		}

		float m[2];
		float fwd[2] = { 0.0f, 1.0f };
		map_apply(map, sx, sz, m);
		if (rr_write(bim + RR_OFF_BIM_MOVE, m, sizeof(m)) && rr_write(pmim + RR_OFF_PMIM_MOVE, fwd, sizeof(fwd)))
			InterlockedIncrement(&g_os_writes);
		else
			InterlockedIncrement(&g_os_fails);

		InterlockedExchange(&g_os_offset_deg, (LONG)(ang * (180.0f / OS_PI)));
	}

	return 0;
}

static uint64_t sprint_updater(DWORD now, uint64_t bim) {
	uint64_t k = (uint64_t)InterlockedCompareExchange64(&g_os_k_siu, 0, 0);
	uint64_t h = (uint64_t)InterlockedCompareExchange64(&g_os_siu, 0, 0);
	if (PL(k) && PL(h) && u_klass(h) == k && rr_u64(h + RR_OFF_SIU_BATTLE_INPUT) == bim)
		return h;

	InterlockedExchange64(&g_os_siu, 0);
	start_lookup(now, bim);
	return 0;
}

static int camera_axes(float fwd2[2], float right2[2]) {
	float fx = g_rcam.fwd.x;
	float fz = g_rcam.fwd.z;
	if (!g_rcam.valid)
		return 0;

	float len = sqrtf(fx * fx + fz * fz);
	if (!(len > 0.05f))
		return 0;

	fwd2[0] = fx / len;
	fwd2[1] = fz / len;
	right2[0] = fwd2[1];
	right2[1] = -fwd2[0];
	return 1;
}

static int world_dir(float wx, float wy, float out[2]) {
	float f[2];
	float r[2];
	if (!camera_axes(f, r))
		return 0;

	float x = f[0] * wy + r[0] * wx;
	float z = f[1] * wy + r[1] * wx;
	float len = sqrtf(x * x + z * z);
	if (!(len > 0.3f))
		return 0;

	out[0] = x / len;
	out[1] = z / len;
	return 1;
}

static void calibrate(uint64_t bim, uint64_t pmim) {
	float raw[2];
	float m[2];
	float e[2];
	if (!rr_read(pmim + RR_OFF_PMIM_MOVE, raw, sizeof(raw)) || !rr_read(bim + RR_OFF_BIM_MOVE, m, sizeof(m)))
		return;

	if (!std::isfinite(raw[0]) || !std::isfinite(raw[1]) || !std::isfinite(m[0]) || !std::isfinite(m[1]))
		return;

	if (raw[0] * raw[0] + raw[1] * raw[1] < 0.25f)
		return;

	float len = sqrtf(m[0] * m[0] + m[1] * m[1]);
	if (!(len > 0.3f))
		return;

	m[0] /= len;
	m[1] /= len;
	if (!world_dir(raw[0], raw[1], e))
		return;

	for (int k = 0; k < OS_CAL_MAPS; ++k) {
		float c[2];
		map_apply(k, e[0], e[1], c);
		if (c[0] * m[0] + c[1] * m[1] > 0.97f)
			++g_os_cal_hits[k];
	}

	int best = -1;
	int second = 0;
	for (int k = 0; k < OS_CAL_MAPS; ++k) {
		if (best < 0 || g_os_cal_hits[k] > g_os_cal_hits[best]) {
			second = best < 0 ? 0 : g_os_cal_hits[best];
			best = k;
		} else if (g_os_cal_hits[k] > second) {
			second = g_os_cal_hits[k];
		}
	}

	if (best >= 0 && g_os_cal_hits[best] >= OS_CAL_NEED && g_os_cal_hits[best] >= second + 6) {
		if (InterlockedCompareExchange(&g_os_map, 0, 0) != best) {
			InterlockedExchange(&g_os_map, best);
		}
	}
}

static int side_limit_deg() {
	uint64_t refs = sk_references();
	float c = 0.0f;
	if (!refs)
		return 0;

	uint64_t cfg = rr_u64(refs + RR_OFF_REFERENCES_CHAR_CONFIG);
	if (!u_is(cfg, "BattleCharacterConfig") ||
		!rr_read(cfg + RR_OFF_CHARCFG_SIDE_MIN_COS, &c, sizeof(c)))
		return 0;

	if (!std::isfinite(c) || c < -1.0f || c > 1.0f)
		return 0;

	return (int)(acosf(c) * (180.0f / OS_PI));
}

void os_tick(DWORD now) {
	if (!g_os_writer) {
		InterlockedExchange(&g_os_quit, 0);
		g_os_writer = CreateThread(nullptr, 0, writer, nullptr, 0, nullptr);
	}

	if (!g_rr_pid) {
		InterlockedExchange(&g_os_active, 0);
		InterlockedExchange64(&g_os_siu, 0);
		if (now - g_os_status_at >= OS_STATUS_MS) {
			g_os_status_at = now;
			os_set_status("no game");
		}

		return;
	}

	if (!g_cfg.os_on) {
		InterlockedExchange(&g_os_active, 0);
		if (now - g_os_status_at >= OS_STATUS_MS) {
			g_os_status_at = now;
			os_set_status("off");
		}

		return;
	}

	uint64_t bim = rr_battle_input();
	uint64_t siu = bim ? sprint_updater(now, bim) : 0;
	uint64_t pmim = 0;
	if (siu) {
		pmim = rr_u64(siu + RR_OFF_SIU_MOVE_MODEL);
		if (!u_is(pmim, "PlayerMovementInputModel"))
			pmim = 0;
	}

	if (now - g_os_bind_at >= OS_BIND_MS) {
		uint64_t sim_tr = 0;
		uint64_t srv_tr = 0;
		g_os_bind_at = now;
		rr_local_transforms(&sim_tr, &srv_tr);
		uint64_t tr = srv_tr ? srv_tr : sim_tr;
		InterlockedExchange64(&g_os_tr, (LONG64)tr);
		InterlockedExchange64(&g_os_bim, (LONG64)bim);
		InterlockedExchange64(&g_os_pmim, (LONG64)pmim);
		g_os_side_deg = side_limit_deg();
	}

	uint64_t tr = (uint64_t)InterlockedCompareExchange64(&g_os_tr, 0, 0);
	int focus = game_focused() && !g_cfg.menu_open;
	int shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
	int w = (GetAsyncKeyState('W') & 0x8000) != 0;
	int a = (GetAsyncKeyState('A') & 0x8000) != 0;
	int s = (GetAsyncKeyState('S') & 0x8000) != 0;
	int d = (GetAsyncKeyState('D') & 0x8000) != 0;
	int map = InterlockedCompareExchange(&g_os_map, 0, 0);
	if (bim && pmim && !InterlockedCompareExchange(&g_os_active, 0, 0) && focus && (w || a || s || d))
		calibrate(bim, pmim);

	int limit = g_cfg.os_turn;
	if (g_os_side_deg > 8 && limit > g_os_side_deg - 4)
		limit = g_os_side_deg - 4;

	InterlockedExchange(&g_os_limit_mdeg, limit * 1000);
	int drive = 0;
	float dir[2];
	if (bim && pmim && tr && map >= 0 && focus && shift && (a || s || d) &&
		world_dir((float)(d - a), (float)(w - s), dir)) {
		pack2(&g_os_target_bits, dir[0], dir[1]);
		drive = 1;
	}

	InterlockedExchange(&g_os_active, drive);
	if (now - g_os_status_at < OS_STATUS_MS)
		return;

	g_os_status_at = now;
	char line[64];
	if (!bim) {
		os_set_status("not in battle");
	} else if (!siu) {
		os_set_status("finding sprint updater");
	} else if (!pmim) {
		os_set_status("move model not found");
	} else if (!tr) {
		os_set_status("local transform not found");
	} else if (map < 0) {
		os_set_status("calibrating: move around (WASD) for a moment");
	} else if (drive) {
		snprintf(line, sizeof(line), "driving, %ld deg off body, limit %d (writes %ld)",
			InterlockedCompareExchange(&g_os_offset_deg, 0, 0), limit,
			InterlockedCompareExchange(&g_os_writes, 0, 0));
		os_set_status(line);
	} else {
		snprintf(line, sizeof(line), "ready: hold Shift + A/S/D (side cone %d deg)", g_os_side_deg);
		os_set_status(line);
	}
}

void os_reset() {
	InterlockedExchange(&g_os_active, 0);
	InterlockedExchange(&g_os_quit, 1);
	if (g_os_writer) {
		WaitForSingleObject(g_os_writer, 300);
		CloseHandle(g_os_writer);
		g_os_writer = nullptr;
	}
}

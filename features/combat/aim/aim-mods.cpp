#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "config/config.hpp"
#include "features/combat/aim/aim-mods.hpp"
#include "game/game.hpp"
#include "mem/mem.hpp"
#include "sdk/sdk-offsets.hpp"
#include "sdk/sdk.hpp"

#define AM_TARGETS_MS 250
#define AM_STATUS_MS  250

static rr_aim_mods g_am_targets;
static DWORD g_am_targets_at;
static DWORD g_am_status_at;
static unsigned g_am_recoil_writes;
static int g_am_write_fail;

static void am_set_status(const char* text) {
	strncpy(g_cfg.am_status, text, sizeof(g_cfg.am_status) - 1);
	g_cfg.am_status[sizeof(g_cfg.am_status) - 1] = 0;
}

static void am_clear() {
	memset(&g_am_targets, 0, sizeof(g_am_targets));
	g_am_targets_at = 0;
	g_am_write_fail = 0;
}

void am_tick(DWORD now) {
	if (!g_rr_pid) {
		am_clear();
		if (now - g_am_status_at >= AM_STATUS_MS) {
			g_am_status_at = now;
			am_set_status("no game");
		}

		return;
	}

	if (!g_cfg.aa_no_recoil) {
		if (now - g_am_status_at >= AM_STATUS_MS) {
			g_am_status_at = now;
			am_set_status("weapon mods off");
		}

		return;
	}

	if (!g_am_targets_at || now - g_am_targets_at >= AM_TARGETS_MS) {
		g_am_targets_at = now;
		rr_aim_mod_targets(&g_am_targets);
	}

	float zero[2] = { 0.0f, 0.0f };
	int ok = 1;
	if (PL(g_am_targets.recoil_updater)) {
		ok &= rr_write(g_am_targets.recoil_updater + RR_OFF_SRMU_TARGET_RECOIL, zero, sizeof(zero));
		ok &= rr_write(g_am_targets.recoil_updater + RR_OFF_SRMU_CURRENT_RECOIL, zero, sizeof(zero));
	}

	if (PL(g_am_targets.recoil_model))
		ok &= rr_write(g_am_targets.recoil_model + RR_OFF_RECOIL_OFFSET, zero, sizeof(zero));

	if (PL(g_am_targets.recoil_updater) || PL(g_am_targets.recoil_model)) {
		if (ok)
			++g_am_recoil_writes;
		else
			g_am_write_fail = 1;
	}

	if (now - g_am_status_at < AM_STATUS_MS)
		return;

	g_am_status_at = now;
	char line[64];
	snprintf(line, sizeof(line), "recoil %s%s%s",
		PL(g_am_targets.recoil_updater) ? "on" : "find",
		PL(g_am_targets.recoil_model) ? "+" : "",
		g_am_write_fail ? " (write fail)" : "");
	am_set_status(line);
}

void am_reset() {
	am_clear();
}

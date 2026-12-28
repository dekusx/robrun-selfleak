#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdio>
#include <string>

#include "config/config.hpp"
#include "features/social/friends/friends.hpp"
#include "game/friends.hpp"
#include "game/game.hpp"
#include "shared/shared.hpp"

static void fr_fill_nearby() {
	static DWORD last;
	DWORD now = GetTickCount();
	if (now - last < 300)
		return;

	last = now;
	struct nearby_pick {
		const rr_player* p;
		float dist;
	};
	nearby_pick pick[BR_NEAR_MAX];
	int n = 0;

	for (int i = 0; i < g_nrender; ++i) {
		const rr_player* p = &g_render[i];
		if (!p->valid || p->local || p->is_loot || p->is_vehicle || p->public_id <= 0 || !std::isfinite(p->dist))
			continue;

		if (n == BR_NEAR_MAX && p->dist >= pick[n - 1].dist)
			continue;

		int k = n < BR_NEAR_MAX ? n : BR_NEAR_MAX - 1;
		while (k > 0 && pick[k - 1].dist > p->dist) {
			pick[k] = pick[k - 1];
			--k;
		}

		pick[k].p = p;
		pick[k].dist = p->dist;
		if (n < BR_NEAR_MAX)
			++n;
	}

	for (int i = 0; i < n; ++i) {
		const rr_player* p = pick[i].p;
		if (p->name[0])
			snprintf(g_cfg.nearby[i].name, sizeof(g_cfg.nearby[i].name), "%s", p->name);
		else
			snprintf(g_cfg.nearby[i].name, sizeof(g_cfg.nearby[i].name), "Player %d", p->id);

		snprintf(g_cfg.nearby[i].role, sizeof(g_cfg.nearby[i].role), "%s", p->role);
		g_cfg.nearby[i].dist_m = (int)(pick[i].dist + 0.5f);
		g_cfg.nearby[i].is_friend = p->is_friend;
		g_cfg.nearby[i].public_id = p->public_id;
		g_cfg.nearby[i].has_name = p->name[0] && !p->name_is_label;
	}

	g_cfg.nearby_n = n;
}

void fr_tick() {
	static int was_down;
	int down = g_cfg.fr_key && (GetAsyncKeyState(g_cfg.fr_key) & 0x8000);
	fr_fill_nearby();
	if (down && !was_down && !g_cfg.menu_open && game_focused() && g_rcam.valid) {
		RECT rc;
		int vw = g_sw;
		int vh = g_sh;
		if (g_hwnd && GetClientRect(g_hwnd, &rc)) {
			vw = rc.right;
			vh = rc.bottom;
		}

		const rr_player* best = nullptr;
		float best_d2 = 200.0f * 200.0f;

		for (int i = 0; i < g_nrender; ++i) {
			const rr_player* p = &g_render[i];
			float sx;
			float sy;
			if (!p->valid || p->local || p->is_loot || p->is_vehicle || p->public_id <= 0)
				continue;

			if (!game_w2s(&g_rcam, &p->head, vw, vh, &sx, &sy))
				continue;

			float dx = sx - vw * 0.5f;
			float dy = sy - vh * 0.5f;
			float d2 = dx * dx + dy * dy;
			if (d2 < best_d2) {
				best_d2 = d2;
				best = p;
			}
		}

		if (best) {
			const std::string label = (best->name[0] && !best->name_is_label) ? std::string(best->name) : std::string();
			if (rr_friends_is(best->public_id)) {
				rr_friends_remove(best->public_id);
			} else {
				rr_friends_add(best->public_id, label.c_str());
			}
		}
	}

	was_down = down;
}

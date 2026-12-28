#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <cmath>
#include <cstring>

#include "config/config.hpp"
#include "features/combat/aim/aim.hpp"
#include "features/combat/trigger/trigger.hpp"
#include "features/visuals/los/los.hpp"
#include "game/cham-types.hpp"
#include "game/game.hpp"
#include "shared/shared.hpp"

static DWORD trigger_time_ms() {
	static volatile LONG winmm_loaded = 0;
	if (!InterlockedCompareExchange(&winmm_loaded, 0, 0)) {
		LoadLibraryW(L"winmm.dll");
		InterlockedExchange(&winmm_loaded, 1);
	}

	return timeGetTime();
}

static void tb_mouse(int down) {
	INPUT in = {};
	in.type = INPUT_MOUSE;
	in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
	SendInput(1, &in, sizeof(in));
}

void tb_tick(DWORD snapshot_at) {
	static DWORD last_fire;
	static DWORD hold_until;
	static DWORD last_diag;
	static int mouse_down;

	DWORD now = trigger_time_ms();
	if (mouse_down && (LONG)(now - hold_until) >= 0) {
		tb_mouse(0);
		mouse_down = 0;
	}

	if (!g_cfg.tb_on || g_cfg.menu_open || !game_focused() || !g_rcam.valid || !g_nrender || now - snapshot_at > 50)
		return;

	if (!g_cfg.tb_always && (!g_cfg.tb_key || !(GetAsyncKeyState(g_cfg.tb_key) & 0x8000)))
		return;

	if (mouse_down || now - last_fire < (DWORD)g_cfg.tb_delay + 30)
		return;

	RECT rc;
	int vw = g_sw;
	int vh = g_sh;
	if (g_hwnd && GetClientRect(g_hwnd, &rc)) {
		vw = rc.right;
		vh = rc.bottom;
	}

	if (vw < 16 || vh < 16)
		return;

	float cx = vw * 0.5f;
	float cy = vh * 0.5f;
	float fov = (g_rcam.fov > 10.0f && g_rcam.fov < 170.0f) ? g_rcam.fov : 60.0f;
	float focal = ((float)vh * 0.5f) / tanf(fov * 0.5f * 3.14159265f / 180.0f);

	for (int i = 0; i < g_nrender; ++i) {
		const rr_player* p = &g_render[i];
		if (!p->valid || p->local || p->dead || p->is_vehicle || p->is_loot ||
			p->vehicle_proxy || p->hidden_in_object || p->is_friend)
			continue;

		if (p->downed && g_cfg.aa_ignore_knocked)
			continue;

		if (!g_cfg.aa_target_citizens && rr_aim_role_is_civilian(p->role))
			continue;

		if (!rr_relationship_allowed(p->relationships, g_cfg.aa_target_clan, g_cfg.aa_target_police, g_cfg.aa_target_party))
			continue;

		rr_v3 head;
		if (p->nbones == RR_CHAM_BONES && std::isfinite(p->bone[RR_RIG_M_HEAD_1_JNT][0])) {
			head.x = p->bone[RR_RIG_M_HEAD_1_JNT][0];
			head.y = p->bone[RR_RIG_M_HEAD_1_JNT][1];
			head.z = p->bone[RR_RIG_M_HEAD_1_JNT][2];
		} else {
			head = p->head;
			head.y -= 0.10f;
		}

		float depth = (head.x - g_rcam.pos.x) * g_rcam.fwd.x +
			(head.y - g_rcam.pos.y) * g_rcam.fwd.y +
			(head.z - g_rcam.pos.z) * g_rcam.fwd.z;
		float hx;
		float hy;
		if (!(depth > 0.3f) || !game_w2s(&g_rcam, &head, vw, vh, &hx, &hy))
			continue;

		float r = 0.11f * focal / depth * ((float)g_cfg.tb_radius / 100.0f);
		if (r < 2.0f)
			r = 2.0f;

		float dx = hx - cx;
		float dy = hy - cy;
		if (dx * dx + dy * dy > r * r)
			continue;

		if (g_cfg.tb_los && rr_los_check(g_rcam.pos, head) == RR_LOS_BLOCKED)
			continue;

		tb_mouse(1);
		mouse_down = 1;
		hold_until = now + 25;
		last_fire = now;
		if (now - last_diag > 500) {
			last_diag = now;
		}

		return;
	}
}

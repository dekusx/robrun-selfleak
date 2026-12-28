#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "config/config.hpp"
#include "draw/draw.hpp"
#include "features/camera/freecam/freecam.hpp"
#include "features/combat/aim/aim-mods.hpp"
#include "features/combat/aim/aim.hpp"
#include "features/combat/silent/silent.hpp"
#include "features/combat/spinbot/spinbot.hpp"
#include "features/combat/trigger/trigger.hpp"
#include "features/players/omnisprint/omnisprint.hpp"
#include "features/social/friends/friends.hpp"
#include "features/visuals/esp/esp.hpp"
#include "features/visuals/hud/hud.hpp"
#include "features/visuals/los/los.hpp"
#include "features/visuals/skins/skins.hpp"
#include "features/visuals/unlock/unlock.hpp"
#include "features/visuals/vskins/vskins.hpp"
#include "game/friends.hpp"
#include "game/game.hpp"
#include "gpu/gpu.hpp"
#include "math/math.hpp"
#include "mem/mem.hpp"
#include "menu/menu.hpp"
#include "sdk/sdk-offsets.hpp"
#include "shared/shared.hpp"

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

HWND g_hwnd = nullptr;
int g_sw = 0;
int g_sh = 0;
volatile LONG g_quit = 0;
int g_nrender = 0;
rr_player g_render[RR_MAX_PLAYERS];
rr_camera g_rcam;

volatile LONG g_fc_block_keys = 0;
volatile LONG g_sa_mode = 0;
volatile LONG64 g_sa_look_bits = 0;
volatile LONG g_sa_sim_offset_ms = 0;
volatile LONG g_sa_writes = 0;
volatile LONG g_sa_fails = 0;
volatile LONG g_sa_bound = 0;
HANDLE g_sa_writer_thread = nullptr;

static volatile LONG g_rescan_now = 0;
static CRITICAL_SECTION g_cs;
static volatile LONG g_cs_ready = 0;
static rr_player g_buf[2][RR_MAX_PLAYERS];
static rr_camera g_cam[2];
static int g_nbuf[2];
static int g_front = 0;
static unsigned g_snapshot_seq = 0;
static DWORD g_snapshot_at = 0;
static volatile LONG g_repaint_pending = 0;
static volatile LONG g_present_retry = 0;

static HHOOK g_kb_hook = nullptr;
static DWORD g_hk_last[4] = {};
static volatile LONG g_hk_down[4] = {};
static volatile LONG g_hk_armed[4] = { 1, 1, 1, 1 };
static volatile LONG g_fc_key_down[256] = {};
static unsigned char g_fc_swallowed[256] = {};
static DWORD g_menu_open_at = 0;
static int g_show_footer = 1;
static char g_exe[64] = "ROB RUN.exe";
static char g_status[192] = "starting";

static void esp_ensure_winmm() {
	static volatile LONG winmm_loaded = 0;
	if (!InterlockedCompareExchange(&winmm_loaded, 0, 0)) {
		LoadLibraryW(L"winmm.dll");
		InterlockedExchange(&winmm_loaded, 1);
	}
}

static int menu_key() {
	int vk = g_cfg.menu_key;
	return (vk > 0 && vk < 255) ? vk : '4';
}

static void hk_action(int id) {
	static int last_key;
	static DWORD key_changed_at;
	DWORD now = GetTickCount();
	if (id != 1)
		return;

	if (menu_key() != last_key) {
		last_key = menu_key();
		key_changed_at = now;
		return;
	}

	if (key_changed_at && (DWORD)(now - key_changed_at) < 700)
		return;

	if (g_cfg.menu_open && !(GetAsyncKeyState(menu_key()) & 0x8000)) {
		return;
	}

	if (g_cfg.menu_open && (DWORD)(now - g_menu_open_at) < 600) {
		return;
	}

	if (g_cfg.menu_open && g_cfg.menu_typing)
		return;

	br_request_toggle();
	if (g_cfg.menu_open)
		g_menu_open_at = now;

	if (g_cfg.menu_open)
		g_show_footer = 1;
}

void br_request_exit() {
	InterlockedExchange(&g_quit, 1);
	if (g_hwnd)
		PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
}

static int vk_to_id(int vk) {
	return vk == menu_key() ? 1 : 0;
}

static int hk_vk(int id) {
	return id == 1 ? menu_key() : 0;
}

static void hk_release(int id) {
	if (id < 1 || id > 3)
		return;

	if (GetAsyncKeyState(hk_vk(id)) & 0x8000)
		return;

	InterlockedExchange(&g_hk_down[id], 0);
	InterlockedExchange(&g_hk_armed[id], 1);
}

static void hk_deliver(int id, const char* src) {
	if (id < 1 || id > 3)
		return;

	int vk = hk_vk(id);
	int down = (GetAsyncKeyState(vk) & 0x8000) != 0;
	DWORD now = GetTickCount();
	if (!down) {
		InterlockedExchange(&g_hk_armed[id], 1);
		InterlockedExchange(&g_hk_down[id], 0);
		return;
	}

	if (InterlockedCompareExchange(&g_hk_armed[id], 1, 1) == 0) {
		return;
	}

	DWORD prev = (DWORD)InterlockedExchange((volatile LONG*)&g_hk_last[id], (LONG)now);
	DWORD age = now - prev;
	if (age < 300) {
		return;
	}

	if (InterlockedCompareExchange(&g_hk_armed[id], 0, 1) != 1) {
		return;
	}

	InterlockedExchange(&g_hk_down[id], 1);
	hk_action(id);
}

int fc_blocked_key(DWORD vk) {
	return vk == 'W' || vk == 'A' || vk == 'S' || vk == 'D' || vk == VK_SPACE ||
		vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
		vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL;
}

int fc_key(int vk) {
	if (vk == VK_SHIFT) {
		return InterlockedCompareExchange(&g_fc_key_down[VK_LSHIFT], 0, 0) ||
			InterlockedCompareExchange(&g_fc_key_down[VK_RSHIFT], 0, 0) ||
			InterlockedCompareExchange(&g_fc_key_down[VK_SHIFT], 0, 0);
	}

	if (vk == VK_CONTROL) {
		return InterlockedCompareExchange(&g_fc_key_down[VK_LCONTROL], 0, 0) ||
			InterlockedCompareExchange(&g_fc_key_down[VK_RCONTROL], 0, 0) ||
			InterlockedCompareExchange(&g_fc_key_down[VK_CONTROL], 0, 0);
	}

	return InterlockedCompareExchange(&g_fc_key_down[vk & 0xFF], 0, 0) != 0;
}

void fc_keys_reset() {
	for (int i = 0; i < 256; ++i)
		InterlockedExchange(&g_fc_key_down[i], 0);
}

static LRESULT CALLBACK kb_hook_proc(int code, WPARAM w, LPARAM l) {
	if (code == HC_ACTION) {
		const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)l;
		if (k->vkCode < 256 && fc_blocked_key(k->vkCode)) {
			int down = (w == WM_KEYDOWN || w == WM_SYSKEYDOWN);
			DWORD vk = k->vkCode;
			if (InterlockedCompareExchange(&g_fc_block_keys, 0, 0)) {
				if (down) {
					if (g_fc_swallowed[vk] || !InterlockedCompareExchange(&g_fc_key_down[vk], 0, 0)) {
						g_fc_swallowed[vk] = 1;
						InterlockedExchange(&g_fc_key_down[vk], 1);
						return 1;
					}
				} else if (g_fc_swallowed[vk]) {
					g_fc_swallowed[vk] = 0;
					InterlockedExchange(&g_fc_key_down[vk], 0);
					return 1;
				}
			}

			InterlockedExchange(&g_fc_key_down[vk], down);
			if (!down)
				g_fc_swallowed[vk] = 0;
		}

		if (w == WM_KEYDOWN || w == WM_SYSKEYDOWN) {
			int id = vk_to_id((int)k->vkCode);
			if (id)
				PostMessageW(g_hwnd, WM_APP + 2, (WPARAM)id, 0);
		} else if (w == WM_KEYUP || w == WM_SYSKEYUP) {
			int id = vk_to_id((int)k->vkCode);
			if (id)
				PostMessageW(g_hwnd, WM_APP + 3, (WPARAM)id, 0);
		}
	}

	return CallNextHookEx(nullptr, code, w, l);
}

int game_focused() {
	DWORD pid = 0;
	HWND fg = GetForegroundWindow();
	if (fg)
		GetWindowThreadProcessId(fg, &pid);

	return g_rr_pid && pid == g_rr_pid;
}

struct game_window_search {
	DWORD pid;
	HWND window;
	long area;
};

static BOOL CALLBACK find_game_window(HWND window, LPARAM param) {
	game_window_search* s = (game_window_search*)param;
	DWORD pid = 0;
	RECT rc;
	GetWindowThreadProcessId(window, &pid);
	if (pid != s->pid || !IsWindowVisible(window) || IsIconic(window) ||
		GetWindow(window, GW_OWNER) || !GetClientRect(window, &rc))
		return TRUE;

	long width = rc.right - rc.left;
	long height = rc.bottom - rc.top;
	if (width > 100 && height > 100 && width * height > s->area) {
		s->area = width * height;
		s->window = window;
	}

	return TRUE;
}

static void sync_game_window() {
	if (!g_rr_pid || !g_hwnd)
		return;

	game_window_search s = { g_rr_pid, nullptr, 0 };
	EnumWindows(find_game_window, (LPARAM)&s);
	if (!s.window)
		return;

	RECT client;
	RECT overlay;
	POINT origin = { 0, 0 };
	if (!GetClientRect(s.window, &client) || !ClientToScreen(s.window, &origin) ||
		!GetWindowRect(g_hwnd, &overlay))
		return;

	int width = client.right - client.left;
	int height = client.bottom - client.top;
	if (overlay.left != origin.x || overlay.top != origin.y ||
		overlay.right - overlay.left != width || overlay.bottom - overlay.top != height) {
		SetWindowPos(g_hwnd, HWND_TOPMOST, origin.x, origin.y, width, height,
			SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		InvalidateRect(g_hwnd, nullptr, FALSE);
	}
}

static int raw_input_on() {
	RAWINPUTDEVICE rid;
	rid.usUsagePage = 0x01;
	rid.usUsage = 0x06;
	rid.dwFlags = RIDEV_INPUTSINK;
	rid.hwndTarget = g_hwnd;
	return RegisterRawInputDevices(&rid, 1, sizeof(rid)) ? 1 : 0;
}

void sa_publish(float yaw, float pitch, LONG mode) {
	LONG y;
	LONG p;
	memcpy(&y, &yaw, sizeof(y));
	memcpy(&p, &pitch, sizeof(p));
	InterlockedExchange64(&g_sa_look_bits, (LONG64)(uint32_t)y | ((LONG64)(uint32_t)p << 32));
	InterlockedExchange(&g_sa_mode, mode);
}

DWORD WINAPI sa_writer(LPVOID unused) {
	(void)unused;
	uint64_t bim = 0;
	uint64_t rot = 0;
	DWORD bound_at = 0;
	DWORD last_restore = 0;
	unsigned n = 0;
	esp_ensure_winmm();
	timeBeginPeriod(1);
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	float sp_phase = 0.0f;
	DWORD sp_phase_at = 0;
	int self_was = 0;
	uint64_t local_rot = 0;
	uint64_t local_rot2 = 0;
	int sp_quat_mode = 0;
	uint64_t look_upd = 0;
	uint64_t look_rot_upd = 0;
	uint64_t redirect_upd = 0;
	uint64_t redirect_from = 0;
	uint64_t redirect_to = 0;
	int spin_was = 0;

	while (!InterlockedCompareExchange(&g_quit, 0, 0)) {
		LONG mode = InterlockedCompareExchange(&g_sa_mode, 0, 0);
		DWORD now = timeGetTime();
		int spin = InterlockedCompareExchange(&g_sp_active, 0, 0) != 0;
		int self = spin && g_cfg.sp_self;
		if (self_was && !self) {
			sp_patch_restore();
			InterlockedExchange(&g_sp_patch_fail, 0);
			if (redirect_upd)
				rr_look_rotation_redirect(redirect_upd, redirect_to, redirect_from);

			redirect_upd = 0;
			look_rot_upd = 0;
		}

		self_was = self;
		if (spin_was && !spin) {
			if (look_upd)
				rr_look_input_block(look_upd, 0);

			look_upd = 0;
			InterlockedExchange(&g_sp_look_block, 0);
			if (redirect_upd)
				rr_look_rotation_redirect(redirect_upd, redirect_to, redirect_from);

			redirect_upd = 0;
			look_rot_upd = 0;
		}

		spin_was = spin;
		if (spin && mode != SA_AIM)
			mode = SA_SPIN;

		if (mode == SA_IDLE) {
			static DWORD stale_check_at;
			bim = 0;
			rot = 0;
			InterlockedExchange(&g_sa_bound, 0);
			if ((DWORD)(now - stale_check_at) >= 2000) {
				uint64_t idle_rot = 0;
				uint64_t idle_bim = rr_sent_look_bind(&idle_rot);
				stale_check_at = now;
				uint64_t idle_upd = idle_bim ? rr_look_input_updater(idle_bim, idle_rot) : 0;
				if (idle_upd && rr_look_input_blocked(idle_upd))
					rr_look_input_block(idle_upd, 0);
			}

			Sleep(2);
			continue;
		}

		if (!bim || (DWORD)(now - bound_at) > 100) {
			bim = rr_sent_look_bind(&rot);
			if (spin) {
				rr_local_rotation_models(&local_rot, &local_rot2);
			} else {
				local_rot = 0;
				local_rot2 = 0;
			}

			look_rot_upd = (spin && self && rot) ? rr_look_rotation_updater(rot) : 0;
			if (redirect_upd && redirect_upd != look_rot_upd)
				redirect_upd = 0;

			if (spin && bim) {
				look_upd = rr_look_input_updater(bim, rot);
				int blocked = look_upd && rr_look_input_blocked(look_upd);
				if (look_upd && !blocked && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000))
					blocked = rr_look_input_block(look_upd, 1);

				InterlockedExchange(&g_sp_look_block, blocked);
			}

			if (spin && rot && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) {
				int m = sp_quat_probe(rot);
				if (m)
					sp_quat_mode = m;

				InterlockedExchange(&g_sp_quat_mode, sp_quat_mode);
			}

			if (self && !InterlockedCompareExchange(&g_sp_patch_fail, 0, 0) && !sp_patch_apply())
				InterlockedExchange(&g_sp_patch_fail, 1);

			bound_at = now;
			InterlockedExchange(&g_sa_bound, bim ? 1 : 0);
			if (!bim) {
				Sleep(5);
				continue;
			}
		}

		if (mode == SA_AIM) {
			LONG64 bits = InterlockedCompareExchange64(&g_sa_look_bits, 0, 0);
			LONG y = (LONG)(uint32_t)bits;
			LONG p = (LONG)(uint32_t)(bits >> 32);
			LONG sim = InterlockedCompareExchange(&g_sa_sim_offset_ms, 0, 0);
			float yaw;
			float pitch;
			memcpy(&yaw, &y, sizeof(yaw));
			memcpy(&pitch, &p, sizeof(pitch));
			if (rr_write_sent_look_at(bim, yaw, pitch, (n & 3) == 0, (int)sim)) {
				InterlockedIncrement(&g_sa_writes);
				if ((n & 3) == 2)
					rr_write_shot_look_offset(bim, 0);
			} else {
				InterlockedIncrement(&g_sa_fails);
				bim = 0;
			}

			n++;
		} else if (mode == SA_SPIN) {
			float dt = sp_phase_at ? (float)(now - sp_phase_at) * 0.001f : 0.0f;
			sp_phase_at = now;
			if (dt > 0.1f)
				dt = 0.1f;

			sp_phase += (float)g_cfg.sp_speed * (3.14159265f / 180.0f) * dt;
			while (sp_phase > 3.14159265f)
				sp_phase -= 6.2831853f;

			float yaw = sp_phase;
			float pitch = (float)g_cfg.sp_pitch * (3.14159265f / 180.0f);
			int shooting = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
			if (look_upd) {
				int blocked = InterlockedCompareExchange(&g_sp_look_block, 0, 0) != 0;
				if (shooting && blocked && rr_look_input_block(look_upd, 0))
					InterlockedExchange(&g_sp_look_block, 0);
				else if (!shooting && !blocked && rr_look_input_block(look_upd, 1))
					InterlockedExchange(&g_sp_look_block, 1);
			}

			if (self && look_rot_upd && local_rot && local_rot2 && local_rot != local_rot2) {
				if (shooting) {
					if (redirect_upd && rr_look_rotation_redirect(redirect_upd, redirect_to, redirect_from))
						redirect_upd = 0;
				} else if (!redirect_upd && rr_look_rotation_redirect(look_rot_upd, local_rot, local_rot2)) {
					redirect_upd = look_rot_upd;
					redirect_from = local_rot;
					redirect_to = local_rot2;
				}
			}

			if (!shooting) {
				if (rr_write_sent_look_at(bim, yaw, pitch, 1, 0)) {
					InterlockedIncrement(&g_sp_writes);
				} else {
					InterlockedIncrement(&g_sa_fails);
					bim = 0;
				}

				if (self && local_rot) {
					float deg = sp_phase * (180.0f / 3.14159265f);
					if (rr_write(local_rot + RR_OFF_CRM_YAW, &deg, sizeof(deg)) &&
						rr_write(local_rot + RR_OFF_CRM_LOOK_YAW, &deg, sizeof(deg))) {
						InterlockedIncrement(&g_sp_self_writes);
						if (sp_quat_mode) {
							float q[4];
							sp_look_quat(sp_phase, sp_quat_mode == 1 ? pitch : -pitch, q);
							rr_write(local_rot + RR_OFF_CRM_LOOK_ROT, q, sizeof(q));
						}
					} else {
						local_rot = 0;
					}
				}
			}

			n++;
		} else {
			if ((DWORD)(now - last_restore) >= 4) {
				float yaw;
				float pitch;
				last_restore = now;
				if (rot && rr_read_rot_input(rot, &yaw, &pitch)) {
					if (rr_write_sent_look_at(bim, yaw, pitch, 1, 0)) {
						InterlockedIncrement(&g_sa_writes);
					} else {
						InterlockedIncrement(&g_sa_fails);
						bim = 0;
					}
				}
			}

			Sleep(1);
		}
	}

	if (look_upd)
		rr_look_input_block(look_upd, 0);

	InterlockedExchange(&g_sp_look_block, 0);
	if (redirect_upd)
		rr_look_rotation_redirect(redirect_upd, redirect_to, redirect_from);

	sp_patch_restore();
	timeEndPeriod(1);
	return 0;
}

static int aa_key_active() {
	static int toggled;
	static int was_down;
	if (!g_cfg.aa_on || !g_cfg.aa_key) {
		toggled = 0;
		was_down = 0;
		return 0;
	}

	int down = (GetAsyncKeyState(g_cfg.aa_key) & 0x8000) != 0;
	if (g_cfg.aa_key_mode == 0) {
		was_down = down;
		toggled = 0;
		return down;
	}

	if (down && !was_down && !g_cfg.menu_open)
		toggled = !toggled;

	was_down = down;
	return toggled;
}

int aa_clear_path(rr_v3 start, rr_v3 end) {
	return rr_los_check(start, end) != RR_LOS_BLOCKED;
}

static void aa_tick_ex(const rr_player* players, int nplayers, const rr_camera* cam,
	unsigned snapshot_seq, DWORD snapshot_at) {
	static DWORD last_update;
	static uint64_t locked_addr;
	static int32_t locked_id;
	static uint64_t rot_cache;
	static DWORD rot_at;
	static uint64_t hum_addr;
	static DWORD hum_since;
	static rr_aim_motion aim_motion;
	static uint64_t motion_addr;
	static unsigned skip_held;
	static unsigned skip_gate;
	static unsigned skip_pick;
	static unsigned skip_bind;
	static unsigned skip_step;
	static unsigned skip_hum;
	static unsigned writes;
	static unsigned write_fails;
	(void)snapshot_seq;

	DWORD now = timeGetTime();
	int held = aa_key_active() && !rr_camera_far_held();
#ifdef RR_DIAG_LOG
	static DWORD last_diag;
	if (g_cfg.aa_on && now - last_diag > 500) {
		uint64_t drot = 0;
		float dyaw = 0.0f;
		float dpitch = 0.0f;
		last_diag = now;
		uint64_t dbim = rr_sent_look_bind(&drot);
		int dread = drot && rr_read_rot_input(drot, &dyaw, &dpitch);
		skip_held = 0;
		skip_gate = 0;
		skip_pick = 0;
		skip_bind = 0;
		skip_step = 0;
		skip_hum = 0;
		writes = 0;
		write_fails = 0;
	}
#endif
	if (!held) {
		skip_held++;
		locked_addr = 0;
		locked_id = 0;
		hum_addr = 0;
		motion_addr = 0;
		rr_aim_motion_reset(&aim_motion);
		g_cfg.telem_aim_addr = 0;
	}

	if (!held || g_cfg.menu_open || !game_focused() || !cam->valid || !nplayers || now - snapshot_at > 50) {
		if (held)
			skip_gate++;

		return;
	}

	DWORD elapsed = now - last_update;
	if (elapsed < 1)
		return;

	last_update = now;
	int group = g_cfg.aa_bone;
	RECT rc;
	int vw = g_sw;
	int vh = g_sh;
	if (g_hwnd && GetClientRect(g_hwnd, &rc)) {
		vw = rc.right;
		vh = rc.bottom;
	}

	if (!g_cfg.aa_sticky) {
		locked_addr = 0;
		locked_id = 0;
	}

	rr_aim_pick_result pick = rr_aim_pick(players, nplayers, cam, vw, vh, &g_cfg,
		locked_addr, locked_id, g_cfg.aa_los_on ? aa_clear_path : nullptr);
	if (!pick.player && locked_addr) {
		locked_addr = 0;
		locked_id = 0;
		pick = rr_aim_pick(players, nplayers, cam, vw, vh, &g_cfg,
			0, 0, g_cfg.aa_los_on ? aa_clear_path : nullptr);
	}

	if (!pick.player) {
		g_cfg.telem_aim_addr = 0;
		skip_pick++;
		return;
	}

	const rr_player* p = pick.player;
	rr_v3 aim_point = pick.point;
	rr_v3 head;
	if (group == RR_AIM_HEAD && rr_aim_head_center(p, &head))
		aim_point = head;

	locked_addr = p->addr;
	locked_id = p->id;
	g_cfg.telem_aim_point[0] = aim_point.x;
	g_cfg.telem_aim_point[1] = aim_point.y;
	g_cfg.telem_aim_point[2] = aim_point.z;
	g_cfg.telem_aim_addr = p->addr;
	if (hum_addr != p->addr) {
		hum_addr = p->addr;
		hum_since = now;
	}

	int retarget = motion_addr != p->addr;
	motion_addr = p->addr;

	float cur_yaw;
	float cur_pitch;
	float tgt_yaw;
	float tgt_pitch;
	rr_v3 dir = { aim_point.x - cam->pos.x, aim_point.y - cam->pos.y, aim_point.z - cam->pos.z };
	if (!rot_cache || (DWORD)(now - rot_at) > 100) {
		rr_sent_look_bind(&rot_cache);
		rot_at = now;
	}

	if (!rot_cache || !look_from_dir(dir, &tgt_yaw, &tgt_pitch) || !rr_read_rot_input(rot_cache, &cur_yaw, &cur_pitch)) {
		rot_cache = 0;
		skip_bind++;
		return;
	}

	float new_yaw = tgt_yaw;
	float new_pitch = tgt_pitch;
	if (g_cfg.aa_mode == RR_AIM_MODE_ADAPTIVE) {
		if (!rr_aim_motion_step(&aim_motion, cur_yaw, cur_pitch, &new_yaw, &new_pitch, g_cfg.aa_speed, now, retarget)) {
			skip_step++;
			return;
		}
	} else {
		rr_aim_motion_reset(&aim_motion);
		if (!rr_aim_linear_step(cur_yaw, cur_pitch, &new_yaw, &new_pitch, g_cfg.aa_speed)) {
			skip_step++;
			return;
		}
	}

	if (g_cfg.aa_hum_on && !rr_aim_humanize(cur_yaw, cur_pitch, &new_yaw, &new_pitch, now - hum_since,
		g_cfg.aa_hum_delay, g_cfg.aa_hum_ramp, g_cfg.aa_hum_turn, elapsed)) {
		rr_aim_motion_reset(&aim_motion);
		skip_hum++;
		return;
	}

	if (rr_write_rot_input(rot_cache, new_yaw, new_pitch)) {
		writes++;
	} else {
		rot_cache = 0;
		write_fails++;
	}
}

static void overlay_exit(int code) {
	config_save();
	ExitProcess((UINT)code);
}

static int wait_for_game_frame(DWORD max_ms) {
	static unsigned char last[28];
	unsigned char cur[28];
	DWORD start = timeGetTime();
	for (;;) {
		if (!game_camera_stamp(cur))
			return 0;

		if (memcmp(cur, last, sizeof(cur)) != 0) {
			memcpy(last, cur, sizeof(cur));
			return 1;
		}

		if ((DWORD)(timeGetTime() - start) >= max_ms)
			return 0;

		Sleep(1);
	}
}

static DWORD WINAPI read_thread(LPVOID p) {
	(void)p;
	esp_ensure_winmm();
	timeBeginPeriod(1);
	int tick = 0;
	int dead_ticks = 0;
	int game_gone = 0;
	DWORD rate_t0 = 0;
	int rate_n = 0;
	int last_hz = 0;
	static rr_player tmp[RR_MAX_PLAYERS];
	if (g_rr_pid != 0)
		game_init();

	for (;;) {
		if (g_rr_pid == 0) {
			if (rr_drv_open())
				rr_attach(g_exe);

			if (g_rr_pid)
				game_init();
		}

		if (InterlockedCompareExchange(&g_quit, 0, 0))
			break;

		rr_camera cam = {};
		int n = 0;
		int synced = wait_for_game_frame(8);

		__try {
			n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			n = 0;
		}

		game_note_snapshot(n, cam.valid);
		if (g_cfg.mp_on) {
			RECT client_rc;
			int map_w = g_sw;
			int map_h = g_sh;
			if (g_hwnd && GetClientRect(g_hwnd, &client_rc)) {
				map_w = client_rc.right;
				map_h = client_rc.bottom;
			}

			game_map_update(map_w, map_h);
		}

		DWORD finished = timeGetTime();
		if (!rate_t0)
			rate_t0 = finished;

		++rate_n;
		if (finished - rate_t0 >= 1000) {
			last_hz = (int)((rate_n * 1000u) / (finished - rate_t0));
			rate_n = 0;
			rate_t0 = finished;
		}

		if (InterlockedExchange(&g_rescan_now, 0) && !game_discovery_active()) {
			game_init();
			n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
		}

		for (int i = 0; i < n; ++i) {
			rr_player* q = &tmp[i];
			char label[RR_FRIEND_NAME_MAX];
			q->is_friend = 0;
			if (q->is_loot || q->is_vehicle || q->local || q->public_id <= 0)
				continue;

			if (!rr_friends_label(q->public_id, label, sizeof(label)))
				continue;

			q->is_friend = 1;
			if (q->name[0] && !q->name_is_label) {
				if (!label[0])
					rr_friends_set_label(q->public_id, q->name);
			} else if (label[0]) {
				snprintf(q->name, sizeof(q->name), "%s", label);
				q->name_is_label = 1;
			}
		}

		if ((tick % 20) == 0) {
			uint8_t mz[2];
			uint64_t img = rr_image_base();
			if (img && rr_read(img, mz, sizeof(mz))) {
				dead_ticks = 0;
			} else if (++dead_ticks >= 3) {
				dead_ticks = 0;
				game_reattach_reset();
				if (rr_attach(g_exe)) {
					game_init();
					n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
				} else {
					g_rr_pid = 0;
				}
			}
		}

		if ((tick % 240) == 0 && g_rr_pid) {
			if (rr_process_visible(g_rr_pid) == 0) {
				if (++game_gone >= 2) {
					overlay_exit(0);
				}
			} else {
				game_gone = 0;
			}
		}

		if (!game_discovery_active() && (tick % 40) == 0 && (n == 0 || game_world_addr() == 0)) {
			game_init();
			n = game_snapshot(tmp, RR_MAX_PLAYERS, &cam);
		}

		EnterCriticalSection(&g_cs);
		int back = g_front ^ 1;
		memcpy(g_buf[back], tmp, sizeof(rr_player) * (size_t)n);
		g_nbuf[back] = n;
		g_cam[back] = cam;
		g_front = back;
		++g_snapshot_seq;
		g_snapshot_at = timeGetTime();
		unsigned pub_seq = g_snapshot_seq;
		DWORD pub_at = g_snapshot_at;
		LeaveCriticalSection(&g_cs);

		if (n > 0) {
			__try {
				aa_tick_ex(tmp, n, &cam, pub_seq, pub_at);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
			}
		}

		if (synced && n > 0 && g_hwnd && !g_cfg.menu_open &&
			!InterlockedCompareExchange(&g_repaint_pending, 0, 0) && gpu_frame_ready()) {
			InterlockedExchange(&g_repaint_pending, 1);
			if (!PostMessageW(g_hwnd, WM_APP + 1, 0, 0))
				InterlockedExchange(&g_repaint_pending, 0);
		}

		if (n > 0 && !g_cfg.menu_open)
			g_show_footer = 0;

		if ((tick % 250) == 0) {
			char st[192];
			game_status(st, sizeof(st));
			EnterCriticalSection(&g_cs);
			snprintf(g_status, sizeof(g_status), "%s players=%d", st, n);
			LeaveCriticalSection(&g_cs);
			g_cfg.telem_game_pid = (int)g_rr_pid;
		}

		tick++;
		static HANDLE tick_timer;
		if (!tick_timer) {
			tick_timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS);
			if (!tick_timer)
				tick_timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);

			LARGE_INTEGER due;
			due.QuadPart = -10000;
			SetWaitableTimer(tick_timer, &due, 1, nullptr, nullptr, FALSE);
		}

		WaitForSingleObject(tick_timer, synced ? 1 : 4);
	}

	timeEndPeriod(1);
	return 0;
}

static uint64_t frame_signature() {
	uint64_t h = 1469598103934665603ULL;
#define MIXB(v) do { uint32_t b_; memcpy(&b_, &(v), 4); h ^= b_; h *= 1099511628211ULL; } while (0)
#define MIX(v)  do { h ^= (uint64_t)(v); h *= 1099511628211ULL; } while (0)
	MIX(g_nrender);
	{
		int f = game_focused();
		MIX(f);
	}

	MIXB(g_rcam.pos.x); MIXB(g_rcam.pos.y); MIXB(g_rcam.pos.z);
	MIXB(g_rcam.fwd.x); MIXB(g_rcam.fwd.y); MIXB(g_rcam.fwd.z);
	MIXB(g_rcam.right.x); MIXB(g_rcam.right.y); MIXB(g_rcam.right.z);
	MIXB(g_rcam.up.x); MIXB(g_rcam.up.y); MIXB(g_rcam.up.z); MIXB(g_rcam.fov);
	MIXB(g_rcam.rot.x); MIXB(g_rcam.rot.y); MIXB(g_rcam.rot.z); MIXB(g_rcam.rot.w);
	MIX(g_cfg.enabled); MIX(g_cfg.show_box); MIX(g_cfg.show_name); MIX(g_cfg.show_distance);
	MIX(g_cfg.show_role); MIX(g_cfg.friends_hide); MIX(g_cfg.role_place); MIX(g_cfg.name_place);
	MIX(g_cfg.weapon_place); MIX(g_cfg.distance_place); MIX(g_cfg.crouch_place); MIX(g_cfg.health_place);
	MIX(g_cfg.show_head); MIX(g_cfg.show_self); MIX(g_cfg.show_skeleton); MIX(g_cfg.show_weapon);
	MIX(g_cfg.show_crouch); MIX(g_cfg.show_health); MIX(g_cfg.show_vehicle_markers);
	MIX(g_cfg.show_vehicle_occupants); MIX(g_cfg.cham_on);
	MIX(g_cfg.radar_on); MIX(g_cfg.radar_range); MIX(g_cfg.radar_world);
	MIX(g_cfg.show_containers); MIX(g_cfg.show_doors); MIX(g_cfg.show_dropped_loot);
	MIX(g_cfg.show_vehicle_loot); MIX(g_cfg.line_w); MIX(g_cfg.aa_on); MIX(g_cfg.aa_fov_px);
	MIX(g_cfg.sa_on); MIX(g_cfg.sa_fov_px); MIX(g_cfg.fc_on); MIX(g_cfg.menu_open);
	MIX(g_cfg.max_distance); MIX(g_cfg.skel_distance);
	MIX(g_cfg.los_on); MIX(g_cfg.show_snapline); MIX(g_cfg.show_plots);
	MIX(g_cfg.show_health_bar); MIX(g_cfg.bar_place); MIX(g_cfg.faction_colors);
	MIX(g_cfg.cham_style); MIX(g_cfg.cham_opacity); MIX(g_cfg.cham_outline);
	MIX(g_cfg.cham_outline_px); MIX(g_cfg.cham_rim);
	for (int ci = 0; ci < BR_COLOR_COUNT; ++ci)
		MIX(((unsigned)g_cfg.color[ci].rgb[0] << 16) | ((unsigned)g_cfg.color[ci].rgb[1] << 8) | g_cfg.color[ci].rgb[2]);

	MIX(g_cfg.show_clan); MIX(g_cfg.show_police);
	MIX(g_cfg.show_loot); MIX(g_cfg.show_loot_nodes);
	MIX(g_cfg.loot_tier_none); MIX(g_cfg.loot_tier_common); MIX(g_cfg.loot_tier_uncommon);
	MIX(g_cfg.loot_tier_rare); MIX(g_cfg.loot_tier_epic); MIX(g_cfg.loot_tier_legendary); MIX(g_cfg.loot_tier_exotic);
	int lim = g_nrender;
	for (int i = 0; i < lim; i++) {
		const rr_player* p = &g_render[i];
		MIXB(p->pos.x); MIXB(p->pos.y); MIXB(p->pos.z);
		MIXB(p->head.x); MIXB(p->head.y); MIXB(p->head.z);
		MIXB(p->dist);
		MIX(p->relationships); MIX(p->full_rig); MIX(p->is_friend);
		if (g_cfg.radar_on && p->local)
			MIXB(p->rot_yaw);

		MIX(p->id); MIX(p->local); MIX(p->hidden_in_object); MIX(p->dead);
		MIX(p->crouch); MIX(p->health); MIX(p->max_health); MIX(p->is_vehicle);
		MIX(p->is_loot); MIX(p->loot_rarity); MIX(p->occupants); MIX(p->occupants_known);
		if (g_cfg.cham_on) {
			MIX(p->cham_valid);
			MIX(p->cham_rig);
			if (p->cham_valid) {
				for (int j = 0; j < RR_CHAM_BONES; ++j) {
					for (int k = 0; k < 12; ++k)
						MIXB(p->cham_skin[j][k]);
				}
			}
		}

		for (size_t j = 0; j < sizeof(p->name); ++j)
			MIX((unsigned char)p->name[j]);

		for (size_t j = 0; j < sizeof(p->weapon); ++j)
			MIX((unsigned char)p->weapon[j]);

		for (size_t j = 0; j < sizeof(p->role); ++j)
			MIX((unsigned char)p->role[j]);

		if ((g_cfg.show_skeleton || g_cfg.cham_on) && p->nbones > 0 && p->nbones <= RR_MAX_BONES) {
			MIX(p->nbones);
			for (int k = 0; k < p->nbones; ++k) {
				MIXB(p->bone[k][0]);
				MIXB(p->bone[k][1]);
				MIXB(p->bone[k][2]);
			}
		}
	}

#undef MIX
#undef MIXB
	return h;
}

static int key_pressed(int vk, int* was) {
	int down = (GetAsyncKeyState(vk) & 0x8000) != 0;
	int hit = down && !*was;
	*was = down;
	return hit;
}

static DWORD WINAPI render_thread(LPVOID p) {
	(void)p;
	esp_ensure_winmm();
	timeBeginPeriod(1);
	int k_menu = 0;
	int affinity_applied = -1;
	uint64_t last_sig = 0;
	DWORD last_post = 0;

	for (;;) {
		if (InterlockedCompareExchange(&g_quit, 0, 0))
			break;

		if (!(GetAsyncKeyState(menu_key()) & 0x8000))
			InterlockedExchange(&g_hk_armed[1], 1);

		if (key_pressed(menu_key(), &k_menu))
			hk_deliver(1, "poll");

		if (g_cfg.streamproof != affinity_applied) {
			affinity_applied = g_cfg.streamproof;
			if (g_hwnd)
				PostMessageW(g_hwnd, WM_APP + 4, (WPARAM)affinity_applied, 0);
		}

		EnterCriticalSection(&g_cs);
		g_nrender = g_nbuf[g_front];
		memcpy(g_render, g_buf[g_front], sizeof(rr_player) * (size_t)g_nrender);
		g_rcam = g_cam[g_front];
		DWORD snapshot_at = g_snapshot_at;
		g_status[sizeof(g_status) - 1] = 0;
		LeaveCriticalSection(&g_cs);

		__try { sa_tick(snapshot_at); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { sp_tick(); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { tb_tick(snapshot_at); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { fc_tick(timeGetTime()); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}

		__try { fr_tick(); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}

		__try { sk_tick(timeGetTime()); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { vs_tick(timeGetTime()); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { ul_tick(timeGetTime()); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { am_tick(timeGetTime()); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}
		__try { os_tick(timeGetTime()); }
		__except (EXCEPTION_EXECUTE_HANDLER) {}

		DWORD now = timeGetTime();
		int period = g_cfg.menu_open ? 16 : 6;
		if (g_nrender == 0)
			period = 200;

		if (g_hwnd && now - last_post >= (DWORD)period &&
			!InterlockedCompareExchange(&g_repaint_pending, 0, 0)) {
			uint64_t sig = frame_signature();
			if ((sig != last_sig || now - last_post > 500 ||
				InterlockedCompareExchange(&g_present_retry, 0, 0)) && gpu_frame_ready()) {
				InterlockedExchange(&g_repaint_pending, 1);
				if (PostMessageW(g_hwnd, WM_APP + 1, 0, 0)) {
					last_sig = sig;
					last_post = now;
				} else {
					InterlockedExchange(&g_repaint_pending, 0);
				}
			}
		}

		Sleep(g_nrender > 0 ? 4 : 48);
	}

	timeEndPeriod(1);
	return 0;
}

static LRESULT CALLBACK overlay_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
	switch (m) {
	case WM_TIMER:
		if (w == 18)
			sync_game_window();

		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	case WM_ERASEBKGND:
		return 1;
	case WM_ACTIVATE:
	case WM_SETFOCUS:
		InterlockedExchange(&g_rescan_now, 1);
		return 0;
	case WM_MOUSEACTIVATE:
		return MA_NOACTIVATE;
	case WM_NCHITTEST:
		return HTTRANSPARENT;
	case WM_APP + 1:
		InvalidateRect(h, nullptr, FALSE);
		return 0;
	case WM_HOTKEY:
		hk_deliver((int)w, "hotkey");
		return 0;
	case WM_APP + 2:
		hk_deliver((int)w, "hook");
		return 0;
	case WM_APP + 3:
		hk_release((int)w);
		return 0;
	case WM_APP + 4: {
		BOOL ok = SetWindowDisplayAffinity(h, w ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
		return 0;
	}
	case WM_INPUT: {
		static BYTE buf[128];
		UINT size = sizeof(buf);
		if (GetRawInputData((HRAWINPUT)l, RID_INPUT, buf, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1) {
			RAWINPUT* ri = (RAWINPUT*)buf;
			if (ri->header.dwType == RIM_TYPEKEYBOARD) {
				const RAWKEYBOARD* kb = &ri->data.keyboard;
				int id = vk_to_id((int)kb->VKey);
				if (id && (kb->Flags & RI_KEY_BREAK))
					hk_release(id);
				else if (id)
					hk_deliver(id, "raw");
			}
		}

		return DefWindowProcW(h, m, w, l);
	}
	case WM_PAINT: {
		PAINTSTRUCT ps;
		static rr_player paint_players[RR_MAX_PLAYERS];
		EnterCriticalSection(&g_cs);
		int paint_count = g_nrender;
		if (paint_count < 0)
			paint_count = 0;

		if (paint_count > RR_MAX_PLAYERS)
			paint_count = RR_MAX_PLAYERS;

		memcpy(paint_players, g_render, sizeof(rr_player) * (size_t)paint_count);
		rr_camera paint_camera = g_rcam;
		LeaveCriticalSection(&g_cs);

		BeginPaint(h, &ps);
		RECT rc;
		GetClientRect(h, &rc);
		int vw = rc.right - rc.left;
		int vh = rc.bottom - rc.top;
		if (vw > 0 && vh > 0) {
			if (!g_gpu_ready && !gpu_init(h, vw, vh)) {
				MessageBoxA(nullptr, "GPU backend unavailable (D3D11/DComp)",
					"RobRun", 0);
				EndPaint(h, &ps);
				InterlockedExchange(&g_repaint_pending, 0);
				return 0;
			}

			gpu_size(vw, vh);
			int visible = game_focused();
			__try {
				gpu_begin();
				if (visible) {
					__try { draw_esp(paint_players, paint_count, &paint_camera, vw, vh); }
					__except (EXCEPTION_EXECUTE_HANDLER) { }
					__try { rr_hud_draw_watermark(vw, vh, g_cfg.wm_top); }
					__except (EXCEPTION_EXECUTE_HANDLER) { }

					if (g_show_footer) {
						gpu_font(11.0f);
						char line[256];
						snprintf(line, sizeof(line), "ROB RUN  %s", g_status);
						r_text(12.0f, (float)vh - 18.0f, line, RARGB(170, 170, 170, 170), RT_LEFT | RT_OUTLINE);
					}
				}

				InterlockedExchange(&g_present_retry, !gpu_present());
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				InterlockedExchange(&g_present_retry, 1);
			}
		}

		EndPaint(h, &ps);
		InterlockedExchange(&g_repaint_pending, 0);
		return 0;
	}
	default:
		break;
	}

	return DefWindowProcW(h, m, w, l);
}

int rr_radar_copy(rr_radar_ent* out, int max, unsigned* seq) {
	if (!out || max <= 0 || !InterlockedCompareExchange(&g_cs_ready, 0, 0))
		return 0;

	EnterCriticalSection(&g_cs);
	const rr_player* src = g_buf[g_front];
	int count = g_nbuf[g_front];
	if (count < 0)
		count = 0;

	if (count > RR_MAX_PLAYERS)
		count = RR_MAX_PLAYERS;

	if (seq)
		*seq = g_snapshot_seq;

	int n = 0;
	for (int i = 0; i < count && n < max; ++i) {
		const rr_player* p = &src[i];
		if (!p->valid || p->is_loot)
			continue;

		if (p->local && p->local != RR_LOCAL_CONFIRMED)
			continue;

		rr_radar_ent* e = &out[n++];
		e->id = p->id;
		e->x = p->pos.x;
		e->y = p->pos.y;
		e->z = p->pos.z;
		e->yaw = p->rot_yaw;
		e->dist = p->dist;
		e->dead = p->dead != 0;
		e->local = p->local == RR_LOCAL_CONFIRMED;
		e->is_friend = p->is_friend != 0;
		e->is_vehicle = p->is_vehicle != 0;
		memcpy(e->name, p->name, sizeof(e->name));
		e->name[sizeof(e->name) - 1] = 0;
		memcpy(e->role, p->role, sizeof(e->role));
		e->role[sizeof(e->role) - 1] = 0;
	}

	LeaveCriticalSection(&g_cs);
	return n;
}

int esp_run(HINSTANCE inst, int mode_menu, const char* exe_name) {
	LoadLibraryW(L"user32.dll");
	esp_ensure_winmm();
	if (exe_name && exe_name[0])
		snprintf(g_exe, sizeof(g_exe), "%s", exe_name);

	g_sw = GetSystemMetrics(SM_CXSCREEN);
	g_sh = GetSystemMetrics(SM_CYSCREEN);
	InitializeCriticalSection(&g_cs);
	InterlockedExchange(&g_cs_ready, 1);
	config_init();
	config_load();

	if (!mode_menu) {
		if (!rr_drv_open()) {
			MessageBoxA(nullptr, "Memory backend unavailable", "RobRun", 0);
			return 2;
		}

		if (!rr_attach(g_exe)) {
			MessageBoxA(nullptr, "ROB RUN is not running", "RobRun", 0);
			return 1;
		}

		g_show_footer = 1;
		snprintf(g_status, sizeof(g_status), "starting - discovering world...");
	}

	rr_friends_init();
	br_set_menu_visible(mode_menu ? 1 : 0);
	br_start_menu();

	const std::wstring overlay_cls = L"RR_Overlay";
	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = overlay_proc;
	wc.hInstance = inst;
	wc.lpszClassName = overlay_cls.c_str();
	wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
	RegisterClassExW(&wc);

	g_hwnd = CreateWindowExW(
		WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
		WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
		overlay_cls.c_str(), L"RobRun", WS_POPUP | WS_VISIBLE,
		0, 0, g_sw, g_sh, nullptr, nullptr, inst, nullptr);
	if (!g_hwnd)
		return 4;

	SetLayeredWindowAttributes(g_hwnd, 0, 255, LWA_ALPHA);
	g_kb_hook = SetWindowsHookExW(WH_KEYBOARD_LL, kb_hook_proc, GetModuleHandleW(nullptr), 0);
	if (!mode_menu) {
		sync_game_window();
		SetTimer(g_hwnd, 18, 500, nullptr);
	}

	(void)raw_input_on();

	if (!mode_menu)
		rr_los_start();

	if (!mode_menu) {
		HANDLE th = CreateThread(nullptr, 0, read_thread, nullptr, 0, nullptr);
		if (th)
			CloseHandle(th);

		HANDLE rt = CreateThread(nullptr, 0, render_thread, nullptr, 0, nullptr);
		if (rt)
			CloseHandle(rt);
	}

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0)) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	InterlockedExchange(&g_quit, 1);
	InterlockedExchange(&g_sp_active, 0);
	if (!mode_menu) {
		if (g_sa_writer_thread)
			WaitForSingleObject(g_sa_writer_thread, 500);

		sp_patch_restore();
		fc_wait_writer_idle();
		rr_freecam_bind(0);
		sk_reset();
		vs_reset();
		ul_reset();
		os_reset();
		am_reset();
	}

	br_stop_menu();
	config_save();
	rr_los_stop();
	rr_drv_close();
	gpu_shutdown();
	if (g_kb_hook) {
		UnhookWindowsHookEx(g_kb_hook);
		g_kb_hook = nullptr;
	}

	DeleteCriticalSection(&g_cs);
	return 0;
}

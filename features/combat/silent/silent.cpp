#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "config/config.hpp"
#include "features/combat/aim/aim.hpp"
#include "features/combat/silent/silent.hpp"
#include "game/game.hpp"
#include "math/math.hpp"
#include "mem/mem.hpp"
#include "sdk/sdk-offsets.hpp"
#include "shared/shared.hpp"

#define RR_AIM_CAM_ITEMS_MAX 16
#define SA_RIG_MAX           ((RR_AIM_CAM_ITEMS_MAX * 2 + 2) * 2)

static rr_tripod_desc g_sa_rigs[SA_RIG_MAX];
static int g_sa_nrigs;
static int g_sa_naim;
static DWORD g_sa_rigs_at;

static DWORD silent_time_ms() {
	static volatile LONG winmm_loaded = 0;
	if (!InterlockedCompareExchange(&winmm_loaded, 0, 0)) {
		LoadLibraryW(L"winmm.dll");
		InterlockedExchange(&winmm_loaded, 1);
	}

	return timeGetTime();
}

static float sa_dot(rr_v3 a, rr_v3 b) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static int sa_unit(rr_v3 v) {
	float l = sa_dot(v, v);
	return std::isfinite(l) && l > 0.9f && l < 1.1f;
}

static rr_v3 sa_tripod_camera(rr_v3 pivot, const rr_tripod_desc* t, float yaw, float pitch) {
	rr_v3 fwd;
	rr_v3 right;
	rr_v3 up;
	rr_v3 c;
	float sy = sinf(yaw);
	float cy = cosf(yaw);
	fc_basis(yaw, pitch, &fwd, &right, &up);
	c.x = pivot.x + cy * t->shoulder.x + sy * t->shoulder.z + up.x * t->hand - fwd.x * t->distance;
	c.y = pivot.y + t->height + t->shoulder.y + up.y * t->hand - fwd.y * t->distance;
	c.z = pivot.z - sy * t->shoulder.x + cy * t->shoulder.z + up.z * t->hand - fwd.z * t->distance;
	return c;
}

static void sa_refresh_rigs(DWORD now) {
	rr_tripod_desc descs[RR_AIM_CAM_ITEMS_MAX * 2 + 2];
	if (g_sa_nrigs && (DWORD)(now - g_sa_rigs_at) < 200)
		return;

	g_sa_rigs_at = now;
	int n = rr_aim_tripod_descs(descs, RR_AIM_CAM_ITEMS_MAX * 2);
	g_sa_naim = n;
	n += rr_config_tripod_descs(descs + n);
	int k = 0;

	for (int i = 0; i < n && k + 2 <= SA_RIG_MAX; ++i) {
		g_sa_rigs[k] = descs[i];
		g_sa_rigs[k + 1] = descs[i];
		g_sa_rigs[k + 1].shoulder.x = -descs[i].shoulder.x;
		k += 2;
	}

	g_sa_nrigs = k;
}

static float sa_tripod_fit(const rr_camera* cam, rr_v3 pivot, const rr_tripod_desc* rigs, int nrigs, int* best) {
	float cy;
	float cp;
	float best_err = -1.0f;
	*best = -1;
	if (nrigs <= 0 || !look_from_dir(cam->fwd, &cy, &cp))
		return -1.0f;

	for (int i = 0; i < nrigs; ++i) {
		rr_v3 c = sa_tripod_camera(pivot, &rigs[i], cy, cp);
		float rx = cam->pos.x - c.x;
		float ry = cam->pos.y - c.y;
		float rz = cam->pos.z - c.z;
		float err = sqrtf(rx * rx + ry * ry + rz * rz);
		if (!std::isfinite(err) || err > 0.25f)
			continue;

		if (*best < 0 || err < best_err) {
			*best = i;
			best_err = err;
		}
	}

	return *best < 0 ? -1.0f : best_err;
}

static int sa_solve_tripod(const rr_camera* cam, rr_v3 pivot, rr_v3 target, const rr_tripod_desc* t,
	float* yaw, float* pitch, float* dcam_out) {
	rr_v3 c = cam->pos;
	rr_v3 dir = { target.x - c.x, target.y - c.y, target.z - c.z };
	if (!look_from_dir(dir, yaw, pitch))
		return 0;

	for (int i = 0; i < 6; ++i) {
		c = sa_tripod_camera(pivot, t, *yaw, *pitch);
		dir.x = target.x - c.x;
		dir.y = target.y - c.y;
		dir.z = target.z - c.z;
		if (!look_from_dir(dir, yaw, pitch))
			return 0;
	}

	if (dcam_out) {
		float dx = c.x - cam->pos.x;
		float dy = c.y - cam->pos.y;
		float dz = c.z - cam->pos.z;
		*dcam_out = sqrtf(dx * dx + dy * dy + dz * dz);
	}

	return 1;
}

static int sa_solve_rigid(const rr_camera* cam, rr_v3 pivot, rr_v3 target,
	float* yaw, float* pitch, rr_v3* tripod_out, float* dcam_out) {
	rr_v3 d = { cam->pos.x - pivot.x, cam->pos.y - pivot.y, cam->pos.z - pivot.z };
	rr_v3 fwd;
	rr_v3 right;
	rr_v3 up;
	float cy;
	float cp;
	if (!sa_unit(cam->fwd) || !sa_unit(cam->right) || !sa_unit(cam->up))
		return 0;

	if (!look_from_dir(cam->fwd, &cy, &cp))
		return 0;

	fc_basis(cy, cp, &fwd, &right, &up);
	if (sa_dot(right, cam->right) < 0.95f || sa_dot(up, cam->up) < 0.95f)
		return 0;

	float lx = sa_dot(d, cam->right);
	float ly = sa_dot(d, cam->up);
	float lz = sa_dot(d, cam->fwd);
	if (!std::isfinite(lx) || !std::isfinite(ly) || !std::isfinite(lz) || lx * lx + ly * ly + lz * lz > 36.0f)
		return 0;

	rr_v3 dir = { target.x - cam->pos.x, target.y - cam->pos.y, target.z - cam->pos.z };
	if (!look_from_dir(dir, yaw, pitch))
		return 0;

	rr_v3 c = cam->pos;

	for (int i = 0; i < 4; ++i) {
		fc_basis(*yaw, *pitch, &fwd, &right, &up);
		c.x = pivot.x + right.x * lx + up.x * ly + fwd.x * lz;
		c.y = pivot.y + right.y * lx + up.y * ly + fwd.y * lz;
		c.z = pivot.z + right.z * lx + up.z * ly + fwd.z * lz;
		dir.x = target.x - c.x;
		dir.y = target.y - c.y;
		dir.z = target.z - c.z;
		if (!look_from_dir(dir, yaw, pitch))
			return 0;
	}

	if (tripod_out) {
		tripod_out->x = lx;
		tripod_out->y = ly;
		tripod_out->z = lz;
	}

	if (dcam_out) {
		float dx = c.x - cam->pos.x;
		float dy = c.y - cam->pos.y;
		float dz = c.z - cam->pos.z;
		*dcam_out = sqrtf(dx * dx + dy * dy + dz * dz);
	}

	return 1;
}

static int sa_solve_look(const rr_camera* cam, rr_v3 pivot, rr_v3 target, DWORD now,
	float* yaw, float* pitch, rr_v3* tripod_out, float* dcam_out, float* fit_out, int* rig_out) {
	if (rig_out)
		*rig_out = -1;

	if (!cam->valid || !sa_unit(cam->fwd))
		return 0;

	sa_refresh_rigs(now);
	int best = -1;
	float fit = sa_tripod_fit(cam, pivot, g_sa_rigs, g_sa_nrigs, &best);
	if (fit_out)
		*fit_out = fit;

	if (best >= 0 && sa_solve_tripod(cam, pivot, target, &g_sa_rigs[best], yaw, pitch, dcam_out)) {
		if (rig_out)
			*rig_out = best;

		if (tripod_out) {
			tripod_out->x = g_sa_rigs[best].shoulder.x;
			tripod_out->y = g_sa_rigs[best].height + g_sa_rigs[best].shoulder.y;
			tripod_out->z = g_sa_rigs[best].distance;
		}

		return 2;
	}

	return sa_solve_rigid(cam, pivot, target, yaw, pitch, tripod_out, dcam_out) ? 1 : 0;
}

void sa_tick(DWORD snapshot_at) {
	static uint64_t locked_addr;
	static int32_t locked_id;
	static DWORD last_diag;
	static DWORD restore_until;
	static int writer_started;
	static float want_yaw;
	static float want_pitch;
	static int have_target;
	static int corrected;
	static rr_v3 tripod;
	static float dcam;
	static float fit = -1.0f;
	static int rig = -1;
	static int lmb_was;
	static unsigned skip_held;
	static unsigned skip_gate;
	static unsigned skip_pick;
	static unsigned skip_solve;
	static unsigned ticks_aim;
	static float tgt_dist;
	static float tgt_px;

	DWORD now = silent_time_ms();
	int held = g_cfg.sa_on && (g_cfg.sa_always || (GetAsyncKeyState(g_cfg.sa_key) & 0x8000));
	int lmb = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	if (!writer_started) {
		writer_started = 1;
		g_sa_writer_thread = CreateThread(nullptr, 0, sa_writer, nullptr, 0, nullptr);
	}

	if (!held)
		locked_addr = 0;

	if (g_cfg.sa_on && lmb && !lmb_was) {
		float cur[2] = { 0.0f, 0.0f };
		float cy = 0.0f;
		float cp = 0.0f;
		uint64_t bim = rr_battle_input();
		int got = bim && rr_read(bim + RR_OFF_BIM_LOOK, cur, sizeof(cur));
		if (g_rcam.valid)
			look_from_dir(g_rcam.fwd, &cy, &cp);

	}

	lmb_was = lmb;
	if (g_cfg.sa_on && now - last_diag > 500) {
		float cur[2] = { 0.0f, 0.0f };
		float cy = 0.0f;
		float cp = 0.0f;
		uint64_t bim = rr_battle_input();
		int got = bim && rr_read(bim + RR_OFF_BIM_LOOK, cur, sizeof(cur));
		LONG writes = InterlockedExchange(&g_sa_writes, 0);
		LONG fails = InterlockedExchange(&g_sa_fails, 0);
		DWORD span = now - last_diag;
		last_diag = now;
		if (g_rcam.valid)
			look_from_dir(g_rcam.fwd, &cy, &cp);

		skip_held = 0;
		skip_gate = 0;
		skip_pick = 0;
		skip_solve = 0;
		ticks_aim = 0;
		if (held && g_sa_nrigs && fit < 0.0f) {
			const rr_player* self = nullptr;
			for (int i = 0; i < g_nrender && !self; ++i) {
				if (g_render[i].valid && !g_render[i].is_loot && !g_render[i].is_vehicle &&
					g_render[i].local == RR_LOCAL_CONFIRMED)
					self = &g_render[i];
			}

			if (self && g_rcam.valid && look_from_dir(g_rcam.fwd, &cy, &cp)) {
				char line[1024];
				int n = snprintf(line, sizeof(line),
					"rigs: pivot=%.2f,%.2f,%.2f cam=%.2f,%.2f,%.2f look=%.2f,%.2f",
					self->pos.x, self->pos.y, self->pos.z,
					g_rcam.pos.x, g_rcam.pos.y, g_rcam.pos.z, cy, cp);

				for (int i = 0; i < g_sa_nrigs && n > 0 && n < (int)sizeof(line) - 140; ++i) {
					rr_v3 c = sa_tripod_camera(self->pos, &g_sa_rigs[i], cy, cp);
					float rx = g_rcam.pos.x - c.x;
					float ry = g_rcam.pos.y - c.y;
					float rz = g_rcam.pos.z - c.z;
					if (rx * rx + ry * ry + rz * rz > 1.0f)
						continue;

					n += snprintf(line + n, sizeof(line) - (size_t)n,
						" | #%d H=%.2f s=%.2f,%.2f,%.2f hand=%.2f d=%.2f res=%.2f,%.2f,%.2f",
						i, g_sa_rigs[i].height,
						g_sa_rigs[i].shoulder.x, g_sa_rigs[i].shoulder.y, g_sa_rigs[i].shoulder.z,
						g_sa_rigs[i].hand, g_sa_rigs[i].distance, rx, ry, rz);
				}

			}
		}
	}

	if (!held)
		skip_held++;
	else if (g_cfg.menu_open || !game_focused() || !g_rcam.valid || !g_nrender || now - snapshot_at > 50)
		skip_gate++;

	if (!held || g_cfg.menu_open || !game_focused() || !g_rcam.valid || !g_nrender || now - snapshot_at > 50) {
		sa_publish(0, 0, now < restore_until ? SA_RESTORE : SA_IDLE);
		return;
	}

	br_config pickb = g_cfg;
	pickb.aa_fov_px = g_cfg.sa_fov_px;
	pickb.aa_bone = g_cfg.sa_bone;
	pickb.aa_dist = g_cfg.sa_dist;
	pickb.aa_target_vehicle = g_cfg.sa_target_vehicle;

	RECT rc;
	int vw = g_sw;
	int vh = g_sh;
	if (g_hwnd && GetClientRect(g_hwnd, &rc)) {
		vw = rc.right;
		vh = rc.bottom;
	}

	rr_aim_pick_result pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, &pickb,
		locked_addr, locked_id, g_cfg.sa_los_on ? aa_clear_path : nullptr);
	if (!pick.player && locked_addr) {
		locked_addr = 0;
		locked_id = 0;
		pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, &pickb,
			0, 0, g_cfg.sa_los_on ? aa_clear_path : nullptr);
	}

	if (!pick.player && g_cfg.sa_los_on)
		pick = rr_aim_pick(g_render, g_nrender, &g_rcam, vw, vh, &pickb, 0, 0, nullptr);

	if (!pick.player) {
		have_target = 0;
		skip_pick++;
		sa_publish(0, 0, now < restore_until ? SA_RESTORE : SA_IDLE);
		return;
	}

	locked_addr = pick.player->addr;
	locked_id = pick.player->id;
	tgt_dist = pick.player->dist;
	tgt_px = sqrtf(pick.dx * pick.dx + pick.dy * pick.dy);
	ticks_aim++;

	rr_v3 head;
	if (pickb.aa_bone == RR_AIM_HEAD && rr_aim_head_center(pick.player, &head))
		pick.point = head;

	const rr_player* t = pick.player;
	if (t->vel_valid && t->vel_age_ms < 80) {
		float lead = 0.035f;
		pick.point.x += t->vx * lead;
		pick.point.z += t->vz * lead;
	}

	static int miss_shot;
	static int lmb_prev;
	static int shot_prev;
	static unsigned rng;
	static rr_v3 miss_off;
	int lmb_now = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	int shot_now = rr_shot_event() == 1;
	if (!rng)
		rng = (unsigned)now | 1u;

	if ((lmb_now && !lmb_prev) || (shot_now && !shot_prev)) {
		rng ^= rng << 13;
		rng ^= rng >> 17;
		rng ^= rng << 5;
		unsigned roll = rng % 100u;
		miss_shot = g_cfg.sa_hit < 100 && (int)roll >= g_cfg.sa_hit;
		if (miss_shot) {
			rng ^= rng << 13;
			rng ^= rng >> 17;
			rng ^= rng << 5;
			float side = 0.7f + (float)(rng % 60u) * 0.01f;
			if (rng & 0x10000u)
				side = -side;

			rng ^= rng << 13;
			rng ^= rng >> 17;
			rng ^= rng << 5;
			float up = -0.2f + (float)(rng % 50u) * 0.01f;
			float fx = g_rcam.fwd.x;
			float fz = g_rcam.fwd.z;
			float fl = sqrtf(fx * fx + fz * fz);
			if (fl < 1e-4f) {
				fx = 1.0f;
				fz = 0.0f;
				fl = 1.0f;
			}

			miss_off.x = (fz / fl) * side;
			miss_off.y = up;
			miss_off.z = (-fx / fl) * side;
		}
	}

	lmb_prev = lmb_now;
	shot_prev = shot_now;
	if (miss_shot && g_cfg.sa_hit < 100) {
		pick.point.x += miss_off.x;
		pick.point.y += miss_off.y;
		pick.point.z += miss_off.z;
	}

	const rr_player* self = nullptr;
	for (int i = 0; i < g_nrender && !self; ++i) {
		if (g_render[i].valid && !g_render[i].is_loot && !g_render[i].is_vehicle &&
			g_render[i].local == RR_LOCAL_CONFIRMED)
			self = &g_render[i];
	}

	float yaw = 0.0f;
	float pitch = 0.0f;
	corrected = self ? sa_solve_look(&g_rcam, self->pos, pick.point, now, &yaw, &pitch, &tripod, &dcam, &fit, &rig) : 0;
	if (!corrected) {
		rr_v3 dir = { pick.point.x - g_rcam.pos.x, pick.point.y - g_rcam.pos.y, pick.point.z - g_rcam.pos.z };
		if (!look_from_dir(dir, &yaw, &pitch)) {
			skip_solve++;
			sa_publish(0, 0, now < restore_until ? SA_RESTORE : SA_IDLE);
			return;
		}
	}

	have_target = 1;
	want_yaw = yaw;
	want_pitch = pitch;
	restore_until = now + 250;
	LONG age = (LONG)(now - snapshot_at);
	if (age < 0)
		age = 0;

	if (age > 60)
		age = 60;

	InterlockedExchange(&g_sa_sim_offset_ms, age);
	sa_publish(yaw, pitch, SA_AIM);
}

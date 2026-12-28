#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "config/config.hpp"
#include "draw/draw.hpp"
#include "draw/loot-icons.hpp"
#include "features/visuals/los/los.hpp"
#include "game/body-joints.hpp"
#include "game/cham-model.hpp"
#include "game/game.hpp"
#include "game/plot-value.hpp"
#include "gpu/gpu.hpp"
#include "shared/shared.hpp"

#define CARD_ACCENT     RRGB(124, 92, 252)
#define CARD_PANEL      RARGB(236, 14, 14, 14)
#define CARD_BORDER     RARGB(255, 40, 40, 46)
#define CARD_TITLE      RRGB(240, 240, 242)
#define CARD_MUTED      RRGB(154, 154, 163)
#define PLOT_PANEL_W    292.0f
#define PLOT_PANEL_PAD  10.0f
#define PLOT_MONEY_COL  RRGB(111, 232, 145)
#define PLOT_WARN_COL   RRGB(255, 113, 149)
#define RR_MESH_MAX_VTX 40000

struct esp_label {
	const char* m_text;
	float m_size;
	RGBA m_color;
	int m_place;
	int m_outline;
	int m_order;
};

struct cham_visual_pose_state {
	uint64_t m_object;
	uint64_t m_rig;
	int32_t m_id;
	uint32_t m_sampled_at;
	uint32_t m_last_used;
	int m_crouch;
	int m_dead;
	int m_inveh;
	int m_full_rig;
	rr_v3 m_root;
	rr_v3 m_diag_delta;
	rr_v3 m_diag_bone;
	int m_diag_have_delta;
	int m_diag_have_bone;
	rr_v3 m_diag_shape[3];
	rr_v3 m_diag_shape_older[3];
	int m_diag_shape_count;
	rr_v3 m_anchors[RR_MAX_BONES + 2];
	float m_skin[RR_CHAM_BONES][12];
};

struct rr_mesh {
	const rr_cham_vertex* m_v;
	int m_nv;
	const unsigned short* m_tri;
	int m_nt;
	const unsigned char (*m_col)[3];
	float (*m_normals)[3];
	int* m_normals_ready;
	float m_scale;
	float m_yaw;
};

struct cham_look {
	RGBA m_fill;
	RGBA m_outline;
	int m_style;
	int m_pass;
	float m_opacity;
	float m_rim;
	float m_outline_px;
};

struct pl_row {
	const rr_roster_entry* m_r;
	const rr_player* m_p;
};

struct card_line {
	std::string m_text;
	RGBA m_color;
	float m_px;
};

struct marker_item {
	const rr_player* m_p;
	float m_x;
	float m_y;
	float m_alpha;
	int m_kind;
	int m_cat;
	RGBA m_color;
	int m_show_icon;
	int m_show_name;
	int m_show_price;
	int m_show_rarity;
	int m_show_dist;
	int m_show_state;
	const RR_ICON* m_icon;
	int m_group_ok;
	int m_grouped;
};

enum {
	MK_LOOT = 0,
	MK_TRASH,
	MK_FUSE,
	MK_CAMERA,
	MK_HIDE,
	MK_VEHICLE,
	MK_HOUSE,
	MK_CONTAINER,
	MK_DOOR,
	MK_VEHICLE_LOOT,
	MK_BUYER
};

static signed char g_visible[RR_MAX_PLAYERS];
static int g_cham_diag_enabled = 0;
static rr_cham_diag g_cham_diag{};
static float g_cham_normals[RR_CHAM_VERTICES][3];
static int g_cham_normals_ready = 0;
static const rr_mesh g_cham_mesh = {
	rr_cham_vertices,
	RR_CHAM_VERTICES,
	rr_cham_triangles,
	RR_CHAM_TRIANGLES,
	nullptr,
	g_cham_normals,
	&g_cham_normals_ready,
	1.0f,
	0.0f
};
static rr_plot_info g_house_infos[RR_PLOT_MAX_INFOS];
static int g_house_n = 0;
static int g_house_decoders[RR_PLOT_MAX_DECODERS];
static int g_house_ndecoders = 0;
static DWORD g_house_at = 0;
static int32_t g_panel_house_id = -1;
static marker_item g_markers[RR_MAX_PLAYERS];

static const RGBA k_rarity_colors[] = {
	RRGB(230, 230, 230),
	RRGB(230, 230, 230),
	RRGB(111, 232, 145),
	RRGB(105, 178, 255),
	RRGB(211, 155, 255),
	RRGB(255, 190, 92),
	RRGB(255, 113, 149)
};

static void ensure_user32() {
	static bool loaded = false;
	if (loaded)
		return;

	LoadLibraryW(L"user32.dll");
	loaded = true;
}

static std::string rarity_name(int rarity) {
	switch (rarity) {
	case 1:
		return "Common";
	case 2:
		return "Uncommon";
	case 3:
		return "Rare";
	case 4:
		return "Epic";
	case 5:
		return "Legendary";
	case 6:
		return "Exotic";
	default:
		return {};
	}
}

static RGBA slot_color(int i) {
	if (i < 0 || i >= BR_COLOR_COUNT)
		return RRGB(255, 255, 255);

	const unsigned char* c = g_cfg.color[i].rgb;
	return RARGB(255, c[0], c[1], c[2]);
}

static RGBA role_color(const char* role) {
	if (strstr(role, "cop"))
		return slot_color(BR_COL_COP);

	if (strstr(role, "robber"))
		return slot_color(BR_COL_ROBBER);

	if (strstr(role, "hubber") || strstr(role, "civilian"))
		return slot_color(BR_COL_CIVILIAN);

	if (strstr(role, "citizen"))
		return slot_color(BR_COL_CITIZEN);

	return 0;
}

static RGBA player_color(const rr_player* p) {
	if (p->is_friend)
		return slot_color(BR_COL_FRIEND);

	if (p->relationships & RR_REL_CLAN)
		return slot_color(BR_COL_CLAN);

	if (p->relationships & RR_REL_POLICE)
		return slot_color(BR_COL_POLICE_COWORKER);

	if (p->dead)
		return slot_color(BR_COL_DOWNED);

	RGBA color = role_color(p->role);
	return color ? color : slot_color(BR_COL_MARKER);
}

static int target_visible(const rr_player* p, const rr_camera* cam) {
	rr_v3 head = p->head;
	if (!cam || !cam->valid || p->local)
		return 1;

	if (!(head.y > p->pos.y))
		head = p->pos;

	if (rr_los_check(cam->pos, head) != RR_LOS_BLOCKED)
		return 1;

	rr_v3 chest = p->pos;
	chest.y += (p->crouch == 1) ? 0.72f : 1.20f;
	if (p->nbones == RR_CHAM_BONES) {
		chest.x = p->bone[RR_RIG_M_SPINE_2_JNT][0];
		chest.y = p->bone[RR_RIG_M_SPINE_2_JNT][1];
		chest.z = p->bone[RR_RIG_M_SPINE_2_JNT][2];
	}

	return rr_los_check(cam->pos, chest) != RR_LOS_BLOCKED;
}

static RGBA player_visible_color(const rr_player* p, int visible, int slot_visible, int slot_hidden, const br_config* b) {
	if (!visible)
		return slot_color(slot_hidden);

	return b->faction_colors ? player_color(p) : slot_color(slot_visible);
}

static void label_push(esp_label* items, int* n, const char* text, float size, RGBA color, int place, int order, int outline) {
	if (*n >= 8 || !text || !text[0])
		return;

	esp_label* it = &items[(*n)++];
	it->m_text = text;
	it->m_size = size;
	it->m_color = color;
	it->m_place = (place >= 0 && place <= 3) ? place : 1;
	it->m_order = order;
	it->m_outline = outline;
}

static void label_sort(esp_label* items, int n) {
	for (int i = 1; i < n; ++i) {
		esp_label key = items[i];
		int j = i - 1;
		for (; j >= 0 && items[j].m_order > key.m_order; --j)
			items[j + 1] = items[j];

		items[j + 1] = key;
	}
}

static void label_draw(float x, float y, const esp_label* it, int align) {
	gpu_font(it->m_size);
	if (it->m_outline) {
		r_text(x, y, it->m_text, it->m_color, align | RT_OUTLINE);
		return;
	}

	r_text(x + 1.0f, y + 1.0f, it->m_text, RARGB(255, 0, 0, 0), align);
	r_text(x, y, it->m_text, it->m_color, align);
}

static void corner_box(float x, float y, float w, float h, RGBA col, float stroke) {
	float cx = w * 0.28f;
	float cy = h * 0.28f;
	if (cx < 3.0f)
		cx = 3.0f;

	if (cy < 3.0f)
		cy = 3.0f;

	float l = x;
	float t = y;
	float r = x + w;
	float b = y + h;
	gpu_pen(col, stroke);
	r_line(l, t, l + cx, t);
	r_line(l, t, l, t + cy);
	r_line(r, t, r - cx, t);
	r_line(r, t, r, t + cy);
	r_line(l, b, l + cx, b);
	r_line(l, b, l, b - cy);
	r_line(r, b, r - cx, b);
	r_line(r, b, r, b - cy);
}

void cham_diag_enable() {
	memset(&g_cham_diag, 0, sizeof(g_cham_diag));
	g_cham_diag_enabled = 1;
}

rr_cham_diag cham_diag_results() {
	return g_cham_diag;
}

static const cham_visual_pose_state* cham_visual_pose(const rr_player* p) {
	static cham_visual_pose_state poses[RR_MAX_PLAYERS];
	static uint32_t serial = 0;
	++serial;
	cham_visual_pose_state* previous = &poses[0];
	for (int i = 0; i < RR_MAX_PLAYERS; ++i) {
		cham_visual_pose_state* candidate = &poses[i];
		if (candidate->m_object == p->addr && candidate->m_id == p->id && candidate->m_rig == p->cham_rig) {
			previous = candidate;
			break;
		}

		if (serial - candidate->m_last_used > serial - previous->m_last_used)
			previous = candidate;
	}

	previous->m_last_used = serial;
	int same = previous->m_object == p->addr && previous->m_id == p->id && previous->m_rig == p->cham_rig &&
		previous->m_crouch == p->crouch && previous->m_dead == p->dead && previous->m_inveh == p->inveh &&
		previous->m_full_rig == p->full_rig;
	uint32_t elapsed = p->cham_sample_at - previous->m_sampled_at;
	if (same && elapsed == 0) {
		if (g_cham_diag_enabled)
			++g_cham_diag.repeated;

		return previous;
	}

	const float* first_bone = p->cham_skin[0];
	rr_v3 root{};
	if (p->mesh_bones || !std::isfinite(first_bone[3]) || !std::isfinite(first_bone[7]) || !std::isfinite(first_bone[11])) {
		root = p->pos;
	} else {
		root.x = first_bone[3];
		root.y = first_bone[7];
		root.z = first_bone[11];
	}

	float dx = root.x - previous->m_root.x;
	float dy = root.y - previous->m_root.y;
	float dz = root.z - previous->m_root.z;
	int reset = !same || elapsed >= 100 || !std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) || dx * dx + dy * dy + dz * dz > 0.64f;

	if (g_cham_diag_enabled) {
		++g_cham_diag.fresh;
		int identity = previous->m_object == p->addr && previous->m_id == p->id && previous->m_rig == p->cham_rig;
		if (!identity) {
			++g_cham_diag.initial;
			previous->m_diag_have_delta = 0;
			previous->m_diag_have_bone = 0;
			previous->m_diag_shape_count = 0;
		} else {
			if (!same)
				++g_cham_diag.state;

			if (elapsed >= 100)
				++g_cham_diag.gap;

			if (dx * dx + dy * dy + dz * dz > 0.64f)
				++g_cham_diag.jump;

			if (elapsed > g_cham_diag.max_gap_ms)
				g_cham_diag.max_gap_ms = elapsed;

			float jump = sqrtf(dx * dx + dy * dy + dz * dz);
			if (jump > g_cham_diag.max_jump_m)
				g_cham_diag.max_jump_m = jump;

			rr_v3 bone = {
				p->cham_skin[RR_RIG_M_HEAD_1_JNT][3] - root.x,
				p->cham_skin[RR_RIG_M_HEAD_1_JNT][7] - root.y,
				p->cham_skin[RR_RIG_M_HEAD_1_JNT][11] - root.z
			};
			if (same && elapsed > 0 && elapsed < 100) {
				if (jump > 0.01f) {
					++g_cham_diag.moving_samples;
					float prev_len = sqrtf(previous->m_diag_delta.x * previous->m_diag_delta.x +
						previous->m_diag_delta.y * previous->m_diag_delta.y +
						previous->m_diag_delta.z * previous->m_diag_delta.z);
					float dot = dx * previous->m_diag_delta.x + dy * previous->m_diag_delta.y + dz * previous->m_diag_delta.z;
					if (previous->m_diag_have_delta && prev_len > 0.01f && dot < -0.5f * jump * prev_len)
						++g_cham_diag.reversals;
				}

				if (previous->m_diag_have_bone) {
					float bx = bone.x - previous->m_diag_bone.x;
					float by = bone.y - previous->m_diag_bone.y;
					float bz = bone.z - previous->m_diag_bone.z;
					float delta = sqrtf(bx * bx + by * by + bz * bz);
					if (delta > 0.15f)
						++g_cham_diag.bone_jumps;

					if (delta > g_cham_diag.max_bone_delta_m)
						g_cham_diag.max_bone_delta_m = delta;
				}

				const int indices[3] = { RR_RIG_M_HEAD_1_JNT, RR_RIG_L_ARM_2_JNT, RR_RIG_R_ARM_2_JNT };
				for (int q = 0; q < 3; ++q) {
					const float* mat = p->cham_skin[indices[q]];
					rr_v3 now_shape = { mat[3] - root.x, mat[7] - root.y, mat[11] - root.z };
					rr_v3 last = previous->m_diag_shape[q];
					rr_v3 older = previous->m_diag_shape_older[q];
					float dx1 = now_shape.x - last.x;
					float dy1 = now_shape.y - last.y;
					float dz1 = now_shape.z - last.z;
					float dx2 = now_shape.x - older.x;
					float dy2 = now_shape.y - older.y;
					float dz2 = now_shape.z - older.z;
					if (previous->m_diag_shape_count >= 2 && dx1 * dx1 + dy1 * dy1 + dz1 * dz1 > 0.0225f && dx2 * dx2 + dy2 * dy2 + dz2 * dz2 < 0.0064f) {
						if (q == 0)
							++g_cham_diag.head_spikes;
						else if (q == 1)
							++g_cham_diag.left_spikes;
						else
							++g_cham_diag.right_spikes;
					}

					previous->m_diag_shape_older[q] = last;
					previous->m_diag_shape[q] = now_shape;
				}

				if (previous->m_diag_shape_count < 2)
					++previous->m_diag_shape_count;
			} else {
				previous->m_diag_shape_count = 0;
			}

			previous->m_diag_delta = { dx, dy, dz };
			previous->m_diag_have_delta = same && elapsed > 0 && elapsed < 100;
			previous->m_diag_bone = bone;
			previous->m_diag_have_bone = 1;
		}
	}

	float blend = static_cast<float>(elapsed) / (static_cast<float>(elapsed) + 3.0f);
	if (reset) {
		memcpy(previous->m_skin, p->cham_skin, sizeof(previous->m_skin));
	} else {
		for (int bone = 0; bone < RR_CHAM_BONES; ++bone) {
			float* smoothed = previous->m_skin[bone];
			const float* live = p->cham_skin[bone];
			if (!std::isfinite(live[0]) || !std::isfinite(smoothed[0])) {
				memcpy(smoothed, live, sizeof(previous->m_skin[bone]));
				continue;
			}

			float bone_blend = blend;
			if (bone >= RR_RIG_L_ARM_0_JNT && bone <= RR_RIG_R_ARMTWIST_JNT)
				bone_blend = static_cast<float>(elapsed) / (static_cast<float>(elapsed) + 20.0f);
			else if (p->inveh && bone >= RR_RIG_L_LEG_1_JNT && bone <= RR_RIG_R_FOOT_2_JNT)
				bone_blend = static_cast<float>(elapsed) / (static_cast<float>(elapsed) + 14.0f);

			smoothed[3] += dx;
			smoothed[7] += dy;
			smoothed[11] += dz;
			for (int component = 0; component < 12; ++component)
				smoothed[component] += (live[component] - smoothed[component]) * bone_blend;
		}
	}

	for (int i = 0; i < RR_MAX_BONES + 2; ++i) {
		if (p->full_rig && i >= 2) {
			int bone = i - 2;
			if (!std::isfinite(p->bone[bone][0]) || !std::isfinite(p->bone[bone][1]) || !std::isfinite(p->bone[bone][2])) {
				previous->m_anchors[i].x = NAN;
				previous->m_anchors[i].y = NAN;
				previous->m_anchors[i].z = NAN;
				continue;
			}

			const float* m = previous->m_skin[bone];
			const float* a = rr_cham_bones[bone].anchor;
			previous->m_anchors[i].x = m[0] * a[0] + m[1] * a[1] + m[2] * a[2] + m[3];
			previous->m_anchors[i].y = m[4] * a[0] + m[5] * a[1] + m[6] * a[2] + m[7];
			previous->m_anchors[i].z = m[8] * a[0] + m[9] * a[1] + m[10] * a[2] + m[11];
			continue;
		}

		rr_v3 live{};
		if (i == 0)
			live = p->pos;
		else if (i == 1)
			live = p->head;
		else
			memcpy(&live, p->bone[i - 2], sizeof(live));

		rr_v3* anchor = &previous->m_anchors[i];
		if (reset) {
			*anchor = live;
		} else {
			anchor->x += dx + (live.x - anchor->x - dx) * blend;
			anchor->y += dy + (live.y - anchor->y - dy) * blend;
			anchor->z += dz + (live.z - anchor->z - dz) * blend;
		}
	}

	previous->m_object = p->addr;
	previous->m_id = p->id;
	previous->m_rig = p->cham_rig;
	previous->m_sampled_at = p->cham_sample_at;
	previous->m_crouch = p->crouch;
	previous->m_dead = p->dead;
	previous->m_inveh = p->inveh;
	previous->m_full_rig = p->full_rig;
	previous->m_root = root;
	return previous;
}

void cham_diag_sample(const rr_player* player) {
	if (player && player->valid && !player->local && !player->is_vehicle && !player->is_loot &&
		player->cham_valid && player->cham_rig && player->cham_sample_at)
		(void)cham_visual_pose(player);
}

static int cam_axes(const rr_camera* cam, rr_v3* fwd, rr_v3* right, rr_v3* up) {
	if (!cam || !cam->valid || !fwd || !right || !up)
		return 0;

	*fwd = cam->fwd;
	float fl = sqrtf(fwd->x * fwd->x + fwd->y * fwd->y + fwd->z * fwd->z);
	if (!(fl > 1e-4f) || !std::isfinite(fl))
		return 0;

	fwd->x /= fl;
	fwd->y /= fl;
	fwd->z /= fl;
	*right = cam->right;
	*up = cam->up;
	float rl = sqrtf(right->x * right->x + right->y * right->y + right->z * right->z);
	float ul = sqrtf(up->x * up->x + up->y * up->y + up->z * up->z);
	if (rl < 0.5f || rl > 1.5f || ul < 0.5f || ul > 1.5f) {
		right->x = fwd->z;
		right->y = 0.0f;
		right->z = -fwd->x;
		rl = sqrtf(right->x * right->x + right->z * right->z);
		if (rl < 1e-4f) {
			right->x = 1.0f;
			right->y = 0.0f;
			right->z = 0.0f;
			rl = 1.0f;
		}

		up->x = fwd->y * right->z - fwd->z * right->y;
		up->y = fwd->z * right->x - fwd->x * right->z;
		up->z = fwd->x * right->y - fwd->y * right->x;
		ul = sqrtf(up->x * up->x + up->y * up->y + up->z * up->z);
		if (ul < 1e-4f)
			return 0;
	}

	right->x /= rl;
	right->y /= rl;
	right->z /= rl;
	up->x /= ul;
	up->y /= ul;
	up->z /= ul;
	return 1;
}

static float cam_depth(const rr_camera* cam, const rr_v3* fwd, rr_v3 world) {
	float dx = world.x - cam->pos.x;
	float dy = world.y - cam->pos.y;
	float dz = world.z - cam->pos.z;
	return dx * fwd->x + dy * fwd->y + dz * fwd->z;
}

static void mesh_build_normals(const rr_mesh* m) {
	if (*m->m_normals_ready)
		return;

	memset(m->m_normals, 0, sizeof(float) * 3 * static_cast<size_t>(m->m_nv));
	for (int i = 0; i < m->m_nt; ++i) {
		int ia = m->m_tri[i * 3];
		int ib = m->m_tri[i * 3 + 1];
		int ic = m->m_tri[i * 3 + 2];
		if (ia >= m->m_nv || ib >= m->m_nv || ic >= m->m_nv)
			continue;

		const float* a = m->m_v[ia].p;
		const float* b = m->m_v[ib].p;
		const float* c = m->m_v[ic].p;
		float ab[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
		float ac[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
		float n[3] = {
			ab[1] * ac[2] - ab[2] * ac[1],
			ab[2] * ac[0] - ab[0] * ac[2],
			ab[0] * ac[1] - ab[1] * ac[0]
		};
		for (int k = 0; k < 3; ++k) {
			m->m_normals[ia][k] += n[k];
			m->m_normals[ib][k] += n[k];
			m->m_normals[ic][k] += n[k];
		}
	}

	for (int i = 0; i < m->m_nv; ++i) {
		float* n = m->m_normals[i];
		float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
		if (len > 1e-8f) {
			n[0] /= len;
			n[1] /= len;
			n[2] /= len;
		} else {
			n[0] = 0.0f;
			n[1] = 1.0f;
			n[2] = 0.0f;
		}
	}

	*m->m_normals_ready = 1;
}

static RGBA cham_vertex_color(RGBA base, float shade, float rim, float alpha) {
	float r = ((base >> 16) & 255) * shade;
	float g = ((base >> 8) & 255) * shade;
	float b = (base & 255) * shade;
	int a = static_cast<int>(alpha * 255.0f + 0.5f);
	r += (255.0f - r) * rim;
	g += (255.0f - g) * rim;
	b += (255.0f - b) * rim;
	if (r > 255.0f)
		r = 255.0f;

	if (g > 255.0f)
		g = 255.0f;

	if (b > 255.0f)
		b = 255.0f;

	if (a < 0)
		a = 0;

	if (a > 255)
		a = 255;

	return RARGB(a, static_cast<int>(r), static_cast<int>(g), static_cast<int>(b));
}

static int mesh_append(const rr_mesh* mesh, const rr_player* p, const rr_camera* cam, int vw, int vh, const cham_look* look) {
	static rr_v3 positions[RR_MESH_MAX_VTX];
	static float points[RR_MESH_MAX_VTX * 2];
	static float depths[RR_MESH_MAX_VTX];
	static RGBA colors[RR_MESH_MAX_VTX];

	rr_v3 fwd{};
	rr_v3 right{};
	rr_v3 up{};
	if (!p->cham_valid || mesh->m_nv > RR_MESH_MAX_VTX || !cam_axes(cam, &fwd, &right, &up))
		return 0;

	mesh_build_normals(mesh);
	const float (*skin)[12] = (p->cham_rig && p->cham_sample_at) ? cham_visual_pose(p)->m_skin : p->cham_skin;
	float fov = (cam->fov > 10.0f && cam->fov < 170.0f) ? cam->fov : 60.0f;
	float focal = (static_cast<float>(vh) * 0.5f) / tanf(fov * 0.5f * 3.14159265f / 180.0f);
	rr_v3 light = {
		-fwd.x + up.x * 0.45f + right.x * 0.25f,
		-fwd.y + up.y * 0.45f + right.y * 0.25f,
		-fwd.z + up.z * 0.45f + right.z * 0.25f
	};
	float ll = sqrtf(light.x * light.x + light.y * light.y + light.z * light.z);
	if (ll > 1e-5f) {
		light.x /= ll;
		light.y /= ll;
		light.z /= ll;
	}

	float cy = mesh->m_yaw != 0.0f ? cosf(mesh->m_yaw) : 1.0f;
	float sy = mesh->m_yaw != 0.0f ? sinf(mesh->m_yaw) : 0.0f;
	for (int i = 0; i < mesh->m_nv; ++i) {
		const rr_cham_vertex* v = &mesh->m_v[i];
		const float* bn0 = mesh->m_normals[i];
		rr_v3 world = { 0.0f, 0.0f, 0.0f };
		rr_v3 normal = { 0.0f, 0.0f, 0.0f };
		float total = 0.0f;
		float vp[3] = { v->p[0] * mesh->m_scale, v->p[1] * mesh->m_scale, v->p[2] * mesh->m_scale };
		float bn[3] = { bn0[0], bn0[1], bn0[2] };
		if (mesh->m_yaw != 0.0f) {
			float rx = vp[0] * cy + vp[2] * sy;
			vp[2] = -vp[0] * sy + vp[2] * cy;
			vp[0] = rx;
			rx = bn[0] * cy + bn[2] * sy;
			bn[2] = -bn[0] * sy + bn[2] * cy;
			bn[0] = rx;
		}

		for (int k = 0; k < 4; ++k) {
			float w = v->weight[k];
			int bone = v->bone[k];
			if (w <= 0.0001f || bone >= RR_CHAM_BONES)
				continue;

			const float* m = skin[bone];
			world.x += w * (m[0] * vp[0] + m[1] * vp[1] + m[2] * vp[2] + m[3]);
			world.y += w * (m[4] * vp[0] + m[5] * vp[1] + m[6] * vp[2] + m[7]);
			world.z += w * (m[8] * vp[0] + m[9] * vp[1] + m[10] * vp[2] + m[11]);
			normal.x += w * (m[0] * bn[0] + m[1] * bn[1] + m[2] * bn[2]);
			normal.y += w * (m[4] * bn[0] + m[5] * bn[1] + m[6] * bn[2]);
			normal.z += w * (m[8] * bn[0] + m[9] * bn[1] + m[10] * bn[2]);
			total += w;
		}

		positions[i].x = NAN;
		positions[i].y = NAN;
		positions[i].z = NAN;
		depths[i] = -1.0f;
		if (total < 0.9f || total > 1.1f || !std::isfinite(world.x) || !std::isfinite(world.y) || !std::isfinite(world.z))
			continue;

		float dx = world.x - p->pos.x;
		float dy = world.y - p->pos.y;
		float dz = world.z - p->pos.z;
		if (dx * dx + dy * dy + dz * dz > 36.0f)
			continue;

		float nl = sqrtf(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
		if (!(nl > 1e-6f) || !std::isfinite(nl)) {
			normal = up;
			nl = 1.0f;
		}

		normal.x /= nl;
		normal.y /= nl;
		normal.z /= nl;
		depths[i] = cam_depth(cam, &fwd, world);
		if (depths[i] < 0.08f)
			continue;

		if (look->m_pass == 0) {
			float push = look->m_outline_px * depths[i] / focal;
			world.x += normal.x * push;
			world.y += normal.y * push;
			world.z += normal.z * push;
			colors[i] = look->m_outline;
		} else if (look->m_style == 1) {
			RGBA col = mesh->m_col ? RRGB(mesh->m_col[i][0], mesh->m_col[i][1], mesh->m_col[i][2]) : look->m_fill;
			colors[i] = cham_vertex_color(col, 0.92f, 0.0f, look->m_opacity);
		} else {
			rr_v3 view = { world.x - cam->pos.x, world.y - cam->pos.y, world.z - cam->pos.z };
			float vl = sqrtf(view.x * view.x + view.y * view.y + view.z * view.z);
			if (vl > 1e-5f) {
				view.x /= vl;
				view.y /= vl;
				view.z /= vl;
			}

			float ndl = normal.x * light.x + normal.y * light.y + normal.z * light.z;
			float ndv = fabsf(normal.x * view.x + normal.y * view.y + normal.z * view.z);
			if (ndl < 0.0f)
				ndl = 0.0f;

			if (ndv > 1.0f)
				ndv = 1.0f;

			float shade = 0.38f + 0.62f * ndl;
			float rim = powf(1.0f - ndv, 2.2f) * look->m_rim;
			RGBA col = mesh->m_col ? RRGB(mesh->m_col[i][0], mesh->m_col[i][1], mesh->m_col[i][2]) : look->m_fill;
			colors[i] = cham_vertex_color(col, shade, rim, look->m_opacity);
		}

		positions[i] = world;
	}

	game_w2s_many(cam, positions, mesh->m_nv, vw, vh, points);
	int emitted = 0;
	for (int i = 0; i < mesh->m_nt; ++i) {
		int ia = mesh->m_tri[i * 3];
		int ib = mesh->m_tri[i * 3 + 1];
		int ic = mesh->m_tri[i * 3 + 2];
		if (ia >= mesh->m_nv || ib >= mesh->m_nv || ic >= mesh->m_nv)
			continue;

		if (depths[ia] < 0.08f || depths[ib] < 0.08f || depths[ic] < 0.08f)
			continue;

		float ax = points[ia * 2];
		float ay = points[ia * 2 + 1];
		float bx = points[ib * 2];
		float by = points[ib * 2 + 1];
		float px = points[ic * 2];
		float py = points[ic * 2 + 1];
		if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(bx) || !std::isfinite(by) || !std::isfinite(px) || !std::isfinite(py))
			continue;

		if (!std::isfinite(positions[ia].x) || !std::isfinite(positions[ib].x) || !std::isfinite(positions[ic].x))
			continue;

		if (look->m_pass == 0)
			r_mesh_tri(ax, ay, 0.5f, bx, by, 0.5f, px, py, 0.5f, look->m_outline);
		else
			r_mesh_tri_c(ax, ay, depths[ia] / 220.0f, colors[ia], bx, by, depths[ib] / 220.0f, colors[ib], px, py, depths[ic] / 220.0f, colors[ic]);

		++emitted;
	}

	return emitted > 0;
}

static int bone_on_body(const rr_player* p, int bone, rr_v3* out) {
	if (!p || bone < 0 || bone >= p->nbones || !out)
		return 0;

	out->x = p->bone[bone][0];
	out->y = p->bone[bone][1];
	out->z = p->bone[bone][2];
	if (!std::isfinite(out->x) || !std::isfinite(out->y) || !std::isfinite(out->z))
		return 0;

	float dx = out->x - p->pos.x;
	float dy = out->y - p->pos.y;
	float dz = out->z - p->pos.z;
	return dx * dx + dy * dy + dz * dz < 4.0f;
}

static void bone_segment(const rr_player* p, const rr_camera* cam, int vw, int vh, int a, int b) {
	rr_v3 wa{};
	rr_v3 wb{};
	if (!bone_on_body(p, a, &wa) || !bone_on_body(p, b, &wb))
		return;

	float dx = wa.x - wb.x;
	float dy = wa.y - wb.y;
	float dz = wa.z - wb.z;
	if (dx * dx + dy * dy + dz * dz > 2.25f)
		return;

	float ax = 0.0f;
	float ay = 0.0f;
	float bx = 0.0f;
	float by = 0.0f;
	if (!game_w2s(cam, &wa, vw, vh, &ax, &ay) || !game_w2s(cam, &wb, vw, vh, &bx, &by))
		return;

	dx = ax - bx;
	dy = ay - by;
	if (dx * dx + dy * dy > 900.0f * 900.0f)
		return;

	r_line(ax, ay, bx, by);
}

static void draw_full_skeleton(const rr_player* p, const rr_camera* cam, int vw, int vh) {
	static const int pairs[][2] = {
		{ RR_RIG_M_NECK_JNT, RR_RIG_L_ARM_1_JNT },
		{ RR_RIG_M_NECK_JNT, RR_RIG_R_ARM_1_JNT },
		{ RR_RIG_L_ARM_1_JNT, RR_RIG_L_ARM_2_JNT },
		{ RR_RIG_L_ARM_2_JNT, RR_RIG_L_ARM_3_JNT },
		{ RR_RIG_R_ARM_1_JNT, RR_RIG_R_ARM_2_JNT },
		{ RR_RIG_R_ARM_2_JNT, RR_RIG_R_ARM_3_JNT },
		{ RR_RIG_M_NECK_JNT, RR_RIG_M_SPINE_1_JNT },
		{ RR_RIG_M_SPINE_1_JNT, RR_RIG_L_LEG_1_JNT },
		{ RR_RIG_M_SPINE_1_JNT, RR_RIG_R_LEG_1_JNT },
		{ RR_RIG_L_LEG_1_JNT, RR_RIG_L_LEG_2_JNT },
		{ RR_RIG_L_LEG_2_JNT, RR_RIG_L_LEG_3_JNT },
		{ RR_RIG_L_LEG_3_JNT, RR_RIG_L_FOOT_1_JNT },
		{ RR_RIG_R_LEG_1_JNT, RR_RIG_R_LEG_2_JNT },
		{ RR_RIG_R_LEG_2_JNT, RR_RIG_R_LEG_3_JNT },
		{ RR_RIG_R_LEG_3_JNT, RR_RIG_R_FOOT_1_JNT },
	};
	for (int i = 0; i < static_cast<int>(sizeof(pairs) / sizeof(pairs[0])); ++i)
		bone_segment(p, cam, vw, vh, pairs[i][0], pairs[i][1]);
}

static void fmt_num(char* out, size_t n, unsigned v, const char* suffix) {
	char tmp[16];
	int k = 0;
	size_t o = 0;
	if (!n)
		return;

	do {
		tmp[k++] = static_cast<char>('0' + (v % 10u));
		v /= 10u;
	} while (v && k < 15);

	while (k > 0 && o + 1 < n)
		out[o++] = tmp[--k];

	while (suffix && *suffix && o + 1 < n)
		out[o++] = *suffix++;

	out[o] = 0;
}

static void fmt_copy(char* out, size_t n, const char* a, const char* b) {
	size_t o = 0;
	if (!n)
		return;

	if (a) {
		while (*a && o + 1 < n)
			out[o++] = *a++;
	}

	if (b) {
		while (*b && o + 1 < n)
			out[o++] = *b++;
	}

	out[o] = 0;
}

static void draw_radar(const rr_player* arr, int n, const rr_camera* cam, int vw, int vh, const br_config* b) {
	const rr_player* local = nullptr;
	if (!cam || !cam->valid || b->radar_range <= 0 || vw < 64 || vh < 64)
		return;

	if (!arr || n < 0)
		n = 0;

	for (int i = 0; i < n; ++i) {
		if (arr[i].valid && arr[i].local == RR_LOCAL_CONFIRMED) {
			local = &arr[i];
			break;
		}
	}

	float radius = 110.0f;
	float cx = static_cast<float>(vw) - radius - 20.0f;
	float cy = radius + 60.0f;
	if (cx < radius + 8.0f)
		cx = radius + 8.0f;

	float fx = cam->fwd.x;
	float fz = cam->fwd.z;
	if (!(hypotf(fx, fz) > 0.01f) || !std::isfinite(fx) || !std::isfinite(fz)) {
		if (!local)
			return;

		fx = sinf(local->rot_yaw);
		fz = cosf(local->rot_yaw);
	}

	float cam_yaw = atan2f(fx, fz);
	rr_v3 origin = local ? local->pos : cam->pos;
	float range = static_cast<float>(b->radar_range);
	RGBA accent_edge = (CARD_ACCENT & 0x00FFFFFFu) | (200u << 24);
	RGBA accent_faint = (CARD_ACCENT & 0x00FFFFFFu) | (34u << 24);
	r_fill_ellipse(cx, cy, radius, radius, RARGB(225, 10, 10, 10));
	r_ellipse(cx, cy, radius * 0.66f, radius * 0.66f, accent_faint, 1.0f);
	r_ellipse(cx, cy, radius * 0.33f, radius * 0.33f, accent_faint, 1.0f);
	r_line_c(cx - radius, cy, cx + radius, cy, accent_faint, 1.0f);
	r_line_c(cx, cy - radius, cx, cy + radius, accent_faint, 1.0f);
	r_ellipse(cx, cy, radius, radius, accent_edge, 1.0f);
	r_fill_tri(cx - 5.0f, cy - radius + 1.0f, cx + 5.0f, cy - radius + 1.0f, cx, cy - radius + 7.0f, accent_edge);

	for (int i = 0; i < n; ++i) {
		const rr_player* p = &arr[i];
		if (!p->valid || p->local || p->is_loot)
			continue;

		if (p->is_vehicle) {
			if (!b->radar_world)
				continue;
		} else if (!rr_relationship_allowed(p->relationships, b->show_clan, b->show_police, 1) || (p->is_friend && b->friends_hide)) {
			continue;
		}

		float dx = p->pos.x - origin.x;
		float dz = p->pos.z - origin.z;
		float dist = hypotf(dx, dz);
		if (!std::isfinite(dist) || dist > range)
			continue;

		float ang = atan2f(dx, dz) - cam_yaw;
		float plot = dist / range * radius;
		float x = cx + sinf(ang) * plot;
		float y = cy - cosf(ang) * plot;
		if (p->is_vehicle) {
			r_round(x - 3.5f, y - 3.5f, 7.0f, 7.0f, 2.0f, RRGB(185, 166, 255), 1.5f);
			continue;
		}

		RGBA dot = p->dead ? RARGB(200, 140, 140, 140) : player_color(p);
		r_fill_ellipse(x, y, 5.0f, 5.0f, (dot & 0x00FFFFFFu) | (60u << 24));
		r_fill_ellipse(x, y, 3.0f, 3.0f, dot);
	}

	r_fill_ellipse(cx, cy, 6.0f, 6.0f, (CARD_ACCENT & 0x00FFFFFFu) | (70u << 24));
	r_fill_tri(cx, cy - 6.0f, cx - 4.0f, cy + 4.0f, cx + 4.0f, cy + 4.0f, CARD_ACCENT);
}

static int pl_row_before(const pl_row* a, const pl_row* b) {
	if (a->m_p && !b->m_p)
		return 1;

	if (!a->m_p && b->m_p)
		return 0;

	if (a->m_p && b->m_p && a->m_p->dist != b->m_p->dist)
		return a->m_p->dist < b->m_p->dist;

	return _stricmp(a->m_r->name, b->m_r->name) < 0;
}

static void draw_player_list(const rr_player* arr, int n, const br_config* b, int vw, int vh) {
	static rr_roster_entry roster[RR_ROSTER_MAX];
	static int roster_n = 0;
	static int refresh = 0;
	pl_row rows[RR_ROSTER_MAX];
	char text[64];
	int nrows = 0;
	if (--refresh <= 0) {
		roster_n = game_roster_all(roster, RR_ROSTER_MAX);
		refresh = 30;
	}

	for (int i = 0; i < roster_n; ++i) {
		const rr_player* match = nullptr;
		for (int j = 0; j < n; ++j) {
			const rr_player* p = &arr[j];
			if (p->valid && !p->is_loot && !p->is_vehicle && p->id == roster[i].id) {
				match = p;
				break;
			}
		}

		if (match && match->local)
			continue;

		if (match && match->is_friend && b->friends_hide)
			continue;

		if (match && !b->pl_team && (match->relationships & (RR_REL_PARTY | RR_REL_CLAN)))
			continue;

		if (b->pl_max_dist > 0 && (!match || !std::isfinite(match->dist) || match->dist > static_cast<float>(b->pl_max_dist)))
			continue;

		rows[nrows].m_r = &roster[i];
		rows[nrows].m_p = match;
		nrows++;
	}

	for (int i = 1; i < nrows; ++i) {
		pl_row tmp = rows[i];
		int j = i;
		for (; j > 0 && pl_row_before(&tmp, &rows[j - 1]); --j)
			rows[j] = rows[j - 1];

		rows[j] = tmp;
	}

	int max_rows = b->pl_max < 1 ? 1 : b->pl_max;
	int shown = nrows < max_rows ? nrows : max_rows;
	float line_h = 13.0f;
	float pad = 8.0f;
	float w = 170.0f;
	float cx_name = pad;
	float cx_role = w;
	if (b->pl_role)
		w += 68.0f;

	float cx_status = w;
	if (b->pl_status)
		w += 64.0f;

	float cx_dist = w;
	if (b->pl_dist)
		w += 52.0f;

	float cx_wpn = w;
	if (b->pl_weapon)
		w += 96.0f;

	w += pad;
	float h = pad + 14.0f + static_cast<float>(shown) * line_h + (nrows > shown ? line_h : 0.0f) + pad;
	float x = static_cast<float>(vw) * static_cast<float>(b->pl_x) / 100.0f - w;
	float y = static_cast<float>(vh) * static_cast<float>(b->pl_y) / 100.0f;
	if (x > static_cast<float>(vw) - w)
		x = static_cast<float>(vw) - w;

	if (x < 0.0f)
		x = 0.0f;

	if (y > static_cast<float>(vh) - h)
		y = static_cast<float>(vh) - h;

	if (y < 0.0f)
		y = 0.0f;

	unsigned a = static_cast<unsigned>(b->pl_opacity * 255 / 100);
	r_fill_round(x, y, w, h, 6.0f, (CARD_PANEL & 0x00FFFFFFu) | (a << 24));
	r_round(x, y, w, h, 6.0f, (CARD_BORDER & 0x00FFFFFFu) | (a << 24), 1.0f);
	r_fill_round(x + 2.0f, y + 6.0f, 2.5f, 12.0f, 1.0f, CARD_ACCENT);
	gpu_font(10.0f);
	snprintf(text, sizeof(text), "%s  %d", "Players", nrows);
	r_text(x + pad + 4.0f, y + pad - 2.0f, text, CARD_TITLE, RT_LEFT);
	gpu_font(9.0f);
	y += pad + 14.0f;

	for (int i = 0; i < shown; ++i, y += line_h) {
		const pl_row* row = &rows[i];
		const rr_player* p = row->m_p;
		RGBA name_col = p ? player_color(p) : CARD_MUTED;
		if (b->pl_clan && row->m_r->clan[0])
			snprintf(text, sizeof(text), "[%s] %s", row->m_r->clan, row->m_r->name);
		else
			snprintf(text, sizeof(text), "%s", row->m_r->name);

		r_text(x + cx_name, y, text, name_col, RT_LEFT);
		if (b->pl_role) {
			std::string role = p && p->role[0] ? p->role : "";
			RGBA rc = p ? role_color(p->role) : 0;
			if (p && p->dead)
				role = "dead";
			else if (p && p->downed)
				role = "knocked";

			r_text(x + cx_role, y, role.c_str(), rc ? rc : CARD_MUTED, RT_LEFT);
		}

		if (b->pl_status) {
			const std::string status = !p ? "" : p->dead ? "Dead" : p->downed ? "Down" : p->hidden_in_object ? "Hidden" : p->inveh ? "In vehicle" : "On foot";
			r_text(x + cx_status, y, status.c_str(), p ? CARD_TITLE : CARD_MUTED, RT_LEFT);
		}

		if (b->pl_dist) {
			if (p && std::isfinite(p->dist))
				snprintf(text, sizeof(text), "%.0f m", p->dist);
			else
				snprintf(text, sizeof(text), "%s", "far");

			r_text(x + cx_dist, y, text, p ? CARD_TITLE : CARD_MUTED, RT_LEFT);
		}

		if (b->pl_weapon)
			r_text(x + cx_wpn, y, p && p->weapon[0] ? p->weapon : "", CARD_MUTED, RT_LEFT);
	}

	if (nrows > shown) {
		snprintf(text, sizeof(text), "+%d more", nrows - shown);
		r_text(x + cx_name, y, text, CARD_MUTED, RT_LEFT);
	}
}

static void draw_map_pins(const rr_player* arr, int n, const rr_camera* cam, const br_config* b) {
	rr_map_snap m{};
	float r = static_cast<float>(b->mp_size < 3 ? 3 : b->mp_size > 12 ? 12 : b->mp_size);
	if (!game_map_get(&m))
		return;

	if (m.fullscreen ? !b->mp_full : !b->mp_mini)
		return;

	if (!arr || n < 0)
		n = 0;

	gpu_font(9.0f);
	for (int i = 0; i < n; ++i) {
		const rr_player* p = &arr[i];
		float sx = 0.0f;
		float sy = 0.0f;
		if (!p->valid || p->is_loot)
			continue;

		if (p->is_vehicle) {
			if (!b->mp_cars)
				continue;

			if (!game_map_project(&m, p->pos.x, p->pos.z, &sx, &sy))
				continue;

			RGBA col = slot_color(BR_COL_VEHICLE);
			r_fill(sx - r * 0.8f, sy - r * 0.5f, r * 1.6f, r, RARGB(180, 10, 10, 10));
			r_rect(sx - r * 0.8f, sy - r * 0.5f, r * 1.6f, r, col, 1.0f);
			continue;
		}

		if (p->local)
			continue;

		if (!rr_relationship_allowed(p->relationships, b->show_clan, b->show_police, 1) || (p->is_friend && b->friends_hide))
			continue;

		if (!game_map_project(&m, p->pos.x, p->pos.z, &sx, &sy))
			continue;

		RGBA col = p->dead ? slot_color(BR_COL_DOWNED) : player_color(p);
		r_fill_ellipse(sx, sy, r + 1.5f, r + 1.5f, RARGB(170, 10, 10, 10));
		if (p->hidden_in_object || p->vehicle_proxy)
			r_ellipse(sx, sy, r, r, col, 1.5f);
		else
			r_fill_ellipse(sx, sy, r, r, col);

		if (p->inveh && !p->vehicle_proxy)
			r_ellipse(sx, sy, r * 0.45f, r * 0.45f, RARGB(230, 10, 10, 10), 1.0f);

		if (b->mp_names && p->name[0])
			r_text(sx, sy - r - 10.0f, p->name, col, RT_CENTER | RT_OUTLINE);
	}

	if (cam && cam->valid) {
		float sx = 0.0f;
		float sy = 0.0f;
		float rad = m.rotation_deg * (3.14159265f / 180.0f);
		float c = cosf(rad);
		float s = sinf(rad);
		float fx = cam->fwd.x;
		float fz = cam->fwd.z;
		float len = sqrtf(fx * fx + fz * fz);
		if (len > 1e-4f && game_map_project(&m, cam->pos.x, cam->pos.z, &sx, &sy)) {
			float tip = r + 4.0f;
			float base = r * 0.9f;
			fx /= len;
			fz /= len;
			float dx = fx * c - fz * s;
			float dy = -(fx * s + fz * c);
			float px = -dy;
			float py = dx;
			r_fill_tri(sx + dx * tip, sy + dy * tip, sx - dx * base + px * base, sy - dy * base + py * base,
				sx - dx * base - px * base, sy - dy * base - py * base, RARGB(255, 255, 255, 255));
		}
	}
}

static const RR_ICON* icon_find(const char* id) {
	static struct {
		char m_id[32];
		const RR_ICON* m_e;
	} cache[64];
	static int next = 0;
	if (!id || !id[0])
		return nullptr;

	for (size_t i = 0; i < 64; ++i) {
		if (cache[i].m_id[0] && !strcmp(cache[i].m_id, id))
			return cache[i].m_e;
	}

	const RR_ICON* found = nullptr;
	for (size_t i = 0; i < RR_ICON_COUNT; ++i) {
		if (!strcmp(rr_icons[i].id, id)) {
			found = &rr_icons[i];
			break;
		}
	}

	snprintf(cache[next].m_id, sizeof(cache[next].m_id), "%s", id);
	cache[next].m_e = found;
	next = (next + 1) % 64;
	return found;
}

static void icons_ready() {
	static int tried = 0;
	if (tried)
		return;

	tried = 1;
	gpu_icons_load(rr_icons_png, RR_ICONS_PNG_SIZE);
}

static float icon_draw(const RR_ICON* e, float cx, float cy, float px, float alpha) {
	if (!e || px <= 0.0f)
		return 0.0f;

	float s = px / static_cast<float>(e->w > e->h ? e->w : e->h);
	float w = static_cast<float>(e->w) * s;
	float h = static_cast<float>(e->h) * s;
	r_icon(cx - w * 0.5f, cy - h * 0.5f, w, h, e->x, e->y, e->w, e->h, alpha);
	return w;
}

static int combat_active(const br_config* b) {
	static int toggled = 0;
	static int was_down = 0;
	if (!b->cb_on || !b->cb_key || b->menu_open) {
		was_down = 0;
		if (!b->cb_on)
			toggled = 0;

		return b->cb_on && toggled;
	}

	ensure_user32();
	int down = (GetAsyncKeyState(b->cb_key) & 0x8000) != 0;
	if (b->cb_key_mode == 0) {
		was_down = down;
		return down;
	}

	if (down && !was_down)
		toggled = !toggled;

	was_down = down;
	return toggled;
}

static void plot_text_append(char* out, size_t n, const char* a, const char* b) {
	size_t used = strlen(out);
	if (used + 1 >= n)
		return;

	snprintf(out + used, n - used, "%s%s", a ? a : "", b ? b : "");
}

static void plot_struct_details(const rr_plot_struct* s, char* stock, size_t stock_n, char* bench, size_t bench_n) {
	char part[64];
	char money[32];
	stock[0] = 0;
	bench[0] = 0;
	if (s->storages > 0) {
		snprintf(part, sizeof(part), "%d/%d storage stocked", s->storages_stocked, s->storages);
		plot_text_append(stock, stock_n, part, nullptr);
	}

	if (s->racks > 0) {
		rr_fmt_money(money, sizeof(money), s->rack_value);
		snprintf(part, sizeof(part), "%d rack%s, %d cargo %s", s->racks, s->racks == 1 ? "" : "s", s->rack_cargo, money);
		plot_text_append(stock, stock_n, stock[0] ? " | " : "", part);
	}

	if (s->bench_cargo > 0) {
		rr_fmt_money(money, sizeof(money), s->bench_value);
		snprintf(bench, bench_n, "%d on workbenches %s", s->bench_cargo, money);
	}
}

static void plot_defense_text(const rr_plot_struct* s, const int* decoders, int ndecoders, char* out, size_t n) {
	char part[24];
	out[0] = 0;
	if (s->defense_points < 0) {
		snprintf(out, n, "?");
		return;
	}

	snprintf(out, n, "%d%s", s->defense_points, s->defense_empty ? "" : "+");
	for (int i = 0; i < ndecoders && i < RR_PLOT_MAX_DECODERS; ++i) {
		snprintf(part, sizeof(part), "%d", rr_decoders_needed(s->defense_points, decoders[i]));
		plot_text_append(out, n, i ? " / " : "   ", part);
	}
}

static void house_refresh() {
	DWORD now = GetTickCount();
	if (g_house_at && now - g_house_at < 250)
		return;

	g_house_at = now;
	g_house_n = rr_plot_infos(g_house_infos, RR_PLOT_MAX_INFOS, g_house_decoders, &g_house_ndecoders);
	if (g_house_ndecoders > RR_PLOT_MAX_DECODERS)
		g_house_ndecoders = RR_PLOT_MAX_DECODERS;

	if (g_house_ndecoders < 0)
		g_house_ndecoders = 0;
}

static const rr_plot_info* house_info(int32_t id) {
	for (int i = 0; i < g_house_n; ++i) {
		if (g_house_infos[i].id == id)
			return &g_house_infos[i];
	}

	return nullptr;
}

static void draw_card_lines_ex(float x, float y, const char* title, const card_line* lines, int n, RGBA bar_col, const RR_ICON* icon, float icon_px, float alpha) {
	const float pad = 6.0f;
	const float bar = 2.5f;
	const float gap = 6.0f;
	const float title_px = 9.5f;
	const float radius = 4.0f;
	const float tri = 4.5f;
	const float max_w = 190.0f;
	float text_w = 0.0f;
	float h = 0.0f;
	float icon_w = 0.0f;
	int has_title = title && title[0];
	RGBA panel = CARD_PANEL;
	RGBA border = CARD_BORDER;
	RGBA title_col = CARD_TITLE;

	if (alpha < 1.0f) {
		unsigned a = static_cast<unsigned>(alpha * 255.0f);
		panel = (panel & 0x00FFFFFFu) | ((RA(panel) * a / 255u) << 24);
		border = (border & 0x00FFFFFFu) | (a << 24);
		title_col = (title_col & 0x00FFFFFFu) | (a << 24);
		bar_col = (bar_col & 0x00FFFFFFu) | (a << 24);
	}

	if (has_title) {
		gpu_font(title_px);
		text_w = r_text_width(title);
		h += 11.0f;
	}

	for (int i = 0; i < n; ++i) {
		gpu_font(lines[i].m_px);
		float lw = r_text_width(lines[i].m_text.c_str());
		if (lw > text_w)
			text_w = lw;

		h += lines[i].m_px * 1.25f;
	}

	if (icon && icon_px > 0.0f) {
		float s = icon_px / static_cast<float>(icon->w > icon->h ? icon->w : icon->h);
		icon_w = static_cast<float>(icon->w) * s;
		if (!has_title && !n) {
			icon_draw(icon, x, y - icon_px * 0.5f - tri - 3.0f, icon_px, alpha);
			r_fill_tri(x - tri, y - tri - 3.0f, x + tri, y - tri - 3.0f, x, y - 3.0f, CARD_ACCENT);
			return;
		}

		if (icon_px + 4.0f > h)
			h = icon_px + 4.0f;
	}

	if (text_w > max_w)
		text_w = max_w;

	float w = pad + bar + gap + (icon_w > 0.0f ? icon_w + gap : 0.0f) + text_w + (has_title ? 10.0f : 0.0f) + pad;
	h += pad * 2.0f - 2.0f;
	float left = x - w * 0.5f;
	float top = y - h - tri - 3.0f;
	RGBA accent = CARD_ACCENT;
	if (alpha < 1.0f)
		accent = (accent & 0x00FFFFFFu) | (static_cast<unsigned>(alpha * 255.0f) << 24);

	RGBA glow = (accent & 0x00FFFFFFu) | ((RA(accent) * 36u / 255u) << 24);
	r_fill_round(left - 1.0f, top - 1.0f, w + 2.0f, h + 2.0f, radius + 1.0f, glow);
	r_fill_round(left, top, w, h, radius, panel);
	r_round(left, top, w, h, radius, border, 1.0f);
	r_fill_round(left + 2.0f, top + 4.0f, bar, h - 8.0f, 1.0f, accent);
	r_fill_tri(x - tri, top + h - 0.5f, x + tri, top + h - 0.5f, x, top + h + tri, accent);

	float tx = left + pad + bar + gap;
	if (icon_w > 0.0f) {
		icon_draw(icon, tx + icon_w * 0.5f, top + h * 0.5f, icon_px, alpha);
		tx += icon_w + gap;
	}

	float ty = top + pad - 2.0f;
	if (has_title) {
		gpu_font(title_px);
		r_fill_ellipse(tx + 3.0f, ty + 6.0f, 3.0f, 3.0f, bar_col);
		r_text(tx + 10.0f, ty, title, title_col, RT_LEFT);
		ty += 11.0f;
	}

	for (int i = 0; i < n; ++i) {
		RGBA c = lines[i].m_color;
		if (alpha < 1.0f)
			c = (c & 0x00FFFFFFu) | (static_cast<unsigned>(alpha * 255.0f) << 24);

		gpu_font(lines[i].m_px);
		r_text(tx, ty, lines[i].m_text.c_str(), c, RT_LEFT);
		ty += lines[i].m_px * 1.25f;
	}
}

static void draw_simple_marker(float x, float y, const char* title, const card_line* lines, int n, RGBA title_col, const RR_ICON* icon, float icon_px, float alpha) {
	const float title_px = 11.0f;
	const float line_gap = 2.0f;
	int has_title = title && title[0];
	float ty = y;
	RGBA t_col = title_col;
	if (alpha < 1.0f) {
		unsigned a = static_cast<unsigned>(alpha * 255.0f);
		t_col = (t_col & 0x00FFFFFFu) | ((RA(t_col) * a / 255u) << 24);
	}

	if (icon && icon_px > 0.0f)
		icon_draw(icon, x, y - icon_px * 0.5f - 2.0f, icon_px, alpha);

	if (has_title) {
		gpu_font(title_px);
		r_text(x + 1.0f, ty + 1.0f, title, RARGB(220, 0, 0, 0), RT_CENTER);
		r_text(x, ty, title, t_col, RT_CENTER);
		ty += title_px + line_gap;
	}

	for (int i = 0; i < n; ++i) {
		RGBA c = lines[i].m_color;
		if (alpha < 1.0f)
			c = (c & 0x00FFFFFFu) | (static_cast<unsigned>(alpha * 255.0f * RA(c) / 255.0f) << 24);

		gpu_font(lines[i].m_px);
		r_text(x + 1.0f, ty + 1.0f, lines[i].m_text.c_str(), RARGB(200, 0, 0, 0), RT_CENTER);
		r_text(x, ty, lines[i].m_text.c_str(), c, RT_CENTER);
		ty += lines[i].m_px * 1.25f;
	}
}

static int draw_house_marker(const rr_player* p, float x, float y, const RR_ICON* icon) {
	if (!g_cfg.hv_marker)
		return 0;

	if (g_cfg.hv_on)
		return 1;

	house_refresh();
	const rr_plot_info* info = house_info(p->id);
	int known = info && info->known;
	rr_plot_totals totals{};
	const rr_plot_struct* main_struct = nullptr;
	int raided = 0;
	int racks = 0;
	int rack_count = 0;
	int bench_count = 0;
	long long rack_value = 0;
	long long bench_value = 0;

	if (known) {
		rr_plot_totals_compute(info, &totals);
		for (int i = 0; i < info->nstructs && i < RR_PLOT_MAX_STRUCTS; ++i) {
			const rr_plot_struct* s = &info->structs[i];
			if (s->raided)
				raided = 1;

			if (s->kind == RR_PLOT_MAIN && !main_struct)
				main_struct = s;

			racks += s->racks;
			rack_count += s->rack_cargo;
			rack_value += s->rack_value;
			bench_count += s->bench_cargo;
			bench_value += s->bench_value;
		}
	}

	if (g_cfg.hv_min_value > 0 && (!known || totals.total < static_cast<long long>(g_cfg.hv_min_value) * 1000ll))
		return 1;

	card_line lines[12];
	char value[32];
	char cashcargo[80];
	char defense[64];
	char decoders[64];
	char containers[40];
	char table_cargo[48];
	char rack_cargo[48];
	char storage[40];
	char dist[24];
	char money[32];
	char other[32];
	int n = 0;

	if (!known) {
		lines[n++] = { info ? "No data replicated" : "Out of scan range", CARD_MUTED, 8.0f };
	} else {
		if (g_cfg.hv_mk_value) {
			rr_fmt_money(value, sizeof(value), totals.total);
			lines[n++] = { value, PLOT_MONEY_COL, 11.0f };
		}

		cashcargo[0] = 0;
		if (g_cfg.hv_mk_cash && info->has_laundry) {
			rr_fmt_money(money, sizeof(money), totals.cash);
			snprintf(cashcargo, sizeof(cashcargo), "Cash %s", money);
		}

		if (g_cfg.hv_mk_cargo && totals.cargo_count > 0) {
			rr_fmt_money(other, sizeof(other), totals.cargo);
			snprintf(cashcargo + strlen(cashcargo), sizeof(cashcargo) - strlen(cashcargo), "%sCargo %s (%d)", cashcargo[0] ? "  " : "", other, totals.cargo_count);
		}

		if (cashcargo[0])
			lines[n++] = { cashcargo, CARD_TITLE, 8.0f };

		if (g_cfg.hv_mk_table_cargo && bench_count > 0) {
			rr_fmt_money(money, sizeof(money), bench_value);
			snprintf(table_cargo, sizeof(table_cargo), "Table cargo %s (%d)", money, bench_count);
			lines[n++] = { table_cargo, CARD_TITLE, 8.0f };
		}

		if (g_cfg.hv_mk_rack_cargo && rack_count > 0) {
			rr_fmt_money(money, sizeof(money), rack_value);
			snprintf(rack_cargo, sizeof(rack_cargo), "Rack cargo %s (%d)", money, rack_count);
			lines[n++] = { rack_cargo, CARD_TITLE, 8.0f };
		}

		if (g_cfg.hv_mk_defense && main_struct && main_struct->defense_points >= 0) {
			snprintf(defense, sizeof(defense), "Defense %d%s", main_struct->defense_points, main_struct->defense_empty ? "" : "+");
			lines[n++] = { defense, CARD_ACCENT, 8.0f };
		}

		if (g_cfg.hv_mk_decoders && main_struct && main_struct->defense_points >= 0 && g_house_ndecoders > 0) {
			snprintf(decoders, sizeof(decoders), "Decoders");
			for (int i = 0; i < g_house_ndecoders && i < RR_PLOT_MAX_DECODERS; ++i) {
				snprintf(other, sizeof(other), "%d", rr_decoders_needed(main_struct->defense_points, g_house_decoders[i]));
				plot_text_append(decoders, sizeof(decoders), i ? " / " : " ", other);
			}

			lines[n++] = { decoders, CARD_ACCENT, 8.0f };
		}

		if (g_cfg.hv_mk_containers && (totals.storages > 0 || racks > 0)) {
			snprintf(containers, sizeof(containers), "Containers %d", totals.storages + racks);
			lines[n++] = { containers, CARD_MUTED, 8.0f };
		}

		if (g_cfg.hv_mk_storage && totals.storages > 0) {
			snprintf(storage, sizeof(storage), "Storage %d/%d stocked", totals.storages_stocked, totals.storages);
			lines[n++] = { storage, CARD_MUTED, 8.0f };
		}

		if (g_cfg.hv_mk_raid && raided)
			lines[n++] = { "RAIDED", PLOT_WARN_COL, 8.0f };
	}

	if (g_cfg.wo_house_p_dist) {
		snprintf(dist, sizeof(dist), "%.0f m", p->dist);
		lines[n++] = { dist, CARD_MUTED, 8.0f };
	}

	draw_card_lines_ex(x, y, g_cfg.hv_mk_owner && p->name[0] ? p->name : "House", lines, n, slot_color(BR_COL_HOUSE), icon, static_cast<float>(g_cfg.loot_icon_px), 1.0f);
	return 1;
}

static float plot_panel_body(float x, float y, int draw, const rr_plot_info* info, float dist, const int* decoders, int ndecoders) {
	const float left = x + PLOT_PANEL_PAD;
	const float right = x + PLOT_PANEL_W - PLOT_PANEL_PAD;
	rr_plot_totals totals{};
	char text[96];
	char money[32];
	char other[32];
	float cy = y + PLOT_PANEL_PAD;
	int n = info->nstructs > RR_PLOT_MAX_STRUCTS ? RR_PLOT_MAX_STRUCTS : info->nstructs;
	rr_plot_totals_compute(info, &totals);

	if (draw) {
		gpu_font(12.0f);
		r_text(left, cy, info->owner[0] ? info->owner : "No owner", CARD_TITLE, RT_LEFT);
		gpu_font(9.5f);
		snprintf(text, sizeof(text), "%.0f m", dist);
		r_text(right, cy + 2.0f, text, CARD_MUTED, RT_RIGHT);
	}

	cy += 17.0f;
	if (!info->known) {
		if (draw) {
			gpu_font(10.0f);
			r_text(left, cy, "No data replicated for this house", CARD_MUTED, RT_LEFT);
		}

		return cy + 14.0f + PLOT_PANEL_PAD - y;
	}

	if (draw) {
		gpu_font(8.5f);
		r_text(left, cy, "KNOWN VALUE", CARD_MUTED, RT_LEFT);
		rr_fmt_money(money, sizeof(money), totals.total);
		gpu_font(18.0f);
		r_text(left, cy + 10.0f, money, PLOT_MONEY_COL, RT_LEFT);
	}

	cy += 34.0f;
	if (draw) {
		gpu_font(10.0f);
		if (info->has_laundry) {
			rr_fmt_money(money, sizeof(money), info->dirty);
			rr_fmt_money(other, sizeof(other), info->clean);
			snprintf(text, sizeof(text), "Laundry: %s dirty, %s clean%s", money, other, info->laundering ? " (running)" : "");
			r_text(left, cy, text, CARD_TITLE, RT_LEFT);
		} else {
			if (info->laundry_diag[0])
				snprintf(text, sizeof(text), "Laundry: no data (%s)", info->laundry_diag);
			else
				snprintf(text, sizeof(text), "Laundry: no data");

			r_text(left, cy, text, CARD_MUTED, RT_LEFT);
		}

		rr_fmt_money(money, sizeof(money), totals.cargo);
		snprintf(text, sizeof(text), "Cargo: %s in %d pieces", money, totals.cargo_count);
		r_text(left, cy + 13.0f, text, CARD_TITLE, RT_LEFT);
		if (totals.storages > 0) {
			snprintf(text, sizeof(text), "Storage %d/%d stocked", totals.storages_stocked, totals.storages);
			r_text(right, cy + 13.0f, text, CARD_MUTED, RT_RIGHT);
		}
	}

	cy += 30.0f;
	if (draw) {
		r_fill(left, cy - 3.0f, PLOT_PANEL_W - PLOT_PANEL_PAD * 2.0f, 1.0f, CARD_BORDER);
		gpu_font(8.5f);
		r_text(left, cy + 2.0f, "STRUCTURES", CARD_MUTED, RT_LEFT);
		snprintf(text, sizeof(text), "DEFENSE");
		for (int i = 0; i < ndecoders && i < RR_PLOT_MAX_DECODERS; ++i) {
			snprintf(other, sizeof(other), "%d", decoders[i]);
			plot_text_append(text, sizeof(text), i ? " / " : "   DECODERS ", other);
		}

		if (ndecoders > 0)
			plot_text_append(text, sizeof(text), " PT", nullptr);

		r_text(right, cy + 2.0f, text, CARD_MUTED, RT_RIGHT);
	}

	cy += 16.0f;
	if (!n) {
		if (draw) {
			gpu_font(10.0f);
			r_text(left, cy, "Empty plot", CARD_MUTED, RT_LEFT);
		}

		cy += 14.0f;
	}

	for (int i = 0; i < n; ++i) {
		const rr_plot_struct* s = &info->structs[i];
		char stock[96];
		char bench[64];
		plot_struct_details(s, stock, sizeof(stock), bench, sizeof(bench));
		if (draw) {
			gpu_font(11.0f);
			r_text(left, cy, s->name, CARD_TITLE, RT_LEFT);
			float name_w = r_text_width(s->name);
			if (s->raided) {
				gpu_font(8.5f);
				r_text(left + name_w + 6.0f, cy + 2.0f, "RAIDED", PLOT_WARN_COL, RT_LEFT);
			}

			plot_defense_text(s, decoders, ndecoders, text, sizeof(text));
			gpu_font(10.0f);
			r_text(right, cy + 1.0f, text, s->defense_points < 0 ? CARD_MUTED : CARD_ACCENT, RT_RIGHT);
		}

		cy += 14.0f;
		if (stock[0]) {
			if (draw) {
				gpu_font(9.0f);
				r_text(left + 4.0f, cy, stock, CARD_MUTED, RT_LEFT);
			}

			cy += 11.0f;
		}

		if (bench[0]) {
			if (draw) {
				gpu_font(9.0f);
				r_text(left + 4.0f, cy, bench, CARD_MUTED, RT_LEFT);
			}

			cy += 11.0f;
		}

		cy += 4.0f;
	}

	if (draw) {
		gpu_font(8.5f);
		r_text(left, cy, "Cash in laundry + cargo exchange value", CARD_MUTED, RT_LEFT);
	}

	cy += 11.0f;
	return cy + PLOT_PANEL_PAD - y;
}

static void draw_plot_panel(const rr_camera* cam, int vw, int vh, const br_config* b) {
	if (!cam || !cam->valid)
		return;

	house_refresh();
	const rr_plot_info* best = nullptr;
	float best_score = 0.0f;
	float best_x = 0.0f;
	float best_dist = 0.0f;
	int best_on_screen = 0;

	for (int i = 0; i < g_house_n; ++i) {
		const rr_plot_info* info = &g_house_infos[i];
		rr_v3 pos = { info->x, info->y, info->z };
		float dx = pos.x - cam->pos.x;
		float dy = pos.y - cam->pos.y;
		float dz = pos.z - cam->pos.z;
		float dist = sqrtf(dx * dx + dy * dy + dz * dz);
		if (!std::isfinite(dist) || dist > static_cast<float>(b->hv_range))
			continue;

		float sx = 0.0f;
		float sy = 0.0f;
		int on_screen = game_w2s(cam, &pos, vw, vh, &sx, &sy) && sx >= 0.0f && sx < static_cast<float>(vw) && sy >= 0.0f && sy < static_cast<float>(vh);
		float score = 0.0f;
		if (b->hv_fov_px > 0) {
			if (!on_screen)
				continue;

			score = hypotf(sx - static_cast<float>(vw) * 0.5f, sy - static_cast<float>(vh) * 0.5f);
			if (score > static_cast<float>(b->hv_fov_px))
				continue;
		} else {
			if (!on_screen && dist > 40.0f)
				continue;

			score = on_screen ? hypotf(sx - static_cast<float>(vw) * 0.5f, sy - static_cast<float>(vh) * 0.5f) : 100000.0f + dist;
		}

		if (best && score >= best_score)
			continue;

		best = info;
		best_score = score;
		best_x = sx;
		best_dist = dist;
		best_on_screen = on_screen;
	}

	if (!best) {
		g_panel_house_id = -1;
		return;
	}

	g_panel_house_id = best->id;
	float h = plot_panel_body(0.0f, 0.0f, 0, best, best_dist, g_house_decoders, g_house_ndecoders);
	float x = best_on_screen ? (best_x + 28.0f) : (static_cast<float>(vw) - PLOT_PANEL_W - 24.0f);
	float y = static_cast<float>(vh) * 0.5f - h * 0.5f;
	if (x + PLOT_PANEL_W > static_cast<float>(vw) - 8.0f)
		x = best_on_screen ? best_x - 28.0f - PLOT_PANEL_W : static_cast<float>(vw) - 8.0f - PLOT_PANEL_W;

	if (x < 8.0f)
		x = 8.0f;

	if (y + h > static_cast<float>(vh) - 8.0f)
		y = static_cast<float>(vh) - 8.0f - h;

	if (y < 8.0f)
		y = 8.0f;

	r_fill_round(x, y, PLOT_PANEL_W, h, 6.0f, CARD_PANEL);
	r_round(x, y, PLOT_PANEL_W, h, 6.0f, CARD_BORDER, 1.0f);
	r_fill_round(x + 3.0f, y + 8.0f, 2.5f, h - 16.0f, 1.0f, best->known ? CARD_ACCENT : CARD_MUTED);
	plot_panel_body(x, y, 1, best, best_dist, g_house_decoders, g_house_ndecoders);
}

static int marker_prepare(const rr_player* p, br_config* b, int combat, const rr_camera* cam, int vw, int vh, marker_item* m) {
	int max_dist = b->loot_distance;
	memset(m, 0, sizeof(*m));
	m->m_p = p;
	m->m_alpha = 1.0f;
	m->m_cat = -1;

	if (p->is_vehicle) {
		br_world_obj w = config_world_obj(b, RR_WO_VEH);
		if (!*w.on || (combat && b->cb_hide_vehicles))
			return 0;

		m->m_kind = MK_VEHICLE;
		m->m_color = slot_color(w.color);
		max_dist = *w.dist;
		m->m_show_icon = *w.icon;
		m->m_show_name = *w.name;
		m->m_show_dist = *w.distance;
		m->m_show_state = *w.state;
		m->m_group_ok = b->lg_vehicles;
		if (b->veh_fade_on) {
			float start = static_cast<float>(b->veh_fade_start);
			float end = static_cast<float>(b->veh_fade_end);
			if (end <= start)
				end = start + 1.0f;

			if (p->dist >= end)
				return 0;

			if (p->dist > start)
				m->m_alpha = 1.0f - (p->dist - start) / (end - start);
		}

		if (p->dist > max_dist)
			return 0;
	} else {
		int wk = -1;
		int cat = -1;
		int combat_hide = 0;
		switch (p->is_loot) {
		case 1:
		case 2:
			if (p->is_loot == 1 && !b->show_loot)
				return 0;

			if (p->is_loot == 2 && !b->show_loot_nodes)
				return 0;

			if (p->is_loot == 2 && p->loot_group) {
				wk = p->loot_group == 1 ? RR_WO_TRASH : RR_WO_FUSE;
				m->m_kind = p->loot_group == 1 ? MK_TRASH : MK_FUSE;
				combat_hide = p->loot_group == 1 ? b->cb_hide_trash : b->cb_hide_fuse;
				m->m_group_ok = p->loot_group == 1 ? b->lg_trash : b->lg_fuse;
				break;
			}

			if (!config_loot_rarity_visible(b, p->loot_rarity))
				return 0;

			cat = p->loot_cat;
			break;
		case 5:
			cat = RR_LC_BAG;
			break;
		case 8:
			cat = RR_LC_CARGO;
			break;
		case 11:
			cat = RR_LC_MONEY;
			break;
		case 3:
			if (!b->show_containers)
				return 0;

			m->m_kind = MK_CONTAINER;
			m->m_color = RRGB(255, 190, 92);
			break;
		case 4:
			if (!b->show_doors)
				return 0;

			m->m_kind = MK_DOOR;
			m->m_color = RRGB(185, 166, 255);
			break;
		case 6:
			if (!b->show_vehicle_loot)
				return 0;

			m->m_kind = MK_VEHICLE_LOOT;
			m->m_color = RRGB(105, 178, 255);
			break;
		case 7:
			wk = RR_WO_HOUSE;
			m->m_kind = MK_HOUSE;
			combat_hide = b->cb_hide_houses;
			m->m_group_ok = b->lg_houses;
			break;
		case 9:
			wk = RR_WO_CAM;
			m->m_kind = MK_CAMERA;
			combat_hide = b->cb_hide_cameras;
			m->m_group_ok = b->lg_cameras;
			break;
		case 10:
			wk = RR_WO_HIDE;
			m->m_kind = MK_HIDE;
			combat_hide = b->cb_hide_hide;
			m->m_group_ok = b->lg_hide;
			break;
		case 12:
			wk = RR_WO_BUYER;
			m->m_kind = MK_BUYER;
			combat_hide = b->cb_hide_buyers;
			break;
		default:
			return 0;
		}

		if (cat >= 0) {
			br_loot_cat c = config_loot_cat(b, cat);
			int hide[RR_LC_COUNT] = {
				b->cb_hide_weapons,
				b->cb_hide_equipment,
				b->cb_hide_ammo,
				b->cb_hide_objects,
				b->cb_hide_cargo,
				b->cb_hide_money,
				b->cb_hide_bags
			};
			if (!c.on || !*c.on || (combat && hide[cat]))
				return 0;

			m->m_kind = MK_LOOT;
			m->m_cat = cat;
			m->m_color = slot_color(c.color);
			max_dist = *c.dist;
			m->m_show_icon = *c.icon;
			m->m_show_name = *c.name;
			m->m_show_price = *c.price;
			m->m_show_rarity = *c.rarity;
			m->m_show_dist = *c.distance;
			m->m_group_ok = b->lg_loot;
		} else if (wk >= 0) {
			br_world_obj w = config_world_obj(b, wk);
			if (!*w.on || (combat && combat_hide))
				return 0;

			m->m_color = slot_color(w.color);
			max_dist = *w.dist;
			m->m_show_icon = *w.icon;
			m->m_show_name = *w.name;
			m->m_show_dist = *w.distance;
			m->m_show_state = *w.state;
		} else {
			m->m_show_icon = 1;
			m->m_show_name = 1;
			m->m_show_dist = 1;
		}

		if (p->dist > max_dist)
			return 0;
	}

	if (!game_w2s(cam, &p->pos, vw, vh, &m->m_x, &m->m_y))
		return 0;

	if (b->loot_icons && m->m_show_icon)
		m->m_icon = icon_find(p->icon);

	return 1;
}

static void rr_pretty_id(const char* id, char* out, size_t n) {
	size_t o = 0;
	int run = 0;
	char prev = 0;
	if (!out || !n)
		return;

	while (id && *id && o + 2 < n) {
		char c = *id++;
		int upper = c >= 'A' && c <= 'Z';
		int digit = c >= '0' && c <= '9';
		int prev_upper = prev >= 'A' && prev <= 'Z';
		int prev_lower = prev >= 'a' && prev <= 'z';
		int prev_digit = prev >= '0' && prev <= '9';
		int next_lower = *id >= 'a' && *id <= 'z';
		if (c == '_' || c == '-' || c == '.') {
			if (o && out[o - 1] != ' ')
				out[o++] = ' ';

			prev = ' ';
			run = 0;
			continue;
		}

		if (run) {
			int split = 0;
			if (upper && (prev_lower || prev_digit || (prev_upper && next_lower)))
				split = 1;
			else if (digit && prev_lower && run >= 3)
				split = 1;

			if (split) {
				out[o++] = ' ';
				run = 0;
			}
		}

		out[o++] = c;
		++run;
		prev = c;
	}

	while (o && out[o - 1] == ' ')
		--o;

	out[o] = 0;
}

static void marker_title(const marker_item* m, char* out, size_t n) {
	const rr_player* p = m->m_p;
	out[0] = 0;
	switch (m->m_kind) {
	case MK_LOOT:
		if (p->is_loot == 11 || p->is_loot == 5)
			snprintf(out, n, "%s", p->name[0] ? p->name : "Loot");
		else
			rr_pretty_id(p->name[0] ? p->name : "loot", out, n);

		break;
	case MK_TRASH:
		snprintf(out, n, "%s", "Trash bin");
		break;
	case MK_FUSE:
		snprintf(out, n, "%s", "Fuse box");
		break;
	case MK_CAMERA:
		snprintf(out, n, "%s", "Camera");
		break;
	case MK_HIDE:
		snprintf(out, n, "%s", "Hide spot");
		break;
	case MK_VEHICLE:
		snprintf(out, n, "%s", p->name[0] ? p->name : (p->is_vehicle == 2 ? "Helicopter" : "Car"));
		break;
	case MK_CONTAINER:
		snprintf(out, n, "%s", "Container");
		break;
	case MK_DOOR:
		snprintf(out, n, "%s", p->name[0] ? p->name : "Door");
		break;
	case MK_VEHICLE_LOOT:
		snprintf(out, n, "%s", "Vehicle loot");
		break;
	case MK_BUYER:
		snprintf(out, n, "%s", "Sale table");
		break;
	default:
		snprintf(out, n, "%s", p->name);
		break;
	}
}

static void marker_draw(const marker_item* m, br_config* b) {
	const rr_player* p = m->m_p;
	card_line lines[8];
	char title[RR_NAME_MAX + 16];
	char dist[24];
	char money[32];
	char item[RR_NAME_MAX + 8];
	char speed[24];
	char driver[RR_NAME_MAX + 12];
	char occ[24];
	char table[32];
	int n = 0;
	int rarity = (p->loot_rarity >= 1 && p->loot_rarity <= 6) ? p->loot_rarity : 0;
	float icon_px = static_cast<float>(b->loot_icon_px);

	if (m->m_kind == MK_HOUSE && draw_house_marker(p, m->m_x, m->m_y, m->m_icon))
		return;

	marker_title(m, title, sizeof(title));
	if (m->m_kind == MK_TRASH || m->m_kind == MK_FUSE) {
		if (m->m_show_name && p->name[0]) {
			rr_pretty_id(p->name, item, sizeof(item));
			lines[n++] = { item, rarity ? k_rarity_colors[rarity] : CARD_TITLE, 8.0f };
		}
	} else if (m->m_kind == MK_LOOT) {
		if (m->m_show_rarity && rarity)
			lines[n++] = { rarity_name(rarity), k_rarity_colors[rarity], 8.0f };

		if (m->m_show_price && p->loot_price >= 0) {
			rr_fmt_money(money, sizeof(money), p->loot_price);
			lines[n++] = { money, PLOT_MONEY_COL, 8.0f };
		}
	} else if (m->m_kind == MK_CAMERA) {
		if (m->m_show_state)
			lines[n++] = { p->loot_group ? "Broken" : "Active", p->loot_group ? CARD_MUTED : RRGB(255, 86, 86), 8.0f };
	} else if (m->m_kind == MK_HIDE) {
		if (m->m_show_state)
			lines[n++] = { p->loot_group ? "Occupied" : "Free", p->loot_group ? RRGB(255, 113, 149) : PLOT_MONEY_COL, 8.0f };
	} else if (m->m_kind == MK_VEHICLE) {
		if (b->wo_veh_p_type)
			lines[n++] = { p->is_vehicle == 2 ? "Helicopter" : "Car", CARD_MUTED, 8.0f };

		if (b->wo_veh_p_owner && p->role[0]) {
			RGBA rc = role_color(p->role);
			lines[n++] = { p->role, rc ? rc : CARD_MUTED, 8.0f };
		}

		if (b->wo_veh_p_driver && p->veh_driver[0]) {
			snprintf(driver, sizeof(driver), "Driver: %s", p->veh_driver);
			lines[n++] = { driver, CARD_TITLE, 8.0f };
		}

		if (m->m_show_state) {
			std::string state;
			if (p->veh_rented == 1)
				state = "Rented";
			else if (p->veh_unowned == 1)
				state = "Unowned";
			else if (p->occupants_known && p->occupants > 0) {
				snprintf(occ, sizeof(occ), "Occupied [%d]", p->occupants);
				state = occ;
			} else if (p->veh_engine == 0 && !p->veh_driver[0])
				state = "Parked";

			if (!state.empty())
				lines[n++] = { state, CARD_MUTED, 8.0f };
		}

		if (b->wo_veh_p_speed && p->veh_speed >= 0.0f) {
			snprintf(speed, sizeof(speed), "%.0f km/h", p->veh_speed * 3.6f);
			lines[n++] = { speed, CARD_TITLE, 8.0f };
		}

		if (b->wo_veh_p_engine && p->veh_engine >= 0)
			lines[n++] = { p->veh_engine ? "Engine on" : "Engine off", p->veh_engine ? PLOT_MONEY_COL : CARD_MUTED, 8.0f };
	} else if (m->m_kind == MK_HOUSE) {
		lines[n++] = { "Player house", CARD_MUTED, 8.0f };
	} else if (m->m_kind == MK_BUYER) {
		if (m->m_show_state) {
			if (p->loot_price >= 0) {
				rr_fmt_money(money, sizeof(money), p->loot_price);
				snprintf(item, sizeof(item), "%s %s", "Buyer cash", money);
				lines[n++] = { item, PLOT_MONEY_COL, 8.0f };
			}

			if (p->loot_extra > 0) {
				rr_fmt_money(table, sizeof(table), p->loot_extra);
				snprintf(driver, sizeof(driver), "%s %s", "On table", table);
				lines[n++] = { driver, RRGB(255, 190, 92), 8.0f };
			}
		}
	}

	if (m->m_show_dist) {
		snprintf(dist, sizeof(dist), "%.0f m", p->dist);
		lines[n++] = { dist, CARD_MUTED, 9.0f };
	}

	draw_simple_marker(m->m_x, m->m_y, m->m_show_name ? title : "", lines, n, m->m_color, m->m_icon, icon_px, m->m_alpha);
}

static void draw_markers(marker_item* mk, int n, br_config* b, int vh) {
	const float radius = b->lg_on ? static_cast<float>(vh) * static_cast<float>(b->lg_radius) / 100.0f : 0.0f;
	const float min_m = static_cast<float>(b->lg_min_m);
	for (int i = 0; i < n; ++i) {
		marker_item* a = &mk[i];
		if (a->m_grouped)
			continue;

		int count = 1;
		long long total = a->m_p->loot_price > 0 ? a->m_p->loot_price : 0;
		float sx = a->m_x;
		float sy = a->m_y;
		float nearest = a->m_p->dist;
		const marker_item* best = a;

		if (b->lg_on && a->m_group_ok && a->m_p->dist >= min_m) {
			for (int j = i + 1; j < n; ++j) {
				marker_item* c = &mk[j];
				if (c->m_grouped || !c->m_group_ok || c->m_p->dist < min_m)
					continue;

				float dx = c->m_x - a->m_x;
				float dy = c->m_y - a->m_y;
				if (dx * dx + dy * dy > radius * radius)
					continue;

				c->m_grouped = 1;
				++count;
				sx += c->m_x;
				sy += c->m_y;
				if (c->m_p->loot_price > 0)
					total += c->m_p->loot_price;

				if (c->m_p->dist < nearest)
					nearest = c->m_p->dist;

				if (c->m_p->loot_price > best->m_p->loot_price)
					best = c;
			}
		}

		if (count < 2) {
			marker_draw(a, b);
			continue;
		}

		card_line lines[3];
		char title[32];
		char money[32];
		char dist[24];
		int ln = 0;
		snprintf(title, sizeof(title), "%d %s", count, "markers");
		if (total > 0) {
			rr_fmt_money(money, sizeof(money), total);
			lines[ln++] = { money, PLOT_MONEY_COL, 8.0f };
		}

		snprintf(dist, sizeof(dist), "%.0f m", nearest);
		lines[ln++] = { dist, CARD_MUTED, 8.0f };
		draw_card_lines_ex(sx / static_cast<float>(count), sy / static_cast<float>(count), title, lines, ln, best->m_color, best->m_icon, static_cast<float>(b->loot_icon_px), 1.0f);
	}
}

void draw_esp(const rr_player* arr, int n, const rr_camera* cam, int vw, int vh) {
	int nmk = 0;
	g_cfg.telem_cham_n = 0;
	if (!g_cfg.enabled)
		return;

	if (!arr || !cam || !cam->valid || n < 0)
		n = 0;

	int combat = combat_active(&g_cfg);
	icons_ready();
	float line_w = static_cast<float>(g_cfg.line_w < 1 ? 1 : (g_cfg.line_w > 4 ? 4 : g_cfg.line_w));
	if (vw < 16 || vh < 16)
		return;

	if (n > RR_MAX_PLAYERS)
		n = RR_MAX_PLAYERS;

	for (int i = 0; i < n; ++i) {
		const rr_player* p = &arr[i];
		g_visible[i] = 1;
		if (!g_cfg.los_on || !p->valid || p->local || p->is_loot || p->is_vehicle || p->hidden_in_object)
			continue;

		if (g_cfg.max_distance > 0 && p->dist > static_cast<float>(g_cfg.max_distance) / 100.0f)
			continue;

		if (!rr_relationship_allowed(p->relationships, g_cfg.show_clan, g_cfg.show_police, 1) || (p->is_friend && g_cfg.friends_hide))
			continue;

		g_visible[i] = static_cast<signed char>(target_visible(p, cam));
	}

	if (g_cfg.cham_on && n > 0) {
		cham_look look{};
		look.m_style = g_cfg.cham_style;
		look.m_opacity = static_cast<float>(g_cfg.cham_opacity) / 100.0f;
		look.m_rim = static_cast<float>(g_cfg.cham_rim) / 100.0f;
		look.m_outline_px = static_cast<float>(g_cfg.cham_outline_px);
		look.m_outline = slot_color(BR_COL_CHAM_OUTLINE);
		for (int pass = 0; pass < 2; ++pass) {
			look.m_pass = pass;
			if (pass == 0 && !g_cfg.cham_outline) {
				gpu_mesh_flush_depth(0);
				continue;
			}

			for (int i = 0; i < n; ++i) {
				const rr_player* p = &arr[i];
				if (!p->valid || (p->local && !g_cfg.show_self) || p->is_loot ||
					(g_cfg.max_distance > 0 && p->dist > static_cast<float>(g_cfg.max_distance) / 100.0f))
					continue;

				if (p->is_vehicle || !p->cham_valid)
					continue;

				if (!rr_relationship_allowed(p->relationships, g_cfg.show_clan, g_cfg.show_police, 1) || (p->is_friend && g_cfg.friends_hide))
					continue;

				float fx = 0.0f;
				float fy = 0.0f;
				float hx = 0.0f;
				float hy = 0.0f;
				if (!game_w2s(cam, &p->pos, vw, vh, &fx, &fy) && !game_w2s(cam, &p->head, vw, vh, &hx, &hy))
					continue;

				look.m_fill = p->dead ? slot_color(BR_COL_DOWNED) : slot_color(g_visible[i] ? BR_COL_CHAM_VISIBLE : BR_COL_CHAM_HIDDEN);
				if (mesh_append(&g_cham_mesh, p, cam, vw, vh, &look) && pass == 1)
					++g_cfg.telem_cham_n;
			}

			gpu_mesh_flush_depth(pass == 1);
		}
	}

	if (rr_camera_far_held()) {
		gpu_font(14.0f);
		r_text(12.0f, 28.0f, "FREECAM", RRGB(124, 92, 252), RT_LEFT | RT_OUTLINE);
	}

	if (g_cfg.show_self) {
		const rr_player* self = nullptr;
		for (int i = 0; i < n; ++i) {
			if (arr[i].valid && arr[i].local) {
				self = &arr[i];
				break;
			}
		}

		gpu_font(12.0f);
		r_text(12.0f, 12.0f, !self ? "SELF: unavailable" :
			self->hidden_in_object ? "SELF: hiding object detected" : "SELF: no hiding object detected",
			RRGB(227, 215, 252), RT_LEFT | RT_OUTLINE);
	}

	int drawn = 0;
	for (int i = 0; i < n; ++i) {
		if (drawn >= RR_MAX_PLAYERS)
			continue;

		const rr_player* p = &arr[i];
		if (!p->valid || (p->local && !g_cfg.show_self))
			continue;

		if (!rr_relationship_allowed(p->relationships, g_cfg.show_clan, g_cfg.show_police, 1) || (p->is_friend && g_cfg.friends_hide))
			continue;

		if (p->is_loot || p->is_vehicle) {
			if (nmk < RR_MAX_PLAYERS && marker_prepare(p, &g_cfg, combat, cam, vw, vh, &g_markers[nmk]))
				++nmk;

			continue;
		}

		if (g_cfg.max_distance > 0 && p->dist > static_cast<float>(g_cfg.max_distance) / 100.0f)
			continue;

		rr_player visual{};
		if (p->cham_valid && p->cham_rig && p->cham_sample_at && (!p->inveh || p->full_rig)) {
			const cham_visual_pose_state* pose = cham_visual_pose(p);
			float vx0 = pose->m_anchors[0].x - p->pos.x;
			float vy0 = pose->m_anchors[0].y - p->pos.y;
			float vz0 = pose->m_anchors[0].z - p->pos.z;
			float vx1 = pose->m_anchors[1].x - p->pos.x;
			float vy1 = pose->m_anchors[1].y - p->pos.y;
			float vz1 = pose->m_anchors[1].z - p->pos.z;
			if (std::isfinite(vx0) && std::isfinite(vy0) && std::isfinite(vz0) && vx0 * vx0 + vy0 * vy0 + vz0 * vz0 <= 6.25f &&
				std::isfinite(vx1) && std::isfinite(vy1) && std::isfinite(vz1) && vx1 * vx1 + vy1 * vy1 + vz1 * vz1 <= 16.0f) {
				visual = *p;
				visual.pos = pose->m_anchors[0];
				visual.head = pose->m_anchors[1];
				memcpy(visual.bone, &pose->m_anchors[2], sizeof(visual.bone));
				p = &visual;
			} else {
				++g_cfg.telem_pose_reject;
			}
		}

		float fx = NAN;
		float fy = NAN;
		float hx = NAN;
		float hy = NAN;
		rr_v3 top = p->head;
		if (p->inveh && !p->mesh_bones) {
			top.x = p->pos.x;
			top.y = p->pos.y + 1.45f;
			top.z = p->pos.z;
		}

		float rise = top.y - p->pos.y;
		float sx_off = top.x - p->pos.x;
		float sz_off = top.z - p->pos.z;
		if (!std::isfinite(rise) || rise < 0.2f || rise > 2.6f || sx_off * sx_off + sz_off * sz_off > 2.25f) {
			top.x = p->pos.x;
			top.y = p->pos.y + (p->crouch == 1 ? 1.05f : 1.75f);
			top.z = p->pos.z;
		}

		int feet_ok = game_w2s(cam, &p->pos, vw, vh, &fx, &fy);
		int head_ok = game_w2s(cam, &top, vw, vh, &hx, &hy);
		if ((!feet_ok && !head_ok) || !std::isfinite(fx) || !std::isfinite(fy) || !std::isfinite(hx) || !std::isfinite(hy))
			continue;

		float bh = fabsf(fy - hy);
		if (bh < 4.0f)
			bh = 4.0f;

		if (p->inveh && bh > 420.0f)
			bh = 420.0f;

		float bw = bh * (p->inveh ? 1.30f : 0.52f) + fabsf(hx - fx);
		float bx = (fx + hx) * 0.5f - bw * 0.5f;
		float by = fminf(hy, fy);
		if (bx < -200 || bx > vw + 200 || by < -200 || by > vh + 200)
			continue;

		int visible = g_visible[i];
		RGBA col = player_visible_color(p, visible, BR_COL_BOX_VISIBLE, BR_COL_BOX_HIDDEN, &g_cfg);
		RGBA skel_col = player_visible_color(p, visible, BR_COL_SKELETON_VISIBLE, BR_COL_SKELETON_HIDDEN, &g_cfg);
		RGBA head_col = visible ? slot_color(BR_COL_HEAD) : slot_color(BR_COL_BOX_HIDDEN);
		if (p->dead) {
			int a = 255 * 60 / 100;
			col = (col & 0x00FFFFFFu) | (static_cast<uint32_t>(a) << 24);
			skel_col = (skel_col & 0x00FFFFFFu) | (static_cast<uint32_t>(a) << 24);
			head_col = (head_col & 0x00FFFFFFu) | (static_cast<uint32_t>(a) << 24);
		}

		if (g_cfg.show_snapline) {
			float ox = static_cast<float>(vw) * 0.5f;
			float oy = static_cast<float>(vh);
			float tx = bx + bw * 0.5f;
			float ty = by + bh;
			RGBA snap = visible ? slot_color(BR_COL_SNAPLINE) : col;
			gpu_pen(RRGB(0, 0, 0), 2.5f);
			r_line(ox, oy, tx, ty);
			gpu_pen(snap, 1.5f);
			r_line(ox, oy, tx, ty);
		}

		if (g_cfg.show_box)
			corner_box(bx, by, bw, bh, col, line_w);

		if (g_cfg.show_head) {
			float r = static_cast<float>(g_cfg.head_px);
			float cxh = hx;
			float cyh = hy;
			rr_v3 headp{};
			if (r < 1.0f)
				r = 1.0f;

			if (r > 24.0f)
				r = 24.0f;

			if (bone_on_body(p, RR_RIG_M_HEAD_1_JNT, &headp))
				game_w2s(cam, &headp, vw, vh, &cxh, &cyh);

			if (std::isfinite(cxh) && std::isfinite(cyh))
				r_fill_ellipse(cxh, cyh, r, r, head_col);
		}

		if (g_cfg.show_skeleton && (!p->inveh || p->full_rig) &&
			(g_cfg.skel_distance <= 0 || p->dist <= static_cast<float>(g_cfg.skel_distance) / 100.0f)) {
			gpu_pen(skel_col, line_w);
			if (p->full_rig && p->nbones == RR_CHAM_BONES) {
				draw_full_skeleton(p, cam, vw, vh);
			} else if (p->nbones > 1) {
				for (int k = 0; k + 1 < p->nbones; k++) {
					float ax = 0.0f;
					float ay = 0.0f;
					float bx2 = 0.0f;
					float by2 = 0.0f;
					rr_v3 va = { p->bone[k][0], p->bone[k][1], p->bone[k][2] };
					rr_v3 vb = { p->bone[k + 1][0], p->bone[k + 1][1], p->bone[k + 1][2] };
					if (!game_w2s(cam, &va, vw, vh, &ax, &ay) || !game_w2s(cam, &vb, vw, vh, &bx2, &by2))
						continue;

					r_line(ax, ay, bx2, by2);
				}

				float hxx = 0.0f;
				float hyy = 0.0f;
				rr_v3 vend = { p->bone[p->nbones - 1][0], p->bone[p->nbones - 1][1], p->bone[p->nbones - 1][2] };
				if (game_w2s(cam, &vend, vw, vh, &hxx, &hyy)) {
					float r = fabsf(fy - hyy) * 0.075f;
					if (r < 2.5f)
						r = 2.5f;

					if (r > 11.0f)
						r = 11.0f;

					r_fill_ellipse(hxx, hyy - r * 0.5f, r, r, skel_col);
				}
			} else {
				float mid = by + bh * 0.55f;
				r_line(fx, by + bh * 0.10f, fx, mid);
				r_line(fx, mid, fx, by + bh);
				r_line(fx - bw * 0.30f, mid, fx + bw * 0.30f, mid);
			}
		}

		esp_label items[8];
		int ln = 0;
		char name_buf[RR_NAME_MAX];
		char dist_buf[32];
		char weapon_buf[24];
		char health_buf[32];
		char clan_buf[20];
		std::string rt;
		float stack_top = by - 4.0f;

		if (p->role[0] || p->relationships) {
			rt = "Citizen";
			if (p->relationships == (RR_REL_CLAN | RR_REL_POLICE))
				rt = "Clan / Police";
			else if (p->relationships & RR_REL_CLAN)
				rt = "Clan member";
			else if (p->relationships & RR_REL_PARTY)
				rt = "Party member";
			else if (p->relationships & RR_REL_POLICE)
				rt = "Police coworker";
			else if (strstr(p->role, "cop"))
				rt = "Cop";
			else if (strstr(p->role, "robber"))
				rt = "Robber";
			else if (strstr(p->role, "hubber"))
				rt = "Settler";
			else if (!strstr(p->role, "citizen"))
				rt.clear();
		}

		name_buf[0] = 0;
		if (g_cfg.show_name) {
			if (p->local)
				fmt_copy(name_buf, sizeof(name_buf), "You", nullptr);
			else if (p->name[0])
				fmt_copy(name_buf, sizeof(name_buf), p->name, nullptr);
			else if (p->id) {
				char id_buf[16];
				fmt_num(id_buf, sizeof(id_buf), static_cast<unsigned>(p->id), nullptr);
				fmt_copy(name_buf, sizeof(name_buf), "Player ", id_buf);
			}
		}

		RGBA name_col = slot_color(visible ? BR_COL_NAME : BR_COL_NAME_HIDDEN);
		if (name_buf[0])
			label_push(items, &ln, name_buf, 12.0f, name_col, g_cfg.name_place, g_cfg.name_order, 0);

		if (g_cfg.show_clan_tag && p->clan_tag[0]) {
			fmt_copy(clan_buf, sizeof(clan_buf), "[", p->clan_tag);
			fmt_copy(clan_buf + strlen(clan_buf), sizeof(clan_buf) - strlen(clan_buf), "]", nullptr);
			label_push(items, &ln, clan_buf, 10.0f, name_col, g_cfg.clantag_place, g_cfg.clantag_order, 1);
		}

		if (g_cfg.show_role && !rt.empty())
			label_push(items, &ln, rt.c_str(), 12.0f, col, g_cfg.role_place, g_cfg.role_order, 0);

		if (g_cfg.show_distance) {
			fmt_num(dist_buf, sizeof(dist_buf), static_cast<unsigned>(p->dist + 0.5f), " m");
			label_push(items, &ln, dist_buf, 11.0f, slot_color(visible ? BR_COL_DISTANCE : BR_COL_DISTANCE_HIDDEN), g_cfg.distance_place, g_cfg.distance_order, 1);
		}

		if (g_cfg.show_weapon && p->weapon[0]) {
			size_t k = 0;
			for (const char* s = p->weapon; *s && k < sizeof(weapon_buf) - 1; ++s) {
				if (*s == '_')
					break;

				weapon_buf[k++] = static_cast<char>(toupper(static_cast<unsigned char>(*s)));
			}

			weapon_buf[k] = 0;
			label_push(items, &ln, weapon_buf, 10.0f, slot_color(visible ? BR_COL_WEAPON : BR_COL_WEAPON_HIDDEN), g_cfg.weapon_place, g_cfg.weapon_order, 1);
		}

		if (g_cfg.show_health && p->health >= 0) {
			snprintf(health_buf, sizeof(health_buf), p->health_estimated ? "HP: ~%d" : "HP: %d", p->health);
			label_push(items, &ln, health_buf, 10.0f, name_col, g_cfg.health_place, g_cfg.health_order, 1);
		}

		if (g_cfg.show_crouch && p->crouch == 1)
			label_push(items, &ln, "Crouching", 10.0f, name_col, g_cfg.crouch_place, g_cfg.crouch_order, 1);

		label_sort(items, ln);
		for (int side = 0; side < 4; ++side) {
			float y = side == 0 ? by - 4.0f : side == 1 ? by + bh + 2.0f : by + 2.0f;
			for (int q = 0; q < ln; ++q) {
				const esp_label* it = &items[q];
				float step = it->m_size + 2.0f;
				if (it->m_place != side)
					continue;

				if (side == 0) {
					y -= step;
					label_draw(fx, y, it, RT_CENTER);
				} else if (side == 1) {
					label_draw(fx, y, it, RT_CENTER);
					y += step;
				} else if (side == 2) {
					label_draw(bx + bw + 4.0f, y, it, RT_LEFT);
					y += step;
				} else {
					label_draw(bx - 4.0f, y, it, RT_RIGHT);
					y += step;
				}
			}

			if (side == 0)
				stack_top = y;
		}

		if (p->hidden_in_object) {
			gpu_font(12.0f);
			r_text(fx, stack_top - 15.0f, p->hidden_in_object == 2 ? "Possibly hiding" : "Hiding", col, RT_CENTER | RT_OUTLINE);
		} else if (p->inveh) {
			gpu_font(12.0f);
			r_text(fx, stack_top - 15.0f, "In vehicle", col, RT_CENTER | RT_OUTLINE);
		}

		if (p->dead) {
			gpu_font(10.0f);
			r_text(fx, by + bh * 0.5f, "Down", slot_color(BR_COL_DOWNED), RT_CENTER | RT_OUTLINE);
		}

		drawn++;
	}

	static float shown[2]{};
	static float fade[2]{};
	static DWORD fov_at = 0;
	DWORD fov_now = GetTickCount();
	float dt = fov_at ? static_cast<float>(fov_now - fov_at) / 1000.0f : 0.016f;
	if (dt < 0.0f)
		dt = 0.0f;

	if (dt > 0.05f)
		dt = 0.05f;

	fov_at = fov_now;
	float step_r = dt * 12.0f;
	if (step_r > 1.0f)
		step_r = 1.0f;

	float step_a = dt * 10.0f;
	if (step_a > 1.0f)
		step_a = 1.0f;

	int fov_on[2] = {
		g_cfg.aa_on && g_cfg.aa_show_fov && !(combat && g_cfg.cb_hide_fov),
		g_cfg.sa_on && g_cfg.sa_show_fov && !(combat && g_cfg.cb_hide_fov)
	};
	float fov_target[2] = {
		static_cast<float>(g_cfg.aa_fov_px),
		static_cast<float>(g_cfg.sa_fov_px)
	};
	RGBA fov_col[2] = {
		slot_color(BR_COL_AIM_CIRCLE),
		slot_color(BR_COL_SILENT_CIRCLE)
	};

	for (int slot = 0; slot < 2; ++slot) {
		float want = fov_on[slot] ? fov_target[slot] : 0.0f;
		if (want < 10.0f)
			want = fov_on[slot] ? 10.0f : 0.0f;

		if (want > 1200.0f)
			want = 1200.0f;

		shown[slot] += (want - shown[slot]) * step_r;
		fade[slot] += ((fov_on[slot] ? 1.0f : 0.0f) - fade[slot]) * step_a;
		if (fade[slot] < 0.0f)
			fade[slot] = 0.0f;

		if (fade[slot] > 1.0f)
			fade[slot] = 1.0f;

		if (!fov_on[slot] && fade[slot] < 0.02f)
			continue;

		if (shown[slot] <= 0.5f)
			continue;

		unsigned alpha = static_cast<unsigned>(fade[slot] * static_cast<float>((fov_col[slot] >> 24) & 255u));
		r_ellipse(static_cast<float>(vw) * 0.5f, static_cast<float>(vh) * 0.5f, shown[slot], shown[slot], (fov_col[slot] & 0x00FFFFFFu) | (alpha << 24), 1.0f);
	}

	if (g_cfg.aa_on && g_cfg.aa_highlight && g_cfg.telem_aim_addr && !(combat && g_cfg.cb_hide_fov)) {
		rr_v3 pt = { g_cfg.telem_aim_point[0], g_cfg.telem_aim_point[1], g_cfg.telem_aim_point[2] };
		float sx = 0.0f;
		float sy = 0.0f;
		int found = 0;
		for (int i = 0; i < n && !found; ++i) {
			if (arr[i].valid && !arr[i].is_vehicle && !arr[i].is_loot && arr[i].addr == static_cast<uint64_t>(g_cfg.telem_aim_addr))
				found = 1;
		}

		if (found && std::isfinite(pt.x) && std::isfinite(pt.y) && std::isfinite(pt.z) && game_w2s(cam, &pt, vw, vh, &sx, &sy)) {
			RGBA c = slot_color(BR_COL_AIM_TARGET);
			float r = 9.0f;
			float gap = 4.0f;
			r_ellipse(sx, sy, r, r, c, 1.5f);
			r_line_c(sx - r - gap - 6.0f, sy, sx - r - gap, sy, c, 1.5f);
			r_line_c(sx + r + gap, sy, sx + r + gap + 6.0f, sy, c, 1.5f);
			r_line_c(sx, sy - r - gap - 6.0f, sx, sy - r - gap, c, 1.5f);
			r_line_c(sx, sy + r + gap, sx, sy + r + gap + 6.0f, c, 1.5f);
		}
	}

	if (g_cfg.arrows_on && n > 0) {
		float cx = static_cast<float>(vw) * 0.5f;
		float cy = static_cast<float>(vh) * 0.5f;
		float radius = static_cast<float>(g_cfg.aa_fov_px > 0 ? g_cfg.aa_fov_px : 150);
		if (radius < 30.0f)
			radius = 30.0f;

		float r_out = radius + 14.0f;
		float tri_size = 9.0f;
		float fx = cam->fwd.x;
		float fz = cam->fwd.z;
		float rx = cam->right.x;
		float rz = cam->right.z;
		float flen = sqrtf(fx * fx + fz * fz);
		float rlen = sqrtf(rx * rx + rz * rz);
		if (flen > 1e-4f && rlen > 1e-4f) {
			fx /= flen;
			fz /= flen;
			rx /= rlen;
			rz /= rlen;
			for (int i = 0; i < n; ++i) {
				const rr_player* p = &arr[i];
				if (!p->valid || p->local || p->is_loot || p->is_vehicle)
					continue;

				if (p->dead || p->downed || p->hidden_in_object)
					continue;

				if (g_cfg.max_distance > 0 && p->dist > static_cast<float>(g_cfg.max_distance) / 100.0f)
					continue;

				if (!rr_relationship_allowed(p->relationships, g_cfg.show_clan, g_cfg.show_police, 1))
					continue;

				if (p->is_friend && g_cfg.friends_hide)
					continue;

				float dx = p->pos.x - cam->pos.x;
				float dz = p->pos.z - cam->pos.z;
				float along = dx * fx + dz * fz;
				float across = dx * rx + dz * rz;
				if (!std::isfinite(along) || !std::isfinite(across) || (along == 0.0f && across == 0.0f))
					continue;

				float ang = atan2f(across, along);
				if (!std::isfinite(ang))
					continue;

				float sa = sinf(ang);
				float ca = cosf(ang);
				float dirx = sa;
				float diry = -ca;
				float tipx = cx + dirx * r_out;
				float tipy = cy + diry * r_out;
				float backx = cx + dirx * (r_out - tri_size);
				float backy = cy + diry * (r_out - tri_size);
				float perpx = -diry;
				float perpy = dirx;
				RGBA color = player_color(p);
				r_fill_tri(tipx, tipy, backx + perpx * (tri_size * 0.55f), backy + perpy * (tri_size * 0.55f),
					backx - perpx * (tri_size * 0.55f), backy - perpy * (tri_size * 0.55f), color);
			}
		}
	}

	draw_markers(g_markers, nmk, &g_cfg, vh);
	if (g_cfg.hv_on)
		draw_plot_panel(cam, vw, vh, &g_cfg);
	else
		g_panel_house_id = -1;

	if (g_cfg.radar_on && !(combat && g_cfg.cb_hide_radar))
		draw_radar(arr, n, cam, vw, vh, &g_cfg);

	if (g_cfg.mp_on)
		draw_map_pins(arr, n, cam, &g_cfg);

	if (g_cfg.pl_on)
		draw_player_list(arr, n, &g_cfg, vw, vh);

	g_cfg.telem_targets = drawn;
}

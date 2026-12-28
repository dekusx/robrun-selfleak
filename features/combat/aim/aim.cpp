#include <cmath>
#include <cstring>

#include "config/config.hpp"
#include "features/combat/aim/aim.hpp"
#include "game/body-joints.hpp"
#include "game/cham-anchors.hpp"

int rr_aim_role_is_civilian(const char* role) {
	if (!role || !role[0])
		return 0;

	return !strcmp(role, "citizen") ||
		!strcmp(role, "prisoner") ||
		!strcmp(role, "hubber") ? 1 : 0;
}

rr_aim_pick_result rr_aim_pick(const rr_player* players, int count, const rr_camera* camera,
	int width, int height, const br_config* config,
	uint64_t locked_addr, int32_t locked_id, int (*clear)(rr_v3, rr_v3)) {
	rr_aim_pick_result best = {};
	float best_priority = INFINITY;
	float best_d2 = INFINITY;
	float cx = width * 0.5f;
	float cy = height * 0.5f;
	float radius = (float)(config->aa_fov_px > 0 ? config->aa_fov_px : 150);
	float limit = radius >= 600.0f ? INFINITY : radius * radius;
	int group = config->aa_bone;

	for (int i = 0; i < count; ++i) {
		const rr_player* p = &players[i];
		if (locked_addr && (p->addr != locked_addr || p->id != locked_id))
			continue;

		if (!p->addr || !p->valid || p->dead || p->is_vehicle || p->is_loot ||
			p->vehicle_proxy || p->local || p->hidden_in_object || p->is_friend)
			continue;

		if (p->downed && config->aa_ignore_knocked)
			continue;

		if (!config->aa_target_citizens && rr_aim_role_is_civilian(p->role))
			continue;

		if (p->inveh && !config->aa_target_vehicle)
			continue;

		if (!rr_relationship_allowed(p->relationships, config->aa_target_clan, config->aa_target_police, config->aa_target_party))
			continue;

		if (!std::isfinite(p->dist) || (config->aa_dist > 0 && p->dist > (float)config->aa_dist))
			continue;

		float sx;
		float sy;
		rr_v3 point;
		if (!rr_aim_point(p, group, camera, width, height, &point) ||
			!game_w2s(camera, &point, width, height, &sx, &sy))
			continue;

		float dx = sx - cx;
		float dy = sy - cy;
		float d2 = dx * dx + dy * dy;
		if (!std::isfinite(d2) || d2 > limit)
			continue;

		if (clear && !clear(camera->pos, point)) {
			if (!rr_aim_visible_point(p, group, camera, width, height, &point, clear) ||
				!game_w2s(camera, &point, width, height, &sx, &sy))
				continue;

			dx = sx - cx;
			dy = sy - cy;
			d2 = dx * dx + dy * dy;
			if (!std::isfinite(d2) || d2 > limit)
				continue;
		}

		float priority = config->aa_closest_first ? p->dist : d2;
		if (priority < best_priority || (priority == best_priority && d2 < best_d2)) {
			best.player = p;
			best.point = point;
			best.dx = dx;
			best.dy = dy;
			best_priority = priority;
			best_d2 = d2;
		}

		if (locked_addr)
			break;
	}

	return best;
}

static float aim_response_ms(int smooth) {
	return 12.0f + 8.0f * fmaxf(1.0f, fminf(10.0f, (float)smooth));
}

int rr_aim_motion_point(rr_v3 point, rr_v3 position, rr_v3 previous,
	unsigned sample_ms, unsigned age_ms, int smooth, rr_v3* out) {
	if (sample_ms < 8 || sample_ms > 120 || age_ms > 80)
		return 0;

	float vx = (position.x - previous.x) * 1000.0f / (float)sample_ms;
	float vz = (position.z - previous.z) * 1000.0f / (float)sample_ms;
	float speed = hypotf(vx, vz);
	if (!(speed >= 0.2f && speed <= 20.0f))
		return 0;

	float seconds = (aim_response_ms(smooth) + (float)age_ms) * 0.001f;
	seconds = fminf(seconds, 0.20f);
	out->x = point.x + vx * seconds;
	out->y = point.y;
	out->z = point.z + vz * seconds;
	return 1;
}

static float wrap_yaw(float d) {
	while (d > 3.14159265f)
		d -= 6.2831853f;

	while (d < -3.14159265f)
		d += 6.2831853f;

	return d;
}

int rr_aim_linear_step(float cur_yaw, float cur_pitch, float* yaw, float* pitch, int speed) {
	if (speed <= 0)
		return 0;

	if (speed >= 100)
		return 1;

	float k = (float)speed * 0.01f;
	float e_yaw = wrap_yaw(*yaw - cur_yaw);
	float e_pitch = *pitch - cur_pitch;
	if (!std::isfinite(e_yaw) || !std::isfinite(e_pitch))
		return 0;

	*yaw = wrap_yaw(cur_yaw + e_yaw * k);
	*pitch = cur_pitch + e_pitch * k;
	return 1;
}

void rr_aim_motion_reset(rr_aim_motion* m) {
	uint32_t rng = m->rng;
	memset(m, 0, sizeof(*m));
	m->rng = rng;
}

static float motion_rnd(uint32_t* s) {
	uint32_t x = *s;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*s = x;
	return (float)(x >> 8) * (1.0f / 16777216.0f);
}

float rr_aim_minjerk(float s) {
	if (s <= 0.0f)
		return 0.0f;

	if (s >= 1.0f)
		return 1.0f;

	return s * s * s * (10.0f + s * (-15.0f + 6.0f * s));
}

float rr_aim_legit(int speed) {
	float k = (float)speed * 0.01f;
	if (k <= 0.0f)
		return 1.0f;

	if (k >= 1.0f)
		return 0.0f;

	return powf(1.0f - k, 1.5f);
}

unsigned rr_aim_gesture_ms(float dist_rad, int speed, float jitter) {
	float base = 140.0f + 300.0f * powf(fmaxf(dist_rad, 0.0f), 0.6f);
	float ms = base * rr_aim_legit(speed) * (1.0f + jitter);
	if (ms < 8.0f)
		ms = 8.0f;

	return (unsigned)ms;
}

static void motion_begin(rr_aim_motion* m, float e_yaw, float e_pitch, float e, int speed, unsigned now) {
	float legit = rr_aim_legit(speed);
	float scale = m->corrections ? 0.35f : 1.0f;
	float u = (0.04f + 0.08f * motion_rnd(&m->rng)) * legit * scale;
	if (e > 0.035f)
		u = -u;

	m->phase = RR_AIM_MOTION_GESTURE;
	m->t0 = now;
	m->s_prev = 0.0f;
	m->ov_yaw = u * e_yaw;
	m->ov_pitch = u * e_pitch;
	m->bow = (motion_rnd(&m->rng) * 2.0f - 1.0f) * 0.08f * legit * scale;
	m->n_yaw = -e_pitch / e;
	m->n_pitch = e_yaw / e;
	m->e0 = e;
	m->dur_ms = rr_aim_gesture_ms(e, speed, motion_rnd(&m->rng) * 0.3f - 0.15f);
	m->wait_until = 0;
}

int rr_aim_motion_step(rr_aim_motion* m, float cur_yaw, float cur_pitch, float* yaw, float* pitch,
	int speed, unsigned now_ms, int retarget) {
	if (speed <= 0) {
		rr_aim_motion_reset(m);
		return 0;
	}

	if (speed >= 100)
		return 1;

	if (!m->rng)
		m->rng = (now_ms * 2654435761u) | 1u;

	unsigned dt = m->last_ms ? now_ms - m->last_ms : 1;
	if (retarget || dt > RR_AIM_GAP_MS) {
		m->phase = RR_AIM_MOTION_HOLD;
		m->wait_until = 0;
		m->corrections = 0;
	}

	if (dt > 50)
		dt = 50;

	float dts = (float)dt * 0.001f;
	m->last_ms = now_ms;
	float k = (float)speed * 0.01f;
	float legit = rr_aim_legit(speed);
	float e_yaw = wrap_yaw(*yaw - cur_yaw);
	float e_pitch = *pitch - cur_pitch;
	float e = sqrtf(e_yaw * e_yaw + e_pitch * e_pitch);
	if (!std::isfinite(e))
		return 0;

	if (m->phase == RR_AIM_MOTION_GESTURE && e > m->e0 * 1.6f + 0.02f) {
		m->phase = RR_AIM_MOTION_HOLD;
		m->corrections = 0;
		m->wait_until = now_ms;
	}

	if (m->phase == RR_AIM_MOTION_HOLD) {
		float deadzone = 0.0061f * legit * legit;
		if (e > deadzone) {
			if (!m->wait_until) {
				float latency = (60.0f + 70.0f * motion_rnd(&m->rng)) * legit;
				m->wait_until = now_ms + (unsigned)latency;
				if (!m->wait_until)
					m->wait_until = 1;
			}

			if ((int)(now_ms - m->wait_until) >= 0)
				motion_begin(m, e_yaw, e_pitch, e, speed, now_ms);
		} else {
			m->wait_until = 0;
			m->corrections = 0;
		}
	}

	if (m->phase == RR_AIM_MOTION_HOLD) {
		float gain = 3.0f + 60.0f * k * k;
		float f = 1.0f - expf(-gain * dts);
		float vmax = (15.0f + 600.0f * k * k) * (3.14159265f / 180.0f) * dts;
		if (e < 1e-4f || e > RR_AIM_PURSUIT_RAD)
			return 0;

		if (e * f > vmax)
			f = vmax / e;

		*yaw = wrap_yaw(cur_yaw + e_yaw * f);
		*pitch = cur_pitch + e_pitch * f;
		return 1;
	}

	unsigned t = now_ms - m->t0;
	float s = t >= m->dur_ms ? 1.0f : rr_aim_minjerk((float)t / (float)m->dur_ms);
	float denom = 1.0f - m->s_prev;
	float f = denom > 1e-4f ? (s - m->s_prev) / denom : 1.0f;
	float arc = sinf(3.14159265f * s) - sinf(3.14159265f * m->s_prev);
	if (f > 1.0f)
		f = 1.0f;

	if (f < 0.0f)
		f = 0.0f;

	float d_yaw = f * (e_yaw + m->ov_yaw) + m->bow * m->e0 * arc * m->n_yaw;
	float d_pitch = f * (e_pitch + m->ov_pitch) + m->bow * m->e0 * arc * m->n_pitch;
	m->s_prev = s;
	if (s >= 1.0f) {
		m->phase = RR_AIM_MOTION_HOLD;
		m->wait_until = 0;
		m->corrections++;
	}

	*yaw = wrap_yaw(cur_yaw + d_yaw);
	*pitch = cur_pitch + d_pitch;
	return 1;
}

int rr_aim_humanize(float cur_yaw, float cur_pitch, float* yaw, float* pitch, unsigned since_ms,
	int delay_ms, int ramp_ms, int turn_dps, unsigned elapsed_ms) {
	float dt = (float)(elapsed_ms > 50 ? 50 : elapsed_ms) * 0.001f;
	float gain = 1.0f;
	unsigned delay = delay_ms > 0 ? (unsigned)delay_ms : 0u;
	if (since_ms < delay)
		return 0;

	if (ramp_ms > 0) {
		float t = (float)(since_ms - delay) / (float)ramp_ms;
		if (t < 1.0f)
			gain = t * t * (3.0f - 2.0f * t);
	}

	if (gain < 0.05f)
		gain = 0.05f;

	if (turn_dps <= 0 || dt <= 0.0f)
		return 1;

	float max_step = (float)turn_dps * gain * (3.14159265f / 180.0f) * dt;
	float dyaw = wrap_yaw(*yaw - cur_yaw);
	float dpitch = *pitch - cur_pitch;
	float mag = sqrtf(dyaw * dyaw + dpitch * dpitch);
	if (mag > max_step) {
		dyaw *= max_step / mag;
		dpitch *= max_step / mag;
	}

	*yaw = wrap_yaw(cur_yaw + dyaw);
	*pitch = cur_pitch + dpitch;
	return 1;
}

int rr_aim_predict_point(rr_v3 point, float vx, float vz, unsigned age_ms, int smooth, rr_v3* out) {
	float speed = hypotf(vx, vz);
	if (!(speed >= 0.2f && speed <= 20.0f) || age_ms > 300)
		return 0;

	float seconds = (aim_response_ms(smooth) + (float)age_ms) * 0.001f;
	seconds = fminf(seconds, 0.20f);
	out->x = point.x + vx * seconds;
	out->y = point.y;
	out->z = point.z + vz * seconds;
	return 1;
}

int rr_aim_bone_in_group(int group, int bone) {
	if (bone < 0 || bone >= RR_CHAM_BONES)
		return 0;

	switch (group) {
	case RR_AIM_HEAD:
		return bone >= RR_RIG_M_HEAD_1_JNT && bone <= RR_RIG_M_TONGUE_3_JNT;
	case RR_AIM_NECK:
		return bone == RR_RIG_M_NECK_JNT || bone == RR_RIG_L_ARM_0_JNT || bone == RR_RIG_R_ARM_0_JNT;
	case RR_AIM_CHEST:
		return bone == RR_RIG_M_SPINE_2_JNT || bone == RR_RIG_M_SPINE_3_JNT;
	case RR_AIM_PELVIS:
		return bone == RR_RIG_M_SPINE_1_JNT || bone == RR_RIG_L_LEG_1_JNT || bone == RR_RIG_R_LEG_1_JNT;
	case RR_AIM_ARMS:
		return (bone >= RR_RIG_L_ARM_0_JNT && bone <= RR_RIG_L_ARM_3_JNT) ||
			(bone >= RR_RIG_R_ARM_0_JNT && bone <= RR_RIG_R_ARM_3_JNT) ||
			bone == RR_RIG_L_ARMTWIST_JNT || bone == RR_RIG_R_ARMTWIST_JNT;
	case RR_AIM_LEGS:
		return (bone >= RR_RIG_L_LEG_1_JNT && bone <= RR_RIG_L_LEG_3_JNT) ||
			(bone >= RR_RIG_R_LEG_1_JNT && bone <= RR_RIG_R_LEG_3_JNT);
	case RR_AIM_FACE:
		return bone >= RR_RIG_L_EYELIDUP_JNT && bone <= RR_RIG_M_TONGUE_3_JNT;
	case RR_AIM_HANDS:
		return (bone >= RR_RIG_L_ARM_3_JNT && bone <= RR_RIG_L_THUMB_3_JNT) ||
			(bone >= RR_RIG_R_ARM_3_JNT && bone <= RR_RIG_R_THUMB_3_JNT);
	case RR_AIM_FEET:
		return (bone >= RR_RIG_L_LEG_3_JNT && bone <= RR_RIG_L_FOOT_2_JNT) ||
			(bone >= RR_RIG_R_LEG_3_JNT && bone <= RR_RIG_R_FOOT_2_JNT);
	case RR_AIM_CLOSEST:
		return rr_rig_is_body_joint(bone);
	default:
		return 0;
	}
}

static int full_rig_point(const rr_player* p, int group, const rr_camera* cam,
	int width, int height, rr_v3* out, int (*clear)(rr_v3, rr_v3)) {
	if (!cam || !cam->valid || width < 1 || height < 1 || p->nbones != RR_CHAM_BONES)
		return 0;

	int found = 0;
	float best = INFINITY;

	for (int bone = 0; bone < RR_CHAM_BONES; ++bone) {
		if (!rr_aim_bone_in_group(group, bone))
			continue;

		rr_v3 point = { p->bone[bone][0], p->bone[bone][1], p->bone[bone][2] };
		float dx = point.x - p->pos.x;
		float dy = point.y - p->pos.y;
		float dz = point.z - p->pos.z;
		float x;
		float y;
		if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) ||
			dx * dx + dy * dy + dz * dz > 36.0f ||
			!game_w2s(cam, &point, width, height, &x, &y) ||
			!std::isfinite(x) || !std::isfinite(y))
			continue;

		float sx = x - width * 0.5f;
		float sy = y - height * 0.5f;
		float score = sx * sx + sy * sy;
		if (score >= best || !std::isfinite(score) || (clear && !clear(cam->pos, point)))
			continue;

		*out = point;
		best = score;
		found = 1;
	}

	return found;
}

static int mesh_anchor(const rr_player* p, int index, rr_v3* out) {
	if (!p->cham_valid || index < 0 || index >= 12)
		return 0;

	const rr_cham_anchor* a = &rr_cham_anchors[index];
	const float* m = p->cham_skin[a->bone];
	out->x = m[0] * a->p[0] + m[1] * a->p[1] + m[2] * a->p[2] + m[3];
	out->y = m[4] * a->p[0] + m[5] * a->p[1] + m[6] * a->p[2] + m[7];
	out->z = m[8] * a->p[0] + m[9] * a->p[1] + m[10] * a->p[2] + m[11];
	float dx = out->x - p->pos.x;
	float dy = out->y - p->pos.y;
	float dz = out->z - p->pos.z;
	return std::isfinite(dx) && std::isfinite(dy) && std::isfinite(dz) && dx * dx + dy * dy + dz * dz < 36.0f;
}

static rr_v3 group_point(const rr_player* p, int group) {
	rr_v3 joint;
	if (mesh_anchor(p, group, &joint))
		return joint;

	int idx = p->bone_group[group];
	if (p->nbones > 0 && p->nbones <= RR_MAX_BONES && idx >= 0 && idx < p->nbones &&
		std::isfinite(p->bone[idx][0]) && std::isfinite(p->bone[idx][1]) && std::isfinite(p->bone[idx][2])) {
		rr_v3 v = { p->bone[idx][0], p->bone[idx][1], p->bone[idx][2] };
		float dx = v.x - p->pos.x;
		float dy = v.y - p->pos.y;
		float dz = v.z - p->pos.z;
		if (dx * dx + dy * dy + dz * dz < 36.0f)
			return v;
	}

	static const float standing[4] = { 1.65f, 1.48f, 1.20f, 0.88f };
	static const float crouched[4] = { 1.00f, 0.90f, 0.72f, 0.48f };
	rr_v3 v = p->pos;
	v.y += p->crouch == 1 ? crouched[group] : standing[group];
	return v;
}

static int limb_point(const rr_player* p, int group, const rr_camera* cam, int width, int height,
	rr_v3* out, int (*clear)(rr_v3, rr_v3)) {
	int start = group == 5 ? 4 : 8;
	int found = 0;
	float best = 0.0f;

	for (int side = 0; side < 2; ++side) {
		rr_v3 a;
		rr_v3 b;
		float x;
		float y;
		if (!mesh_anchor(p, start + side * 2, &a) || !mesh_anchor(p, start + side * 2 + 1, &b))
			continue;

		rr_v3 mid = { (a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f };
		if (!game_w2s(cam, &mid, width, height, &x, &y))
			continue;

		float dx = x - width * 0.5f;
		float dy = y - height * 0.5f;
		float dist = dx * dx + dy * dy;
		if ((!found || dist < best) && (!clear || clear(cam->pos, mid))) {
			*out = mid;
			best = dist;
			found = 1;
		}
	}

	return found;
}

int rr_aim_visible_point(const rr_player* p, int group, const rr_camera* cam,
	int width, int height, rr_v3* out, int (*clear)(rr_v3, rr_v3)) {
	if (!p || !out || (clear && !cam))
		return 0;

	if (group < 0 || group >= RR_AIM_GROUP_COUNT)
		group = RR_AIM_HEAD;

	if (p->full_rig && full_rig_point(p, group, cam, width, height, out, clear))
		return 1;

	if (group >= RR_AIM_FACE)
		group = RR_AIM_HEAD;

	if (group >= 5)
		return limb_point(p, group, cam, width, height, out, clear);

	if (group != 4) {
		*out = group_point(p, group);
		return !clear || clear(cam->pos, *out);
	}

	int found = 0;
	float best = 0.0f;

	for (int i = 0; i < 6; ++i) {
		rr_v3 point;
		float x;
		float y;
		if (i < 4)
			point = group_point(p, i);
		else if (!limb_point(p, i + 1, cam, width, height, &point, clear))
			continue;

		if (!game_w2s(cam, &point, width, height, &x, &y))
			continue;

		float dx = x - width * 0.5f;
		float dy = y - height * 0.5f;
		float d = dx * dx + dy * dy;
		if ((!found || d < best) && (i >= 4 || !clear || clear(cam->pos, point))) {
			*out = point;
			best = d;
			found = 1;
		}
	}

	return found;
}

int rr_aim_point(const rr_player* p, int group, const rr_camera* cam, int width, int height, rr_v3* out) {
	return rr_aim_visible_point(p, group, cam, width, height, out, nullptr);
}

int rr_aim_head_center(const rr_player* p, rr_v3* out) {
	if (!p || !out)
		return 0;

	if (p->cham_valid) {
		const rr_cham_anchor* a = &rr_cham_anchors[0];
		const float* m = p->cham_skin[a->bone];
		float px = a->p[0];
		float py = a->p[1] + 0.08f;
		float pz = a->p[2];
		out->x = m[0] * px + m[1] * py + m[2] * pz + m[3];
		out->y = m[4] * px + m[5] * py + m[6] * pz + m[7];
		out->z = m[8] * px + m[9] * py + m[10] * pz + m[11];
		float dx = out->x - p->pos.x;
		float dy = out->y - p->pos.y;
		float dz = out->z - p->pos.z;
		if (std::isfinite(dx) && std::isfinite(dy) && std::isfinite(dz) && dx * dx + dy * dy + dz * dz < 36.0f)
			return 1;
	}

	if (p->nbones == RR_CHAM_BONES && std::isfinite(p->bone[RR_RIG_M_HEAD_1_JNT][0])) {
		out->x = p->bone[RR_RIG_M_HEAD_1_JNT][0];
		out->y = p->bone[RR_RIG_M_HEAD_1_JNT][1] + 0.08f;
		out->z = p->bone[RR_RIG_M_HEAD_1_JNT][2];
		return 1;
	}

	*out = group_point(p, RR_AIM_HEAD);
	return std::isfinite(out->x) && std::isfinite(out->y) && std::isfinite(out->z);
}

#ifndef AIM_HPP
#define AIM_HPP

#include <cstdint>

#include "game/game.hpp"

struct br_config;

enum {
	RR_AIM_HEAD,
	RR_AIM_NECK,
	RR_AIM_CHEST,
	RR_AIM_PELVIS,
	RR_AIM_CLOSEST,
	RR_AIM_ARMS,
	RR_AIM_LEGS,
	RR_AIM_FACE,
	RR_AIM_HANDS,
	RR_AIM_FEET,
	RR_AIM_GROUP_COUNT
};

enum {
	RR_AIM_MODE_LINEAR,
	RR_AIM_MODE_ADAPTIVE
};

enum {
	RR_AIM_MOTION_HOLD,
	RR_AIM_MOTION_GESTURE
};

#define RR_AIM_PURSUIT_RAD 0.07f
#define RR_AIM_GAP_MS      100u

struct rr_aim_pick_result {
	const rr_player* player;
	rr_v3 point;
	float dx;
	float dy;
};

struct rr_aim_motion {
	int phase;
	unsigned t0;
	unsigned dur_ms;
	unsigned wait_until;
	unsigned last_ms;
	float s_prev;
	float ov_yaw;
	float ov_pitch;
	float bow;
	float n_yaw;
	float n_pitch;
	float e0;
	int corrections;
	uint32_t rng;
};

int rr_aim_bone_in_group(int group, int bone);
int rr_aim_point(const rr_player* player, int group, const rr_camera* camera, int width, int height, rr_v3* out);
int rr_aim_visible_point(const rr_player* player, int group, const rr_camera* camera,
	int width, int height, rr_v3* out, int (*clear)(rr_v3, rr_v3));

rr_aim_pick_result rr_aim_pick(const rr_player* players, int count, const rr_camera* camera,
	int width, int height, const br_config* config,
	uint64_t locked_addr, int32_t locked_id, int (*clear)(rr_v3, rr_v3));

int rr_aim_role_is_civilian(const char* role);
int rr_aim_humanize(float cur_yaw, float cur_pitch, float* yaw, float* pitch, unsigned since_ms,
	int delay_ms, int ramp_ms, int turn_dps, unsigned elapsed_ms);
int rr_aim_linear_step(float cur_yaw, float cur_pitch, float* yaw, float* pitch, int speed);
void rr_aim_motion_reset(rr_aim_motion* m);
float rr_aim_minjerk(float s);
float rr_aim_legit(int speed);
unsigned rr_aim_gesture_ms(float dist_rad, int speed, float jitter);
int rr_aim_motion_step(rr_aim_motion* m, float cur_yaw, float cur_pitch, float* yaw, float* pitch,
	int speed, unsigned now_ms, int retarget);
int rr_aim_motion_point(rr_v3 point, rr_v3 position, rr_v3 previous,
	unsigned sample_ms, unsigned age_ms, int smooth, rr_v3* out);
int rr_aim_predict_point(rr_v3 point, float vx, float vz, unsigned age_ms, int smooth, rr_v3* out);
int rr_aim_head_center(const rr_player* p, rr_v3* out);

#endif

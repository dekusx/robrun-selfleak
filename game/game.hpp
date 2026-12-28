#ifndef GAME_HPP
#define GAME_HPP

#include <cstddef>
#include <cstdint>
#include <cstdio>

#include "game/cham-types.hpp"
#include "game/plot-value.hpp"
#include "math/math.hpp"

#define RR_MAX_PLAYERS        640
#define RR_NAME_MAX           40
#define RR_MAX_BONES          RR_CHAM_BONES
#define RR_OFF_BATTLE_WORLD_B 0x528u
#define RR_OFF_BATTLE_ROT_INPUT 0x40u
#define RR_OFF_ROT_YAW          0x10u
#define RR_OFF_ROT_PITCH        0x24u
#define RR_OFF_BIM_SHOT_SIM     0x40u
#define RR_ROSTER_MAX           256

enum { RR_REL_CLAN = 1, RR_REL_POLICE = 2, RR_REL_PARTY = 4 };
enum { RR_LOCAL_CONFIRMED = 1, RR_LOCAL_ESTIMATED = 2 };

inline int rr_relationship_allowed(unsigned flags, int clan, int police, int party) {
	unsigned allowed = (clan ? RR_REL_CLAN : 0) | (police ? RR_REL_POLICE : 0) | (party ? RR_REL_PARTY : 0);
	return (flags & ~allowed) == 0;
}

struct rr_player {
	float bone[RR_MAX_BONES][3];
	int nbones;
	int bone_group[4];
	int mesh_bones;
	int mesh_fresh;
	int full_rig;
	int cham_valid;
	uint32_t cham_sample_at;
	uint64_t cham_rig;
	float cham_skin[RR_CHAM_BONES][12];
	int inveh;
	int vehicle_id;
	int occupants;
	int occupants_known;
	int vehicle_rendered;
	int vehicle_proxy;
	int pos_rendered;
	char veh[20];
	uint64_t addr;
	int32_t id;
	rr_v3 pos;
	rr_v3 model_pos;
	rr_v3 head;
	float dist;
	float rot_yaw;
	float vx;
	float vz;
	int vel_valid;
	unsigned vel_age_ms;
	int dead;
	int downed;
	int local;
	int is_friend;
	unsigned relationships;
	int valid;
	int hidden_in_object;
	int is_vehicle;
	int is_loot;
	int loot_rarity;
	int loot_group;
	int loot_cat;
	int loot_price;
	int loot_extra;
	char icon[32];
	char veh_driver[RR_NAME_MAX];
	float veh_speed;
	int veh_engine;
	int veh_unowned;
	int veh_rented;
	int health;
	int max_health;
	int health_estimated;
	int crouch;
	char role[20];
	char weapon[20];
	char name[RR_NAME_MAX];
	int name_is_label;
	long long public_id;
	char clan_tag[12];
};

struct rr_camera {
	rr_v3 pos;
	rr_q4 rot;
	rr_v3 fwd;
	rr_v3 right;
	rr_v3 up;
	float fov;
	int valid;
	uint64_t model_source;
};

struct rr_pose_diag {
	unsigned attempts;
	unsigned success;
	unsigned failed;
	unsigned reused_mesh;
	unsigned reused_cham;
	unsigned missing_rig;
	unsigned held_spikes;
	unsigned quat_samples;
	unsigned neck_reversals;
	unsigned left_reversals;
	unsigned right_reversals;
	unsigned pair_samples;
	unsigned pair_changes;
	unsigned both_arms_rest;
	unsigned rest_reversions;
	unsigned rotation_run_return[6];
	unsigned mapping_joints;
	unsigned mapping_ambiguous;
	unsigned ambiguous_by_bone[RR_CHAM_BONES];
	unsigned named_joints;
	unsigned mismatched_joints;
	unsigned mismatch_by_bone[RR_CHAM_BONES];
	unsigned change_mask[8];
	unsigned standing_samples;
	unsigned seated_samples;
	unsigned seated_holds;
	unsigned seated_root_bypass;
	unsigned arm_branch_holds[2];
};

struct rr_loot_ent {
	uint64_t obj;
	uint64_t desc;
	uint64_t loot;
	uint64_t inv;
	uint64_t pos_addr;
	uint64_t flag_addr;
	int32_t id;
	int kind;
	int rarity;
	rr_v3 pos;
	char name[64];
};

struct rr_loot_debug {
	uint64_t world;
	uint64_t dict_nodes;
	uint64_t dict_loose;
	int entries_nodes;
	int entries_loose;
	int cached;
	int nodes_seen;
	int nodes_empty;
	int nodes_bad;
	int loose_seen;
	int loose_empty;
	int loose_bad;
};

struct rr_vis_ent {
	uint64_t visible;
	int32_t id;
	int local;
};

struct rr_stance_probe {
	uint64_t stance;
	uint64_t aiming;
	uint64_t target_aiming;
	uint64_t stance_data;
	uint64_t stance_value;
	uint64_t armed_data;
	uint64_t aim_model;
	int64_t end_ts;
	int64_t duration;
	int64_t turn_duration;
	int64_t turning_start;
	float turn_angle;
	float turn_threshold;
	int target_aiming_value;
	int aimed_value;
	int armed_value;
};

struct rr_tripod_desc {
	float height;
	rr_v3 shoulder;
	float hand;
	float distance;
};

struct rr_aim_mods {
	uint64_t rot;
	uint64_t recoil_model;
	uint64_t recoil_updater;
	uint64_t fake_spread;
	uint64_t spread_args;
	uint64_t inertia_data;
};

struct rr_roster_entry {
	int32_t id;
	char name[RR_NAME_MAX];
	char clan[12];
};

struct rr_map_snap {
	int valid;
	int fullscreen;
	float pos_x;
	float pos_z;
	float rotation_deg;
	float camera_size;
	float rect_x;
	float rect_y;
	float rect_w;
	float rect_h;
	float clip_x;
	float clip_y;
	float clip_w;
	float clip_h;
};

int game_init();
int game_entry_probe(uint64_t* world, uint64_t* battle, uint64_t* camera);
void game_gom_diag(FILE* out);
void game_chain_diag(FILE* out);
void game_gom_list_diag(FILE* out);
void game_objlist_diag(FILE* out);
void game_pose_diag_enable();
rr_pose_diag game_pose_diag_results();
int game_pose_diag_init(uint64_t world_hint);
int game_snapshot(rr_player* out, int max, rr_camera* cam);
int game_camera_stamp(unsigned char out[28]);
int game_refresh_render_camera(rr_camera* cam);
int game_discovery_active();
#ifdef RR_PORT_DIAGNOSTICS
int game_is_aiming();
int game_shot_event();
#endif
void game_status(char* out, size_t n);
int game_dump_class(const char* name, FILE* out);
int game_dump_static(const char* name, FILE* out);
int rr_loot_vacuum(int mode, int apply, rr_v3* local_pos_out, int* out_ok, int* out_skipped);
int game_w2s(const rr_camera* cam, const rr_v3* world, int w, int h, float* sx, float* sy);
void game_w2s_many(const rr_camera* cam, const rr_v3* world, int count, int w, int h, float* xy);
int rr_loot_snapshot(rr_loot_ent* out, int max);
int rr_plot_infos(rr_plot_info* out, int max, int* decoder_points, int* decoder_count);
int rr_loot_refresh(rr_loot_debug* dbg);

uint64_t rr_local_player();
uint64_t rr_local_transform();
int rr_local_transforms(uint64_t* sim_tr, uint64_t* server_tr);
int rr_local_rotation_models(uint64_t* rot, uint64_t* rot_interp);
uint64_t rr_battle_input();
uint64_t rr_battle_model();
uint64_t rr_find_class(const char* name);
uint64_t rr_resolve_class(const char* name, const char* field);
uint64_t rr_resolve_class_in(const char* ns, const char* name, const char* field);
int rr_resolve_progress(char* out, size_t n);
int rr_typeinfo_state();
uint64_t rr_find_instance_of(uint64_t klass, unsigned field_off, const char* field_class, uint64_t field_ref);
int rr_character_visible_models(rr_vis_ent* out, int max);
int rr_class_field_offset(uint64_t klass, const char* name);
int rr_write_sent_look(float yaw, float pitch);
void rr_dlog(const char* fmt, ...);

uint64_t rr_sent_look_bind(uint64_t* rot_out);
int rr_write_sent_look_at(uint64_t bim, float yaw, float pitch, int mark_changed, int sim_offset_ms);
int rr_write_shot_look_offset(uint64_t bim, int32_t value);
int rr_read_rot_input(uint64_t rot, float* yaw, float* pitch);
int rr_write_rot_input(uint64_t rot, float yaw, float pitch);
uint64_t rr_look_input_updater(uint64_t bim, uint64_t rot);
int rr_look_input_blocked(uint64_t updater);
int rr_look_input_block(uint64_t updater, int block);
uint64_t rr_look_rotation_updater(uint64_t rot);
int rr_look_rotation_redirect(uint64_t updater, uint64_t from, uint64_t to);
uint64_t rr_look_sensitivity_model(uint64_t rot);
int rr_read_look_sensitivity(uint64_t sens, float* rad_per_count, int* invert_y);
int rr_local_stance_probe(rr_stance_probe* out);
int rr_shot_event();
int rr_write_target_aiming(uint64_t bim, int value);
int rr_aim_tripod_descs(rr_tripod_desc* out, int max);
int rr_config_tripod_descs(rr_tripod_desc out[2]);
void rr_camera_allow_far(int on);
int rr_camera_far_held();
int rr_write_camera_pose(const rr_v3* pos, const rr_v3* fwd, const rr_v3* right, const rr_v3* up, const rr_q4* rot, int write_rot);
void rr_freecam_bind(int on);
int rr_freecam_hold_player();
int rr_write_render_camera(const rr_v3* pos, const rr_q4* rot);
int rr_freecam_probe(rr_v3* pos, rr_q4* rot, rr_v3* brain_pos, rr_q4* brain_rot);
int rr_freecam_pivot(rr_v3* out);
int rr_read_look_rotation(rr_q4* out);
int rr_recoil_offset(float* x, float* y);
int rr_aim_mod_targets(rr_aim_mods* out);
uint64_t rr_battle_updater();
const char* rr_freecam_note();

int game_roster_all(rr_roster_entry* out, int max);
void game_map_update(int vw, int vh);
int game_map_get(rr_map_snap* out);
int game_map_project(const rr_map_snap* m, float wx, float wz, float* sx, float* sy);
uint64_t rr_delegate_value(uint64_t func, int direct_offset, const char* closure);
void game_reattach_reset();
int game_prim_offset();
int game_dict_offset();
int game_instance_mode();
uint64_t game_world_addr();
void game_note_snapshot(int players, int camera_valid);
void game_scene_debug(uint64_t* battle, uint64_t* updater, int* scanning);
uint64_t game_lens_debug();

#endif

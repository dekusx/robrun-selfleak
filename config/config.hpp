#ifndef CONFIG_HPP
#define CONFIG_HPP

#include <cstddef>
#include <cstdint>

#define BR_MAGIC               0x57444D31u
#define BR_VERSION             32u
#define BR_DEFAULTS_REV        2
#define BR_COLOR_COUNT         59
#define BR_NEAR_MAX            24
#define RR_SK_CATS             5
#define RR_SK_MAX_ITEMS        160
#define RR_SK_NAME_MAX         28
#define RR_SK_MAX_BASES        24
#define RR_SK_MAX_BASE_SKINS   24
#define RR_SV_MAX_CARS         40
#define RR_SV_MAX_HELIS        8
#define RR_REPL_PLAYER_STOP_M  200
#define RR_REPL_VEHICLE_STOP_M 570
#define BR_CFG_MAX             64
#define BR_CFG_NAME_MAX        64
#define BR_CFG_DATE_MAX        32

enum {
	BR_COL_MARKER = 0,
	BR_COL_DOWNED = 5,
	BR_COL_NAME = 6,
	BR_COL_WEAPON = 7,
	BR_COL_DISTANCE = 8,
	BR_COL_AIM_CIRCLE = 14,
	BR_COL_BOX_VISIBLE = 15,
	BR_COL_BOX_HIDDEN = 16,
	BR_COL_SKELETON_VISIBLE = 17,
	BR_COL_SKELETON_HIDDEN = 18,
	BR_COL_HEAD = 19,
	BR_COL_CHAM_VISIBLE = 20,
	BR_COL_CHAM_HIDDEN = 21,
	BR_COL_CHAM_OUTLINE = 22,
	BR_COL_HEALTH_HIGH = 23,
	BR_COL_HEALTH_MID = 24,
	BR_COL_HEALTH_LOW = 25,
	BR_COL_HEALTH_BG = 26,
	BR_COL_SILENT_CIRCLE = 31,
	BR_COL_SNAPLINE = 32,
	BR_COL_CLAN = 33,
	BR_COL_POLICE_COWORKER = 34,
	BR_COL_COP = 35,
	BR_COL_ROBBER = 36,
	BR_COL_CIVILIAN = 37,
	BR_COL_CITIZEN = 38,
	BR_COL_FRIEND = 39,
	BR_COL_LOOT_WPN = 40,
	BR_COL_LOOT_EQP = 41,
	BR_COL_LOOT_AMMO = 42,
	BR_COL_LOOT_OBJ = 43,
	BR_COL_LOOT_CARGO = 44,
	BR_COL_LOOT_MONEY = 45,
	BR_COL_LOOT_BAG = 46,
	BR_COL_CAMERA = 47,
	BR_COL_HIDE = 48,
	BR_COL_TRASH = 49,
	BR_COL_FUSE = 50,
	BR_COL_VEHICLE = 51,
	BR_COL_HOUSE = 52,
	BR_COL_AIM_TARGET = 53,
	BR_COL_NAME_HIDDEN = 54,
	BR_COL_WEAPON_HIDDEN = 55,
	BR_COL_DISTANCE_HIDDEN = 56,
	BR_COL_BUYER = 58
};

enum { RR_LC_WPN = 0, RR_LC_EQP, RR_LC_AMMO, RR_LC_OBJ, RR_LC_CARGO, RR_LC_MONEY, RR_LC_BAG, RR_LC_COUNT };
enum { RR_WO_CAM = 0, RR_WO_HIDE, RR_WO_TRASH, RR_WO_FUSE, RR_WO_VEH, RR_WO_HOUSE, RR_WO_BUYER, RR_WO_COUNT };

#define BR_LOOT_CAT_SETTINGS(X, p, dist) \
	X(lc_##p##_on, 1, 0, 1) \
	X(lc_##p##_dist, dist, 10, 1000) \
	X(lc_##p##_p_icon, 1, 0, 1) \
	X(lc_##p##_p_name, 1, 0, 1) \
	X(lc_##p##_p_price, 1, 0, 1) \
	X(lc_##p##_p_rarity, 1, 0, 1) \
	X(lc_##p##_p_dist, 1, 0, 1)

#define BR_WORLD_OBJ_SETTINGS(X, p, dist) \
	X(wo_##p##_dist, dist, 10, 1000) \
	X(wo_##p##_p_icon, 1, 0, 1) \
	X(wo_##p##_p_name, 1, 0, 1) \
	X(wo_##p##_p_dist, 1, 0, 1) \
	X(wo_##p##_p_state, 1, 0, 1)

#define BR_SETTINGS(X) \
	X(enabled, 0, 0, 1) \
	X(show_box, 0, 0, 0) \
	X(show_skeleton, 1, 0, 1) \
	X(show_name, 1, 0, 1) \
	X(show_distance, 1, 0, 1) \
	X(show_weapon, 1, 0, 1) \
	X(show_head, 1, 0, 1) \
	X(head_px, 4, 1, 24) \
	X(role_place, 0, 0, 3) \
	X(show_self, 0, 0, 1) \
	X(show_clan, 1, 0, 1) \
	X(show_police, 1, 0, 1) \
	X(cham_on, 0, 0, 1) \
	X(max_distance, 30000, 0, RR_REPL_VEHICLE_STOP_M * 100) \
	X(skel_distance, 15000, 0, RR_REPL_PLAYER_STOP_M * 100) \
	X(line_w, 1, 1, 4) \
	X(radar_on, 0, 0, 1) \
	X(radar_range, 150, 25, 500) \
	X(pl_on, 0, 0, 1) \
	X(pl_role, 1, 0, 1) \
	X(pl_dist, 1, 0, 1) \
	X(pl_weapon, 1, 0, 1) \
	X(pl_clan, 1, 0, 1) \
	X(pl_max, 20, 5, 64) \
	X(pl_status, 1, 0, 1) \
	X(pl_team, 1, 0, 1) \
	X(pl_x, 98, 0, 100) \
	X(pl_y, 16, 0, 100) \
	X(pl_max_dist, 0, 0, 600) \
	X(show_clan_tag, 1, 0, 1) \
	X(mp_on, 0, 0, 1) \
	X(mp_mini, 1, 0, 1) \
	X(mp_full, 1, 0, 1) \
	X(mp_cars, 1, 0, 1) \
	X(mp_names, 0, 0, 1) \
	X(mp_size, 5, 3, 12) \
	X(clantag_place, 0, 0, 3) \
	X(clantag_order, 6, 0, 7) \
	X(pl_opacity, 85, 20, 100) \
	X(aa_on, 0, 0, 1) \
	X(aa_show_fov, 1, 0, 1) \
	X(arrows_on, 1, 0, 1) \
	X(aa_fov_px, 150, 30, 600) \
	X(aa_key, 0x12, 1, 254) \
	X(aa_speed, 100, 0, 100) \
	X(aa_mode, 0, 0, 1) \
	X(aa_key_mode, 0, 0, 1) \
	X(aa_sticky, 1, 0, 1) \
	X(aa_ignore_knocked, 1, 0, 1) \
	X(aa_target_citizens, 1, 0, 1) \
	X(aa_highlight, 1, 0, 1) \
	X(aa_no_recoil, 0, 0, 1) \
	X(aa_dist, 0, 0, 1000) \
	X(aa_target_clan, 0, 0, 1) \
	X(aa_target_police, 1, 0, 1) \
	X(aa_target_party, 0, 0, 1) \
	X(aa_target_vehicle, 0, 0, 1) \
	X(aa_bone, 0, 0, 9) \
	X(aa_los_on, 0, 0, 1) \
	X(aa_closest_first, 0, 0, 1) \
	X(aa_hum_on, 0, 0, 1) \
	X(aa_hum_delay, 120, 0, 500) \
	X(aa_hum_ramp, 220, 0, 1000) \
	X(aa_hum_turn, 180, 30, 720) \
	X(sa_hit, 100, 0, 100) \
	X(sa_on, 0, 0, 1) \
	X(sa_show_fov, 1, 0, 1) \
	X(sa_fov_px, 80, 10, 600) \
	X(sa_key, 0x05, 1, 254) \
	X(sa_bone, 0, 0, 9) \
	X(sa_target_vehicle, 0, 0, 1) \
	X(fc_on, 0, 0, 1) \
	X(fc_key, 0x72, 1, 254) \
	X(fc_speed, 8, 2, 40) \
	X(show_loot, 0, 0, 1) \
	X(show_loot_nodes, 0, 0, 1) \
	X(loot_tier_none, 1, 0, 1) \
	X(loot_tier_common, 1, 0, 1) \
	X(loot_tier_uncommon, 1, 0, 1) \
	X(loot_tier_rare, 1, 0, 1) \
	X(loot_tier_epic, 1, 0, 1) \
	X(loot_tier_legendary, 1, 0, 1) \
	X(loot_tier_exotic, 1, 0, 1) \
	X(show_containers, 0, 0, 1) \
	X(show_doors, 0, 0, 1) \
	X(show_dropped_loot, 0, 0, 1) \
	X(show_vehicle_loot, 0, 0, 1) \
	X(show_cargo, 0, 0, 1) \
	X(show_cameras, 0, 0, 1) \
	X(show_trash_bins, 1, 0, 1) \
	X(show_fuse_boxes, 1, 0, 1) \
	X(show_hide_objects, 0, 0, 1) \
	X(show_buyers, 0, 0, 1) \
	X(loot_icons, 1, 0, 1) \
	X(loot_icon_px, 26, 12, 64) \
	X(lg_on, 0, 0, 1) \
	X(lg_radius, 6, 1, 25) \
	X(lg_min_m, 10, 0, 100) \
	X(lg_loot, 1, 0, 1) \
	X(lg_trash, 1, 0, 1) \
	X(lg_fuse, 1, 0, 1) \
	X(lg_cameras, 0, 0, 1) \
	X(lg_hide, 0, 0, 1) \
	X(lg_vehicles, 0, 0, 1) \
	X(lg_houses, 0, 0, 1) \
	BR_LOOT_CAT_SETTINGS(X, wpn, 150) \
	BR_LOOT_CAT_SETTINGS(X, eqp, 150) \
	BR_LOOT_CAT_SETTINGS(X, ammo, 100) \
	BR_LOOT_CAT_SETTINGS(X, obj, 150) \
	BR_LOOT_CAT_SETTINGS(X, cargo, 300) \
	BR_LOOT_CAT_SETTINGS(X, money, 300) \
	BR_LOOT_CAT_SETTINGS(X, bag, 200) \
	BR_WORLD_OBJ_SETTINGS(X, cam, 150) \
	BR_WORLD_OBJ_SETTINGS(X, hide, 150) \
	BR_WORLD_OBJ_SETTINGS(X, trash, 100) \
	BR_WORLD_OBJ_SETTINGS(X, fuse, 100) \
	BR_WORLD_OBJ_SETTINGS(X, veh, 400) \
	BR_WORLD_OBJ_SETTINGS(X, house, 400) \
	BR_WORLD_OBJ_SETTINGS(X, buyer, 300) \
	X(wo_veh_p_type, 0, 0, 1) \
	X(wo_veh_p_owner, 1, 0, 1) \
	X(wo_veh_p_driver, 1, 0, 1) \
	X(wo_veh_p_speed, 1, 0, 1) \
	X(wo_veh_p_engine, 1, 0, 1) \
	X(veh_fade_on, 0, 0, 1) \
	X(veh_fade_start, 100, 10, RR_REPL_VEHICLE_STOP_M) \
	X(veh_fade_end, 250, 10, RR_REPL_VEHICLE_STOP_M) \
	X(cb_on, 0, 0, 1) \
	X(cb_key, 0, 0, 254) \
	X(cb_key_mode, 0, 0, 1) \
	X(cb_hide_ammo, 1, 0, 1) \
	X(cb_hide_weapons, 0, 0, 1) \
	X(cb_hide_objects, 1, 0, 1) \
	X(cb_hide_equipment, 0, 0, 1) \
	X(cb_hide_vehicles, 1, 0, 1) \
	X(cb_hide_cargo, 1, 0, 1) \
	X(cb_hide_houses, 1, 0, 1) \
	X(cb_hide_cameras, 1, 0, 1) \
	X(cb_hide_trash, 1, 0, 1) \
	X(cb_hide_fuse, 1, 0, 1) \
	X(cb_hide_hide, 1, 0, 1) \
	X(cb_hide_buyers, 0, 0, 1) \
	X(cb_hide_bags, 0, 0, 1) \
	X(cb_hide_money, 0, 0, 1) \
	X(cb_hide_fov, 0, 0, 1) \
	X(cb_hide_radar, 0, 0, 1) \
	X(radar_world, 0, 0, 1) \
	X(show_crouch, 0, 0, 1) \
	X(show_health, 0, 0, 1) \
	X(show_vehicle_markers, 0, 0, 1) \
	X(show_vehicle_occupants, 0, 0, 1) \
	X(esp_simple_veh, 1, 0, 1) \
	X(los_on, 1, 0, 1) \
	X(sa_los_on, 1, 0, 1) \
	X(show_snapline, 1, 0, 1) \
	X(show_health_bar, 0, 0, 0) \
	X(bar_place, 3, 0, 3) \
	X(faction_colors, 1, 1, 1) \
	X(cham_style, 0, 0, 1) \
	X(cham_opacity, 75, 10, 100) \
	X(cham_outline, 1, 0, 1) \
	X(cham_outline_px, 2, 1, 4) \
	X(cham_rim, 45, 0, 100) \
	X(show_plots, 0, 0, 1) \
	X(tb_on, 0, 0, 1) \
	X(tb_key, 0, 0, 254) \
	X(tb_delay, 40, 0, 500) \
	X(tb_los, 1, 0, 1) \
	X(tb_radius, 100, 50, 300) \
	X(tb_always, 1, 0, 1) \
	X(loot_distance, 150, 25, 1000) \
	X(sa_dist, 0, 0, 1000) \
	X(menu_key, 0x34, 1, 254) \
	X(streamproof, 0, 0, 1) \
	X(wm_top, 0, 0, 1) \
	X(show_role, 1, 0, 1) \
	X(name_place, 0, 0, 3) \
	X(weapon_place, 1, 0, 3) \
	X(distance_place, 1, 0, 3) \
	X(crouch_place, 1, 0, 3) \
	X(health_place, 1, 0, 3) \
	X(name_order, 0, 0, 7) \
	X(role_order, 1, 0, 7) \
	X(distance_order, 2, 0, 7) \
	X(weapon_order, 3, 0, 7) \
	X(health_order, 4, 0, 7) \
	X(crouch_order, 5, 0, 7) \
	X(friends_hide, 0, 0, 1) \
	X(fr_key, 0, 0, 254) \
	X(sa_always, 0, 0, 1) \
	X(hv_on, 0, 0, 1) \
	X(hv_range, 150, 25, 1000) \
	X(hv_fov_px, 0, 0, 600) \
	X(hv_marker, 1, 0, 1) \
	X(hv_mk_owner, 1, 0, 1) \
	X(hv_mk_value, 1, 0, 1) \
	X(hv_mk_cash, 1, 0, 1) \
	X(hv_mk_cargo, 1, 0, 1) \
	X(hv_mk_defense, 1, 0, 1) \
	X(hv_mk_storage, 1, 0, 1) \
	X(hv_mk_raid, 1, 0, 1) \
	X(hv_mk_decoders, 1, 0, 1) \
	X(hv_mk_containers, 0, 0, 1) \
	X(hv_mk_table_cargo, 0, 0, 1) \
	X(hv_mk_rack_cargo, 0, 0, 1) \
	X(hv_min_value, 0, 0, 1000) \
	X(os_on, 0, 0, 1) \
	X(os_turn, 60, 20, 85) \
	X(live_presence, 1, 0, 1) \
	X(sp_on, 0, 0, 1) \
	X(sp_key, 0x76, 1, 254) \
	X(sp_speed, 720, 30, 3600) \
	X(sp_pitch, 0, -89, 89) \
	X(sp_self, 1, 0, 1) \
	X(sk_on, 0, 0, 1) \
	X(sk_body, 0, 0, RR_SK_MAX_ITEMS) \
	X(sk_fbody, 0, 0, RR_SK_MAX_ITEMS) \
	X(sk_bag, 0, 0, RR_SK_MAX_ITEMS) \
	X(sk_mask, 0, 0, RR_SK_MAX_ITEMS) \
	X(sk_keychain, 0, 0, RR_SK_MAX_ITEMS) \
	X(sk_weapon_on, 0, 0, 1) \
	X(sk_w0, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w1, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w2, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w3, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w4, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w5, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w6, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w7, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w8, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w9, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w10, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w11, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w12, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w13, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w14, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w15, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w16, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w17, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w18, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w19, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w20, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w21, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w22, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(sk_w23, 0, 0, RR_SK_MAX_BASE_SKINS) \
	X(ul_on, 0, 0, 1) \
	X(ul_follow, 1, 0, 1) \
	X(sv_on, 0, 0, 1) \
	X(sv_c0, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c1, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c2, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c3, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c4, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c5, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c6, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c7, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c8, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c9, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c10, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c11, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c12, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c13, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c14, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c15, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c16, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c17, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c18, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c19, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c20, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c21, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c22, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c23, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c24, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c25, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c26, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c27, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c28, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c29, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c30, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c31, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c32, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c33, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c34, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c35, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c36, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c37, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c38, 0, 0, RR_SV_MAX_CARS) \
	X(sv_c39, 0, 0, RR_SV_MAX_CARS) \
	X(sv_h0, 0, 0, RR_SV_MAX_HELIS) \
	X(sv_h1, 0, 0, RR_SV_MAX_HELIS) \
	X(sv_h2, 0, 0, RR_SV_MAX_HELIS) \
	X(sv_h3, 0, 0, RR_SV_MAX_HELIS) \
	X(sv_h4, 0, 0, RR_SV_MAX_HELIS) \
	X(sv_h5, 0, 0, RR_SV_MAX_HELIS) \
	X(sv_h6, 0, 0, RR_SV_MAX_HELIS) \
	X(sv_h7, 0, 0, RR_SV_MAX_HELIS)

struct br_color {
	unsigned char rgb[3];
};

struct br_nearby_entry {
	char name[40];
	char role[20];
	int dist_m;
	int is_friend;
	int has_name;
	long long public_id;
};

struct br_config {
	unsigned int magic;
	unsigned int version;
#define BR_DECLARE(field, initial, minimum, maximum) int field;
	BR_SETTINGS(BR_DECLARE)
#undef BR_DECLARE
	br_color color[BR_COLOR_COUNT];

	int sk_count[RR_SK_CATS];
	char sk_names[RR_SK_CATS][RR_SK_MAX_ITEMS][RR_SK_NAME_MAX];
	int sk_wbase_count;
	char sk_wbase_names[RR_SK_MAX_BASES][RR_SK_NAME_MAX];
	int sk_wskin_count[RR_SK_MAX_BASES];
	char sk_wskin_names[RR_SK_MAX_BASES][RR_SK_MAX_BASE_SKINS][RR_SK_NAME_MAX];
	int sk_cur_base;
	int sv_car_count;
	char sv_car_names[RR_SV_MAX_CARS][RR_SK_NAME_MAX];
	unsigned char sv_car_group[RR_SV_MAX_CARS];
	int sv_heli_count;
	char sv_heli_names[RR_SV_MAX_HELIS][RR_SK_NAME_MAX];
	unsigned char sv_heli_group[RR_SV_MAX_HELIS];
	unsigned char sv_car_family[RR_SV_MAX_CARS];
	unsigned char sv_heli_family[RR_SV_MAX_HELIS];
	int sv_cur_car;
	int sv_cur_heli;

	int menu_open;
	int menu_typing;
	int telem_targets;
	int telem_game_pid;
	int telem_cham_n;
	int telem_los_state;
	int telem_pose_reject;
	br_nearby_entry nearby[BR_NEAR_MAX];
	int nearby_n;
	char hv_status[64];
	char am_status[64];
	unsigned long long telem_aim_addr;
	float telem_aim_point[3];
	char cx_status[64];
	char os_status[64];

#ifdef RR_PORT_DIAGNOSTICS
	int show_vehicles;
#endif
};

struct br_loot_cat {
	int* on;
	int* dist;
	int* icon;
	int* name;
	int* price;
	int* rarity;
	int* distance;
	int color;
};

struct br_world_obj {
	int* on;
	int* dist;
	int* icon;
	int* name;
	int* distance;
	int* state;
	int color;
};

extern br_config g_cfg;
extern char g_cfg_error[128];

struct br_config_meta {
	char name[BR_CFG_NAME_MAX];
	char date[BR_CFG_DATE_MAX];
	int icon;
};

void config_init();
int config_set(br_config* config, const char* key, int value);
int config_save();
int config_load();
int config_list(br_config_meta* out, int max_count, int* out_count);
int config_save_named(const char* name, int icon);
int config_load_named(const char* name);
int config_delete_named(const char* name);

inline int config_loot_rarity_visible(const br_config* config, int rarity) {
	switch (rarity) {
	case 1:
		return config->loot_tier_common;
	case 2:
		return config->loot_tier_uncommon;
	case 3:
		return config->loot_tier_rare;
	case 4:
		return config->loot_tier_epic;
	case 5:
		return config->loot_tier_legendary;
	case 6:
		return config->loot_tier_exotic;
	default:
		return config->loot_tier_none;
	}
}

#define BR_LC_ROW(p, col) { &config->lc_##p##_on, &config->lc_##p##_dist, &config->lc_##p##_p_icon, &config->lc_##p##_p_name, &config->lc_##p##_p_price, &config->lc_##p##_p_rarity, &config->lc_##p##_p_dist, col }
#define BR_WO_ROW(on, p, col) { &config->on, &config->wo_##p##_dist, &config->wo_##p##_p_icon, &config->wo_##p##_p_name, &config->wo_##p##_p_dist, &config->wo_##p##_p_state, col }

inline br_loot_cat config_loot_cat(br_config* config, int category) {
	br_loot_cat none = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, BR_COL_MARKER };
	switch (category) {
	case RR_LC_WPN: { br_loot_cat c = BR_LC_ROW(wpn, BR_COL_LOOT_WPN); return c; }
	case RR_LC_EQP: { br_loot_cat c = BR_LC_ROW(eqp, BR_COL_LOOT_EQP); return c; }
	case RR_LC_AMMO: { br_loot_cat c = BR_LC_ROW(ammo, BR_COL_LOOT_AMMO); return c; }
	case RR_LC_OBJ: { br_loot_cat c = BR_LC_ROW(obj, BR_COL_LOOT_OBJ); return c; }
	case RR_LC_CARGO: { br_loot_cat c = BR_LC_ROW(cargo, BR_COL_LOOT_CARGO); return c; }
	case RR_LC_MONEY: { br_loot_cat c = BR_LC_ROW(money, BR_COL_LOOT_MONEY); return c; }
	case RR_LC_BAG: { br_loot_cat c = BR_LC_ROW(bag, BR_COL_LOOT_BAG); return c; }
	default:
		return none;
	}
}

inline br_world_obj config_world_obj(br_config* config, int kind) {
	br_world_obj none = { nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, BR_COL_MARKER };
	switch (kind) {
	case RR_WO_CAM: { br_world_obj w = BR_WO_ROW(show_cameras, cam, BR_COL_CAMERA); return w; }
	case RR_WO_HIDE: { br_world_obj w = BR_WO_ROW(show_hide_objects, hide, BR_COL_HIDE); return w; }
	case RR_WO_TRASH: { br_world_obj w = BR_WO_ROW(show_trash_bins, trash, BR_COL_TRASH); return w; }
	case RR_WO_FUSE: { br_world_obj w = BR_WO_ROW(show_fuse_boxes, fuse, BR_COL_FUSE); return w; }
	case RR_WO_VEH: { br_world_obj w = BR_WO_ROW(show_vehicle_markers, veh, BR_COL_VEHICLE); return w; }
	case RR_WO_HOUSE: { br_world_obj w = BR_WO_ROW(show_plots, house, BR_COL_HOUSE); return w; }
	case RR_WO_BUYER: { br_world_obj w = BR_WO_ROW(show_buyers, buyer, BR_COL_BUYER); return w; }
	default:
		return none;
	}
}

inline int* config_skin_weapon_slot(br_config* config, int base) {
	switch (base) {
	case 0: return &config->sk_w0;   case 1: return &config->sk_w1;   case 2: return &config->sk_w2;
	case 3: return &config->sk_w3;   case 4: return &config->sk_w4;   case 5: return &config->sk_w5;
	case 6: return &config->sk_w6;   case 7: return &config->sk_w7;   case 8: return &config->sk_w8;
	case 9: return &config->sk_w9;   case 10: return &config->sk_w10; case 11: return &config->sk_w11;
	case 12: return &config->sk_w12; case 13: return &config->sk_w13; case 14: return &config->sk_w14;
	case 15: return &config->sk_w15; case 16: return &config->sk_w16; case 17: return &config->sk_w17;
	case 18: return &config->sk_w18; case 19: return &config->sk_w19; case 20: return &config->sk_w20;
	case 21: return &config->sk_w21; case 22: return &config->sk_w22; case 23: return &config->sk_w23;
	default: return nullptr;
	}
}

inline int* config_vskin_car_slot(br_config* config, int base) {
	switch (base) {
	case 0: return &config->sv_c0;   case 1: return &config->sv_c1;   case 2: return &config->sv_c2;
	case 3: return &config->sv_c3;   case 4: return &config->sv_c4;   case 5: return &config->sv_c5;
	case 6: return &config->sv_c6;   case 7: return &config->sv_c7;   case 8: return &config->sv_c8;
	case 9: return &config->sv_c9;   case 10: return &config->sv_c10; case 11: return &config->sv_c11;
	case 12: return &config->sv_c12; case 13: return &config->sv_c13; case 14: return &config->sv_c14;
	case 15: return &config->sv_c15; case 16: return &config->sv_c16; case 17: return &config->sv_c17;
	case 18: return &config->sv_c18; case 19: return &config->sv_c19; case 20: return &config->sv_c20;
	case 21: return &config->sv_c21; case 22: return &config->sv_c22; case 23: return &config->sv_c23;
	case 24: return &config->sv_c24; case 25: return &config->sv_c25; case 26: return &config->sv_c26;
	case 27: return &config->sv_c27; case 28: return &config->sv_c28; case 29: return &config->sv_c29;
	case 30: return &config->sv_c30; case 31: return &config->sv_c31; case 32: return &config->sv_c32;
	case 33: return &config->sv_c33; case 34: return &config->sv_c34; case 35: return &config->sv_c35;
	case 36: return &config->sv_c36; case 37: return &config->sv_c37; case 38: return &config->sv_c38;
	case 39: return &config->sv_c39;
	default: return nullptr;
	}
}

inline int* config_vskin_heli_slot(br_config* config, int base) {
	switch (base) {
	case 0: return &config->sv_h0; case 1: return &config->sv_h1; case 2: return &config->sv_h2; case 3: return &config->sv_h3;
	case 4: return &config->sv_h4; case 5: return &config->sv_h5; case 6: return &config->sv_h6; case 7: return &config->sv_h7;
	default: return nullptr;
	}
}

inline int* config_skin_category_slot(br_config* config, int category) {
	switch (category) {
	case 0: return &config->sk_body;
	case 1: return &config->sk_fbody;
	case 2: return &config->sk_bag;
	case 3: return &config->sk_mask;
	case 4: return &config->sk_keychain;
	default: return nullptr;
	}
}

#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "config/config.hpp"
#include "features/visuals/esp/esp.hpp"
#include "game/friends.hpp"
#include "menu/menu.hpp"
#include "shared/shared.hpp"
#include "vendor/imgui/imgui.h"
#include "vendor/imgui/imgui_internal.h"
#include "vendor/imgui/impl/imgui_impl_dx11.h"
#include "vendor/imgui/impl/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

HWND g_menu_hwnd = nullptr;
ID3D11Device* g_dev = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain1* g_swap = nullptr;
ID3D11RenderTargetView* g_rtv = nullptr;
IDCompositionDevice* g_dcomp = nullptr;
IDCompositionTarget* g_dtarget = nullptr;
IDCompositionVisual* g_dvisual = nullptr;

int g_win_w = 1920;
int g_win_h = 1080;

HANDLE g_thread = nullptr;
DWORD g_thread_id = 0;
volatile LONG g_menu_quit = 0;
volatile LONG g_visible = 1;
HWND g_prev_fg = nullptr;
bool g_imgui_ready = false;

int* g_active_bind = nullptr;
bool g_bind_allow_clear = false;

int g_ui_loot_cat = 0;
int g_ui_world_obj = 0;
int g_ui_car_base = 0;
int g_ui_heli_base = 0;

std::vector<br_config_meta> g_cfg_items;
int g_selected_cfg = 0;
std::string g_loaded_cfg_name;
char g_new_cfg_name[BR_CFG_NAME_MAX] = "";
char g_cfg_status[128] = "";
bool g_cfg_seeded = false;

long long g_edit_friend_id = 0;
char g_edit_friend_label[RR_FRIEND_NAME_MAX] = "";

void RefreshConfigList(const char* selectName = nullptr) {
	br_config_meta tmp[BR_CFG_MAX]{};
	int cnt = 0;
	if (!config_list(tmp, BR_CFG_MAX, &cnt))
		cnt = 0;

	g_cfg_items.assign(tmp, tmp + cnt);
	if (selectName) {
		for (int i = 0; i < cnt; ++i) {
			if (_stricmp(g_cfg_items[i].name, selectName) == 0) {
				g_selected_cfg = i;
				break;
			}
		}
	}
	if (cnt == 0)
		g_selected_cfg = 0;
	else
		g_selected_cfg = ImClamp(g_selected_cfg, 0, cnt - 1);
}

const char* VkName(int vk) {
	static char buf[32];
	if (vk <= 0)
		return "None";
	switch (vk) {
	case VK_LBUTTON:  return "LMB";
	case VK_RBUTTON:  return "RMB";
	case VK_MBUTTON:  return "MMB";
	case VK_XBUTTON1: return "Mouse4";
	case VK_XBUTTON2: return "Mouse5";
	case VK_SPACE:    return "Space";
	case VK_RETURN:   return "Enter";
	case VK_TAB:      return "Tab";
	case VK_BACK:     return "Backspace";
	case VK_DELETE:   return "Delete";
	case VK_INSERT:   return "Insert";
	case VK_HOME:     return "Home";
	case VK_END:      return "End";
	case VK_PRIOR:    return "PageUp";
	case VK_NEXT:     return "PageDown";
	case VK_LEFT:     return "Left";
	case VK_RIGHT:    return "Right";
	case VK_UP:       return "Up";
	case VK_DOWN:     return "Down";
	case VK_SHIFT:
	case VK_LSHIFT:
	case VK_RSHIFT:   return "Shift";
	case VK_CONTROL:
	case VK_LCONTROL:
	case VK_RCONTROL: return "Ctrl";
	case VK_MENU:
	case VK_LMENU:
	case VK_RMENU:    return "Alt";
	case VK_CAPITAL:  return "CapsLock";
	case VK_OEM_7:    return "'";
	case VK_OEM_COMMA:return ",";
	case VK_OEM_PERIOD:return ".";
	case VK_OEM_1:    return ";";
	case VK_OEM_2:    return "/";
	case VK_OEM_5:    return "\\";
	case VK_OEM_4:    return "[";
	case VK_OEM_6:    return "]";
	case VK_OEM_3:    return "`";
	case VK_OEM_MINUS:return "-";
	case VK_OEM_PLUS: return "=";
	default:
		if (vk >= 'A' && vk <= 'Z') {
			buf[0] = (char)vk;
			buf[1] = 0;
			return buf;
		}
		if (vk >= '0' && vk <= '9') {
			buf[0] = (char)vk;
			buf[1] = 0;
			return buf;
		}
		if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
			snprintf(buf, sizeof(buf), "Num%d", vk - VK_NUMPAD0);
			return buf;
		}
		if (vk >= VK_F1 && vk <= VK_F12) {
			snprintf(buf, sizeof(buf), "F%d", vk - VK_F1 + 1);
			return buf;
		}
		snprintf(buf, sizeof(buf), "0x%02X", vk);
		return buf;
	}
}

void PollActiveBind() {
	if (!g_active_bind)
		return;

	if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
		g_active_bind = nullptr;
		return;
	}
	if (g_bind_allow_clear && ((GetAsyncKeyState(VK_BACK) & 0x8000) || (GetAsyncKeyState(VK_DELETE) & 0x8000))) {
		*g_active_bind = 0;
		g_active_bind = nullptr;
		return;
	}

	static const int kBindable[] = {
		VK_XBUTTON1, VK_XBUTTON2, VK_MBUTTON, VK_RBUTTON,
		VK_SHIFT, VK_CONTROL, VK_MENU, VK_SPACE, VK_TAB, VK_CAPITAL,
		VK_INSERT, VK_HOME, VK_END, VK_PRIOR, VK_NEXT,
		VK_F1, VK_F2, VK_F3, VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12,
		VK_OEM_1, VK_OEM_2, VK_OEM_3, VK_OEM_4, VK_OEM_5, VK_OEM_6, VK_OEM_7, VK_OEM_COMMA, VK_OEM_PERIOD, VK_OEM_MINUS, VK_OEM_PLUS
	};

	for (int vk = '0'; vk <= '9'; ++vk) {
		if (GetAsyncKeyState(vk) & 0x8000) {
			*g_active_bind = vk;
			g_active_bind = nullptr;
			return;
		}
	}
	for (int vk = 'A'; vk <= 'Z'; ++vk) {
		if (GetAsyncKeyState(vk) & 0x8000) {
			*g_active_bind = vk;
			g_active_bind = nullptr;
			return;
		}
	}
	for (int vk = VK_NUMPAD0; vk <= VK_NUMPAD9; ++vk) {
		if (GetAsyncKeyState(vk) & 0x8000) {
			*g_active_bind = vk;
			g_active_bind = nullptr;
			return;
		}
	}
	for (int vk : kBindable) {
		if (GetAsyncKeyState(vk) & 0x8000) {
			*g_active_bind = vk;
			g_active_bind = nullptr;
			return;
		}
	}
}

bool FlagCheckbox(const char* label, int* field) {
	bool b = (*field != 0);
	if (ImGui::Checkbox(label, &b)) {
		*field = b ? 1 : 0;
		return true;
	}
	return false;
}

void KeybindControl(const char* label, int* vk_field, bool allow_clear) {
	ImGui::PushID(vk_field);
	ImGui::TextUnformatted(label);
	ImGui::SameLine(180.0f);
	const char* text = (g_active_bind == vk_field) ? "Press key..." : VkName(*vk_field);
	if (ImGui::Button(text, ImVec2(110.0f, 0.0f))) {
		g_active_bind = vk_field;
		g_bind_allow_clear = allow_clear;
	}
	if (allow_clear && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
		*vk_field = 0;
		if (g_active_bind == vk_field)
			g_active_bind = nullptr;
	}
	ImGui::PopID();
}

void ColorSlotEdit(const char* label, int slot) {
	if (slot < 0 || slot >= BR_COLOR_COUNT)
		return;
	float c[3] = {
		g_cfg.color[slot].rgb[0] / 255.0f,
		g_cfg.color[slot].rgb[1] / 255.0f,
		g_cfg.color[slot].rgb[2] / 255.0f
	};
	if (ImGui::ColorEdit3(label, c, ImGuiColorEditFlags_NoInputs)) {
		g_cfg.color[slot].rgb[0] = (unsigned char)std::lround(ImSaturate(c[0]) * 255.0f);
		g_cfg.color[slot].rgb[1] = (unsigned char)std::lround(ImSaturate(c[1]) * 255.0f);
		g_cfg.color[slot].rgb[2] = (unsigned char)std::lround(ImSaturate(c[2]) * 255.0f);
	}
}

void DrawPlaceRow(const char* name, int* enabled, int* place, int* order) {
	static const char* kPlaceItems[] = { "Above", "Below", "Right", "Left" };
	ImGui::PushID(enabled);
	FlagCheckbox(name, enabled);
	ImGui::SameLine(160.0f);
	ImGui::SetNextItemWidth(90.0f);
	ImGui::Combo("##place", place, kPlaceItems, IM_ARRAYSIZE(kPlaceItems));
	ImGui::SameLine();
	ImGui::SetNextItemWidth(70.0f);
	ImGui::SliderInt("##order", order, 0, 7, "Ord %d");
	ImGui::PopID();
}

void DrawCombatTab() {
	static const char* kAimMode[] = { "Linear", "Adaptive" };
	static const char* kKeyMode[] = { "Hold", "Toggle" };
	static const char* kHitbox[] = {
		"Head", "Neck & shoulders", "Chest & spine", "Pelvis & hips",
		"Closest body joint", "Arms", "Legs", "Face", "Hands & fingers", "Feet & toes"
	};

	ImGui::Columns(2, "combat_cols", true);

	ImGui::BeginChild("aimbot_child", ImVec2(0, 0), false);
	ImGui::SeparatorText("Aimbot");
	FlagCheckbox("Enable Aimbot", &g_cfg.aa_on);
	KeybindControl("Aim Key", &g_cfg.aa_key, false);
	ImGui::Combo("Key Mode##aa", &g_cfg.aa_key_mode, kKeyMode, IM_ARRAYSIZE(kKeyMode));
	ImGui::Combo("Aim Mode##aa", &g_cfg.aa_mode, kAimMode, IM_ARRAYSIZE(kAimMode));
	ImGui::Combo("Target Group##aa", &g_cfg.aa_bone, kHitbox, IM_ARRAYSIZE(kHitbox));
	ImGui::SliderInt("FOV Radius (px)##aa", &g_cfg.aa_fov_px, 30, 600);
	ImGui::SliderInt("Smoothness / Speed##aa", &g_cfg.aa_speed, 0, 100);
	ImGui::SliderInt("Max Distance (m)##aa", &g_cfg.aa_dist, 0, 1000);
	FlagCheckbox("Show FOV Circle##aa", &g_cfg.aa_show_fov);
	FlagCheckbox("Offscreen FOV Arrows", &g_cfg.arrows_on);
	FlagCheckbox("Visible Only##aa", &g_cfg.aa_los_on);
	FlagCheckbox("Closest First", &g_cfg.aa_closest_first);
	FlagCheckbox("Sticky Target", &g_cfg.aa_sticky);
	FlagCheckbox("Ignore Knocked", &g_cfg.aa_ignore_knocked);
	FlagCheckbox("Highlight Target", &g_cfg.aa_highlight);
	FlagCheckbox("No Recoil", &g_cfg.aa_no_recoil);

	ImGui::SeparatorText("Aim Targets");
	FlagCheckbox("Party Members", &g_cfg.aa_target_party);
	FlagCheckbox("Clan Members", &g_cfg.aa_target_clan);
	FlagCheckbox("Police Coworkers", &g_cfg.aa_target_police);
	FlagCheckbox("Civilians", &g_cfg.aa_target_citizens);
	FlagCheckbox("In Vehicle (RISKY)", &g_cfg.aa_target_vehicle);

	ImGui::SeparatorText("Humanizer");
	FlagCheckbox("Enable Humanizer", &g_cfg.aa_hum_on);
	ImGui::SliderInt("Delay (ms)", &g_cfg.aa_hum_delay, 0, 500);
	ImGui::SliderInt("Ramp (ms)", &g_cfg.aa_hum_ramp, 0, 1000);
	ImGui::SliderInt("Turn Rate", &g_cfg.aa_hum_turn, 30, 720);
	ImGui::EndChild();

	ImGui::NextColumn();

	ImGui::BeginChild("silent_trigger_child", ImVec2(0, 0), false);
	ImGui::SeparatorText("Silent Aim");
	FlagCheckbox("Enable Silent Aim", &g_cfg.sa_on);
	KeybindControl("Silent Key", &g_cfg.sa_key, false);
	FlagCheckbox("Always Active##sa", &g_cfg.sa_always);
	ImGui::Combo("Target Group##sa", &g_cfg.sa_bone, kHitbox, IM_ARRAYSIZE(kHitbox));
	FlagCheckbox("Visible Only##sa", &g_cfg.sa_los_on);
	FlagCheckbox("Target Vehicle##sa", &g_cfg.sa_target_vehicle);
	FlagCheckbox("Show FOV Circle##sa", &g_cfg.sa_show_fov);
	ImGui::SliderInt("FOV Radius (px)##sa", &g_cfg.sa_fov_px, 10, 600);
	ImGui::SliderInt("Hit Chance (%)##sa", &g_cfg.sa_hit, 0, 100);
	ImGui::SliderInt("Max Distance (m)##sa", &g_cfg.sa_dist, 0, 1000);

	ImGui::Spacing();
	ImGui::SeparatorText("Triggerbot");
	FlagCheckbox("Enable Triggerbot", &g_cfg.tb_on);
	KeybindControl("Trigger Key", &g_cfg.tb_key, true);
	FlagCheckbox("Always Active##tb", &g_cfg.tb_always);
	FlagCheckbox("Visible Only##tb", &g_cfg.tb_los);
	ImGui::SliderInt("Shot Delay (ms)##tb", &g_cfg.tb_delay, 0, 500);
	ImGui::SliderInt("Head Radius Scale (%)##tb", &g_cfg.tb_radius, 50, 300);
	ImGui::EndChild();

	ImGui::Columns(1);
}

void DrawPlayersTab() {
	static const char* kChamStyle[] = { "Shaded", "Flat" };
	if (ImGui::BeginTabBar("PlayersSubTabs")) {
		if (ImGui::BeginTabItem("Player ESP")) {
			ImGui::Columns(2, "esp_cols", true);
			FlagCheckbox("Enable Player ESP", &g_cfg.enabled);
			FlagCheckbox("Visible Check (LOS)", &g_cfg.los_on);
			FlagCheckbox("Skeleton", &g_cfg.show_skeleton);
			FlagCheckbox("Head Dot", &g_cfg.show_head);
			ImGui::SliderInt("Head Size (px)", &g_cfg.head_px, 1, 24);
			FlagCheckbox("Snaplines", &g_cfg.show_snapline);
			ImGui::SliderInt("Line Width", &g_cfg.line_w, 1, 4);
			FlagCheckbox("Simple Vehicle Occupants", &g_cfg.esp_simple_veh);
			FlagCheckbox("Show Local Player", &g_cfg.show_self);
			FlagCheckbox("Show Clan", &g_cfg.show_clan);
			FlagCheckbox("Show Police", &g_cfg.show_police);
			FlagCheckbox("Hide Friends", &g_cfg.friends_hide);

			int esp_m = g_cfg.max_distance / 100;
			if (ImGui::SliderInt("ESP Range (m)", &esp_m, 0, RR_REPL_VEHICLE_STOP_M))
				g_cfg.max_distance = esp_m * 100;
			int skel_m = g_cfg.skel_distance / 100;
			if (ImGui::SliderInt("Skeleton Range (m)", &skel_m, 0, RR_REPL_PLAYER_STOP_M))
				g_cfg.skel_distance = skel_m * 100;

			ImGui::NextColumn();
			ImGui::SeparatorText("ESP Labels & Layout");
			DrawPlaceRow("Name", &g_cfg.show_name, &g_cfg.name_place, &g_cfg.name_order);
			DrawPlaceRow("Role", &g_cfg.show_role, &g_cfg.role_place, &g_cfg.role_order);
			DrawPlaceRow("Weapon", &g_cfg.show_weapon, &g_cfg.weapon_place, &g_cfg.weapon_order);
			DrawPlaceRow("Distance", &g_cfg.show_distance, &g_cfg.distance_place, &g_cfg.distance_order);
			DrawPlaceRow("Health", &g_cfg.show_health, &g_cfg.health_place, &g_cfg.health_order);
			DrawPlaceRow("Crouch", &g_cfg.show_crouch, &g_cfg.crouch_place, &g_cfg.crouch_order);
			DrawPlaceRow("Clan Tag", &g_cfg.show_clan_tag, &g_cfg.clantag_place, &g_cfg.clantag_order);
			ImGui::Columns(1);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Chams & Radar")) {
			ImGui::Columns(2, "chams_radar_cols", true);
			ImGui::SeparatorText("Chams");
			FlagCheckbox("Enable Chams", &g_cfg.cham_on);
			ImGui::Combo("Cham Style", &g_cfg.cham_style, kChamStyle, IM_ARRAYSIZE(kChamStyle));
			ImGui::SliderInt("Opacity (%)", &g_cfg.cham_opacity, 10, 100);
			FlagCheckbox("Outline", &g_cfg.cham_outline);
			ImGui::SliderInt("Outline Width (px)", &g_cfg.cham_outline_px, 1, 4);
			ImGui::SliderInt("Rim Light (%)", &g_cfg.cham_rim, 0, 100);

			ImGui::NextColumn();
			ImGui::SeparatorText("Radar");
			FlagCheckbox("Enable Radar", &g_cfg.radar_on);
			FlagCheckbox("Show World Items on Radar", &g_cfg.radar_world);
			ImGui::SliderInt("Radar Range (m)", &g_cfg.radar_range, 25, 500);

			ImGui::SeparatorText("Map Pins");
			FlagCheckbox("Enable Map Pins", &g_cfg.mp_on);
			FlagCheckbox("Minimap Pins", &g_cfg.mp_mini);
			FlagCheckbox("Full Map Pins", &g_cfg.mp_full);
			FlagCheckbox("Show Vehicles on Map", &g_cfg.mp_cars);
			FlagCheckbox("Show Names on Map", &g_cfg.mp_names);
			ImGui::SliderInt("Pin Size", &g_cfg.mp_size, 3, 12);
			ImGui::Columns(1);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Colors")) {
			ImGui::Columns(2, "color_cols", true);
			ImGui::SeparatorText("Factions & Status");
			ColorSlotEdit("Clan", BR_COL_CLAN);
			ColorSlotEdit("Police Coworker", BR_COL_POLICE_COWORKER);
			ColorSlotEdit("Police", BR_COL_COP);
			ColorSlotEdit("Robber", BR_COL_ROBBER);
			ColorSlotEdit("Civilian", BR_COL_CIVILIAN);
			ColorSlotEdit("Citizen", BR_COL_CITIZEN);
			ColorSlotEdit("Marker", BR_COL_MARKER);
			ColorSlotEdit("Downed", BR_COL_DOWNED);
			ColorSlotEdit("Friend", BR_COL_FRIEND);

			ImGui::NextColumn();
			ImGui::SeparatorText("Skeleton, Labels & Aim");
			ColorSlotEdit("Chams Visible", BR_COL_CHAM_VISIBLE);
			ColorSlotEdit("Chams Hidden", BR_COL_CHAM_HIDDEN);
			ColorSlotEdit("Chams Outline", BR_COL_CHAM_OUTLINE);
			ColorSlotEdit("Skeleton Visible", BR_COL_SKELETON_VISIBLE);
			ColorSlotEdit("Skeleton Hidden", BR_COL_SKELETON_HIDDEN);
			ColorSlotEdit("Head Dot", BR_COL_HEAD);
			ColorSlotEdit("Name Visible", BR_COL_NAME);
			ColorSlotEdit("Name Hidden", BR_COL_NAME_HIDDEN);
			ColorSlotEdit("Weapon Visible", BR_COL_WEAPON);
			ColorSlotEdit("Weapon Hidden", BR_COL_WEAPON_HIDDEN);
			ColorSlotEdit("Distance Visible", BR_COL_DISTANCE);
			ColorSlotEdit("Distance Hidden", BR_COL_DISTANCE_HIDDEN);
			ColorSlotEdit("Aim Circle", BR_COL_AIM_CIRCLE);
			ColorSlotEdit("Aim Target", BR_COL_AIM_TARGET);
			ColorSlotEdit("Silent Circle", BR_COL_SILENT_CIRCLE);
			ColorSlotEdit("Snapline", BR_COL_SNAPLINE);
			ImGui::Columns(1);
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
}

void DrawLootTab() {
	static const char* kLootCat[] = { "Weapons", "Equipment", "Ammunition", "Objects", "Cargo", "Money tables", "Loot bags" };
	static const char* kKeyMode[] = { "Hold", "Toggle" };

	if (ImGui::BeginTabBar("LootSubTabs")) {
		if (ImGui::BeginTabItem("Markers & Rarities")) {
			ImGui::Columns(2, "loot_mk_cols", true);
			FlagCheckbox("Show Loot", &g_cfg.show_loot);
			FlagCheckbox("Show Loot Nodes", &g_cfg.show_loot_nodes);
			FlagCheckbox("Show Icons", &g_cfg.loot_icons);
			ImGui::SliderInt("Icon Size (px)", &g_cfg.loot_icon_px, 12, 64);
			ImGui::SliderInt("Max Distance (m)##loot", &g_cfg.loot_distance, 25, 1000);

			ImGui::SeparatorText("Rarities");
			FlagCheckbox("No Rarity", &g_cfg.loot_tier_none);
			FlagCheckbox("Common", &g_cfg.loot_tier_common);
			FlagCheckbox("Uncommon", &g_cfg.loot_tier_uncommon);
			FlagCheckbox("Rare", &g_cfg.loot_tier_rare);
			FlagCheckbox("Epic", &g_cfg.loot_tier_epic);
			FlagCheckbox("Legendary", &g_cfg.loot_tier_legendary);
			FlagCheckbox("Exotic", &g_cfg.loot_tier_exotic);

			ImGui::NextColumn();
			ImGui::SeparatorText("Label Grouping");
			FlagCheckbox("Enable Grouping", &g_cfg.lg_on);
			ImGui::SliderInt("Group Radius (m)", &g_cfg.lg_radius, 1, 25);
			ImGui::SliderInt("Min Distance (m)", &g_cfg.lg_min_m, 0, 100);
			FlagCheckbox("Group Loot", &g_cfg.lg_loot);
			FlagCheckbox("Group Trash Bins", &g_cfg.lg_trash);
			FlagCheckbox("Group Fuse Boxes", &g_cfg.lg_fuse);
			FlagCheckbox("Group Cameras", &g_cfg.lg_cameras);
			FlagCheckbox("Group Hide Spots", &g_cfg.lg_hide);
			FlagCheckbox("Group Vehicles", &g_cfg.lg_vehicles);
			FlagCheckbox("Group Houses", &g_cfg.lg_houses);
			ImGui::Columns(1);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Categories")) {
			ImGui::Combo("Category##lc", &g_ui_loot_cat, kLootCat, IM_ARRAYSIZE(kLootCat));
			g_ui_loot_cat = ImClamp(g_ui_loot_cat, 0, RR_LC_COUNT - 1);
			br_loot_cat lc = config_loot_cat(&g_cfg, g_ui_loot_cat);
			FlagCheckbox("Enabled##lc", lc.on);
			ImGui::SliderInt("Max Distance (m)##lc_dist", lc.dist, 10, 1000);
			ColorSlotEdit("Color##lc", lc.color);
			ImGui::SeparatorText("Parts");
			FlagCheckbox("Icon##lc", lc.icon);
			FlagCheckbox("Name##lc", lc.name);
			FlagCheckbox("Price##lc", lc.price);
			FlagCheckbox("Rarity##lc", lc.rarity);
			FlagCheckbox("Distance##lc", lc.distance);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Combat Mode")) {
			FlagCheckbox("Enable Combat Mode", &g_cfg.cb_on);
			KeybindControl("Combat Key", &g_cfg.cb_key, true);
			ImGui::Combo("Key Mode##cb", &g_cfg.cb_key_mode, kKeyMode, IM_ARRAYSIZE(kKeyMode));
			ImGui::SeparatorText("Hide When Active");
			ImGui::Columns(2, "cb_hide_cols", true);
			FlagCheckbox("Ammunition", &g_cfg.cb_hide_ammo);
			FlagCheckbox("Weapons", &g_cfg.cb_hide_weapons);
			FlagCheckbox("Objects", &g_cfg.cb_hide_objects);
			FlagCheckbox("Equipment", &g_cfg.cb_hide_equipment);
			FlagCheckbox("Cargo", &g_cfg.cb_hide_cargo);
			FlagCheckbox("Money Tables", &g_cfg.cb_hide_money);
			FlagCheckbox("Loot Bags", &g_cfg.cb_hide_bags);
			FlagCheckbox("Vehicles##cb", &g_cfg.cb_hide_vehicles);
			ImGui::NextColumn();
			FlagCheckbox("Houses", &g_cfg.cb_hide_houses);
			FlagCheckbox("Cameras", &g_cfg.cb_hide_cameras);
			FlagCheckbox("Trash Bins", &g_cfg.cb_hide_trash);
			FlagCheckbox("Fuse Boxes", &g_cfg.cb_hide_fuse);
			FlagCheckbox("Hide Spots", &g_cfg.cb_hide_hide);
			FlagCheckbox("Sale Tables", &g_cfg.cb_hide_buyers);
			FlagCheckbox("FOV Circles", &g_cfg.cb_hide_fov);
			FlagCheckbox("Radar", &g_cfg.cb_hide_radar);
			ImGui::Columns(1);
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
}

void DrawWorldTab() {
	static const char* kWorldKinds[] = {
		"Security cameras", "Hide spots", "Trash bins", "Fuse boxes", "Vehicles", "Player houses", "Sale tables"
	};

	if (ImGui::BeginTabBar("WorldSubTabs")) {
		if (ImGui::BeginTabItem("World Objects")) {
			ImGui::Columns(2, "world_cols", true);
			ImGui::SeparatorText("Toggles");
			FlagCheckbox("Security Cameras", &g_cfg.show_cameras);
			FlagCheckbox("Hide Spots", &g_cfg.show_hide_objects);
			FlagCheckbox("Trash Bins", &g_cfg.show_trash_bins);
			FlagCheckbox("Fuse Boxes", &g_cfg.show_fuse_boxes);
			FlagCheckbox("Containers", &g_cfg.show_containers);
			FlagCheckbox("Doors", &g_cfg.show_doors);
			FlagCheckbox("Vehicle Loot", &g_cfg.show_vehicle_loot);
			FlagCheckbox("Vehicle Markers", &g_cfg.show_vehicle_markers);
			FlagCheckbox("Vehicle Occupants", &g_cfg.show_vehicle_occupants);
			FlagCheckbox("Player Houses / Plots", &g_cfg.show_plots);
			FlagCheckbox("Sale Tables / Buyers", &g_cfg.show_buyers);

			ImGui::NextColumn();
			ImGui::SeparatorText("Object Detail Config");
			ImGui::Combo("Object Kind##wo", &g_ui_world_obj, kWorldKinds, IM_ARRAYSIZE(kWorldKinds));
			g_ui_world_obj = ImClamp(g_ui_world_obj, 0, RR_WO_COUNT - 1);
			br_world_obj wo = config_world_obj(&g_cfg, g_ui_world_obj);
			FlagCheckbox("Enabled##wo", wo.on);
			ImGui::SliderInt("Max Distance (m)##wo", wo.dist, 10, 1000);
			ColorSlotEdit("Color##wo", wo.color);
			FlagCheckbox("Icon##wo", wo.icon);
			FlagCheckbox("Name##wo", wo.name);
			FlagCheckbox("Distance##wo", wo.distance);
			if (g_ui_world_obj != RR_WO_HOUSE)
				FlagCheckbox("State##wo", wo.state);
			ImGui::Columns(1);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Vehicles & House Analyzer")) {
			br_world_obj wveh = config_world_obj(&g_cfg, RR_WO_VEH);
			ImGui::Columns(2, "veh_house_cols", true);
			ImGui::SeparatorText("Vehicle Details");
			FlagCheckbox("Vehicle Markers", &g_cfg.show_vehicle_markers);
			FlagCheckbox("Vehicle Occupants", &g_cfg.show_vehicle_occupants);
			ImGui::SliderInt("Vehicle Max Dist (m)", wveh.dist, 10, 1000);
			ColorSlotEdit("Vehicle Color", wveh.color);
			FlagCheckbox("Veh Icon", wveh.icon);
			FlagCheckbox("Veh Name", wveh.name);
			FlagCheckbox("Veh Type", &g_cfg.wo_veh_p_type);
			FlagCheckbox("Veh Owner Role", &g_cfg.wo_veh_p_owner);
			FlagCheckbox("Veh Driver", &g_cfg.wo_veh_p_driver);
			FlagCheckbox("Veh Status", wveh.state);
			FlagCheckbox("Veh Speed", &g_cfg.wo_veh_p_speed);
			FlagCheckbox("Veh Engine", &g_cfg.wo_veh_p_engine);
			FlagCheckbox("Veh Distance", wveh.distance);
			FlagCheckbox("Distance Fade", &g_cfg.veh_fade_on);
			ImGui::SliderInt("Fade Start (m)", &g_cfg.veh_fade_start, 10, RR_REPL_VEHICLE_STOP_M);
			ImGui::SliderInt("Fade End (m)", &g_cfg.veh_fade_end, 10, RR_REPL_VEHICLE_STOP_M);

			ImGui::NextColumn();
			ImGui::SeparatorText("House Analyzer");
			FlagCheckbox("Enable House Analyzer", &g_cfg.hv_on);
			FlagCheckbox("House Value Marker", &g_cfg.hv_marker);
			ImGui::SliderInt("Range (m)##hv", &g_cfg.hv_range, 25, 1000);
			ImGui::SliderInt("FOV Filter (px, 0=off)##hv", &g_cfg.hv_fov_px, 0, 600);
			ImGui::SliderInt("Min Value ($k)##hv", &g_cfg.hv_min_value, 0, 1000);
			FlagCheckbox("Owner", &g_cfg.hv_mk_owner);
			FlagCheckbox("Total Value", &g_cfg.hv_mk_value);
			FlagCheckbox("Cash", &g_cfg.hv_mk_cash);
			FlagCheckbox("Cargo", &g_cfg.hv_mk_cargo);
			FlagCheckbox("Defense", &g_cfg.hv_mk_defense);
			FlagCheckbox("Storage", &g_cfg.hv_mk_storage);
			FlagCheckbox("Raided", &g_cfg.hv_mk_raid);
			FlagCheckbox("Decoders", &g_cfg.hv_mk_decoders);
			FlagCheckbox("Containers", &g_cfg.hv_mk_containers);
			FlagCheckbox("Table Cargo", &g_cfg.hv_mk_table_cargo);
			FlagCheckbox("Rack Cargo", &g_cfg.hv_mk_rack_cargo);
			ImGui::Columns(1);
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
}

void DrawPlayerMiscTab() {
	ImGui::Columns(2, "player_misc_cols", true);
	ImGui::SeparatorText("Spinbot");
	FlagCheckbox("Enable Spinbot", &g_cfg.sp_on);
	KeybindControl("Spinbot Key", &g_cfg.sp_key, false);
	FlagCheckbox("Local Only / Self", &g_cfg.sp_self);
	ImGui::SliderInt("Spin Speed", &g_cfg.sp_speed, 30, 3600);
	ImGui::SliderInt("Pitch", &g_cfg.sp_pitch, -89, 89);

	ImGui::SeparatorText("Omni-Sprint");
	FlagCheckbox("Enable Omni-Sprint", &g_cfg.os_on);
	ImGui::SliderInt("Max Turn (deg)", &g_cfg.os_turn, 20, 85);

	ImGui::SeparatorText("Freecam");
	FlagCheckbox("Enable Freecam", &g_cfg.fc_on);
	KeybindControl("Freecam Key", &g_cfg.fc_key, false);
	ImGui::SliderInt("Freecam Speed", &g_cfg.fc_speed, 2, 40);

	ImGui::SeparatorText("Unlock");
	FlagCheckbox("Unlock All / Features", &g_cfg.ul_on);
	FlagCheckbox("Follow Unlock", &g_cfg.ul_follow);

	ImGui::NextColumn();
	ImGui::SeparatorText("Player List HUD");
	FlagCheckbox("Enable Player List", &g_cfg.pl_on);
	FlagCheckbox("Show Role##pl", &g_cfg.pl_role);
	FlagCheckbox("Show Status##pl", &g_cfg.pl_status);
	FlagCheckbox("Show Distance##pl", &g_cfg.pl_dist);
	FlagCheckbox("Show Weapon##pl", &g_cfg.pl_weapon);
	FlagCheckbox("Show Clan##pl", &g_cfg.pl_clan);
	FlagCheckbox("Show Team##pl", &g_cfg.pl_team);
	ImGui::SliderInt("Max Rows##pl", &g_cfg.pl_max, 5, 64);
	ImGui::SliderInt("Max Distance (m, 0=any)##pl", &g_cfg.pl_max_dist, 0, 600);
	ImGui::SliderInt("Pos X (%)##pl", &g_cfg.pl_x, 0, 100);
	ImGui::SliderInt("Pos Y (%)##pl", &g_cfg.pl_y, 0, 100);
	ImGui::SliderInt("Opacity (%)##pl", &g_cfg.pl_opacity, 20, 100);
	ImGui::Columns(1);
}

void DrawSkinsTab() {
	static const char* kSkinCats[] = { "Male Body", "Female Body", "Backpack", "Mask", "Keychain" };
	static const char* kDefaultLabel = "Default";

	ImGui::Columns(2, "skins_cols", true);
	ImGui::SeparatorText("Character Skins");
	FlagCheckbox("Enable Character Skins", &g_cfg.sk_on);
	for (int c = 0; c < RR_SK_CATS; ++c) {
		int cnt = (std::max)(0, (std::min)(g_cfg.sk_count[c], RR_SK_MAX_ITEMS));
		int* slot = config_skin_category_slot(&g_cfg, c);
		if (!slot)
			continue;
		if (cnt <= 0) {
			ImGui::Text("%s: (loads in match)", kSkinCats[c]);
		} else {
			std::vector<const char*> items(cnt + 1);
			items[0] = kDefaultLabel;
			for (int i = 0; i < cnt; ++i)
				items[i + 1] = g_cfg.sk_names[c][i][0] ? g_cfg.sk_names[c][i] : kDefaultLabel;
			*slot = ImClamp(*slot, 0, cnt);
			ImGui::Combo(kSkinCats[c], slot, items.data(), (int)items.size());
		}
	}

	ImGui::Spacing();
	ImGui::SeparatorText("Weapon Skins");
	FlagCheckbox("Enable Weapon Skins", &g_cfg.sk_weapon_on);
	int wcnt = (std::max)(0, (std::min)(g_cfg.sk_wbase_count, RR_SK_MAX_BASES));
	if (wcnt <= 0) {
		ImGui::TextUnformatted("Weapon bases: (loads in match)");
	} else {
		std::vector<const char*> bases(wcnt);
		for (int i = 0; i < wcnt; ++i)
			bases[i] = g_cfg.sk_wbase_names[i][0] ? g_cfg.sk_wbase_names[i] : kDefaultLabel;
		g_cfg.sk_cur_base = ImClamp(g_cfg.sk_cur_base, 0, wcnt - 1);
		ImGui::Combo("Weapon Base", &g_cfg.sk_cur_base, bases.data(), wcnt);

		int scnt = (std::max)(0, (std::min)(g_cfg.sk_wskin_count[g_cfg.sk_cur_base], RR_SK_MAX_BASE_SKINS));
		int* wslot = config_skin_weapon_slot(&g_cfg, g_cfg.sk_cur_base);
		if (scnt <= 0 || !wslot) {
			ImGui::TextUnformatted("No skins for selected weapon");
		} else {
			std::vector<const char*> skins(scnt + 1);
			skins[0] = kDefaultLabel;
			for (int i = 0; i < scnt; ++i)
				skins[i + 1] = g_cfg.sk_wskin_names[g_cfg.sk_cur_base][i][0] ? g_cfg.sk_wskin_names[g_cfg.sk_cur_base][i] : kDefaultLabel;
			*wslot = ImClamp(*wslot, 0, scnt);
			ImGui::Combo("Weapon Skin", wslot, skins.data(), (int)skins.size());
		}
	}

	ImGui::NextColumn();
	ImGui::SeparatorText("Vehicle Skins");
	FlagCheckbox("Enable Vehicle Skins", &g_cfg.sv_on);
	int ccnt = (std::max)(0, (std::min)(g_cfg.sv_car_count, RR_SV_MAX_CARS));
	if (ccnt <= 0) {
		ImGui::TextUnformatted("Cars: (loads in match)");
	} else {
		std::vector<const char*> carModels(ccnt);
		std::vector<const char*> carSkins(ccnt + 1);
		carSkins[0] = kDefaultLabel;
		for (int i = 0; i < ccnt; ++i) {
			carModels[i] = g_cfg.sv_car_names[i][0] ? g_cfg.sv_car_names[i] : kDefaultLabel;
			carSkins[i + 1] = carModels[i];
		}
		g_ui_car_base = ImClamp(g_ui_car_base, 0, ccnt - 1);
		ImGui::Combo("Car Model", &g_ui_car_base, carModels.data(), ccnt);
		if (int* cslot = config_vskin_car_slot(&g_cfg, g_ui_car_base)) {
			*cslot = ImClamp(*cslot, 0, ccnt);
			ImGui::Combo("Car Override", cslot, carSkins.data(), (int)carSkins.size());
		}
	}

	int hcnt = (std::max)(0, (std::min)(g_cfg.sv_heli_count, RR_SV_MAX_HELIS));
	if (hcnt <= 0) {
		ImGui::TextUnformatted("Helicopters: (loads in match)");
	} else {
		std::vector<const char*> heliModels(hcnt);
		std::vector<const char*> heliSkins(hcnt + 1);
		heliSkins[0] = kDefaultLabel;
		for (int i = 0; i < hcnt; ++i) {
			heliModels[i] = g_cfg.sv_heli_names[i][0] ? g_cfg.sv_heli_names[i] : kDefaultLabel;
			heliSkins[i + 1] = heliModels[i];
		}
		g_ui_heli_base = ImClamp(g_ui_heli_base, 0, hcnt - 1);
		ImGui::Combo("Heli Model", &g_ui_heli_base, heliModels.data(), hcnt);
		if (int* hslot = config_vskin_heli_slot(&g_cfg, g_ui_heli_base)) {
			*hslot = ImClamp(*hslot, 0, hcnt);
			ImGui::Combo("Heli Override", hslot, heliSkins.data(), (int)heliSkins.size());
		}
	}
	ImGui::Columns(1);
}

void DrawFriendsTab() {
	KeybindControl("Quick Add Friend Key", &g_cfg.fr_key, true);
	ImGui::Separator();

	ImGui::Columns(2, "friends_cols", true);
	ImGui::SeparatorText("Nearby Players");
	int nb = (std::min)(g_cfg.nearby_n, BR_NEAR_MAX);
	if (nb <= 0) {
		ImGui::TextUnformatted("No nearby players");
	} else {
		for (int i = 0; i < nb; ++i) {
			ImGui::PushID(i);
			const br_nearby_entry& p = g_cfg.nearby[i];
			const char* nm = p.has_name && p.name[0] ? p.name : "Unknown";
			ImGui::Text("%s (%dm) [%s]", nm, p.dist_m, p.role[0] ? p.role : "-");
			if (!p.is_friend && p.public_id > 0) {
				ImGui::SameLine();
				if (ImGui::SmallButton("+ Add")) {
					rr_friends_add(p.public_id, p.has_name ? p.name : "");
					g_cfg.nearby[i].is_friend = 1;
				}
			}
			ImGui::PopID();
		}
	}

	ImGui::NextColumn();
	ImGui::SeparatorText("Saved Friends");
	int fcnt = rr_friends_count();
	if (fcnt <= 0) {
		ImGui::TextUnformatted("No friends saved");
	} else {
		for (int i = 0; i < fcnt; ++i) {
			rr_friend fr{};
			if (!rr_friends_get(i, &fr))
				break;
			ImGui::PushID((int)(fr.id & 0x7FFFFFFF));
			ImGui::Text("%s (%lld)", fr.label[0] ? fr.label : "(no label)", fr.id);
			ImGui::SameLine();
			if (ImGui::SmallButton("Rename")) {
				g_edit_friend_id = fr.id;
				snprintf(g_edit_friend_label, sizeof(g_edit_friend_label), "%s", fr.label);
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("Remove")) {
				rr_friends_remove(fr.id);
				if (g_edit_friend_id == fr.id)
					g_edit_friend_id = 0;
			}
			ImGui::PopID();
		}
	}
	if (g_edit_friend_id != 0) {
		ImGui::Separator();
		ImGui::Text("Editing label for %lld:", g_edit_friend_id);
		ImGui::InputText("##fr_lbl", g_edit_friend_label, sizeof(g_edit_friend_label));
		ImGui::SameLine();
		if (ImGui::Button("Apply")) {
			rr_friends_set_label(g_edit_friend_id, g_edit_friend_label);
			g_edit_friend_id = 0;
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel"))
			g_edit_friend_id = 0;
	}
	ImGui::Columns(1);
}

void DrawConfigsSettingsTab() {
	static const char* kWmPos[] = { "Bottom (under shipments)", "Top (above compass)" };
	if (!g_cfg_seeded) {
		g_cfg_seeded = true;
		RefreshConfigList();
	}

	ImGui::Columns(2, "cfg_settings_cols", true);
	ImGui::SeparatorText("Local Configs");
	ImGui::InputText("New Name", g_new_cfg_name, sizeof(g_new_cfg_name));
	ImGui::SameLine();
	if (ImGui::Button("Create") && g_new_cfg_name[0]) {
		std::string target = g_new_cfg_name;
		if (config_save_named(target.c_str(), 0)) {
			g_loaded_cfg_name = target;
			g_new_cfg_name[0] = 0;
			RefreshConfigList(target.c_str());
			snprintf(g_cfg_status, sizeof(g_cfg_status), "Config created");
		} else {
			snprintf(g_cfg_status, sizeof(g_cfg_status), "%s", g_cfg_error);
		}
	}

	ImGui::BeginChild("cfg_list", ImVec2(0, 180.0f), true);
	for (int i = 0; i < (int)g_cfg_items.size(); ++i) {
		bool sel = (g_selected_cfg == i);
		char line[160];
		snprintf(line, sizeof(line), "%s (%s)%s",
			g_cfg_items[i].name,
			g_cfg_items[i].date[0] ? g_cfg_items[i].date : "-",
			(!g_loaded_cfg_name.empty() && _stricmp(g_cfg_items[i].name, g_loaded_cfg_name.c_str()) == 0) ? " [Loaded]" : "");
		if (ImGui::Selectable(line, sel))
			g_selected_cfg = i;
	}
	ImGui::EndChild();

	if (ImGui::Button("Load") && g_selected_cfg >= 0 && g_selected_cfg < (int)g_cfg_items.size()) {
		std::string target = g_cfg_items[g_selected_cfg].name;
		if (config_load_named(target.c_str())) {
			g_loaded_cfg_name = target;
			RefreshConfigList(target.c_str());
			snprintf(g_cfg_status, sizeof(g_cfg_status), "Config loaded");
		} else {
			snprintf(g_cfg_status, sizeof(g_cfg_status), "%s", g_cfg_error);
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("Save") && g_selected_cfg >= 0 && g_selected_cfg < (int)g_cfg_items.size()) {
		std::string target = g_cfg_items[g_selected_cfg].name;
		if (config_save_named(target.c_str(), g_cfg_items[g_selected_cfg].icon)) {
			g_loaded_cfg_name = target;
			RefreshConfigList(target.c_str());
			snprintf(g_cfg_status, sizeof(g_cfg_status), "Config saved");
		} else {
			snprintf(g_cfg_status, sizeof(g_cfg_status), "%s", g_cfg_error);
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("Delete") && g_selected_cfg >= 0 && g_selected_cfg < (int)g_cfg_items.size()) {
		std::string target = g_cfg_items[g_selected_cfg].name;
		if (config_delete_named(target.c_str())) {
			if (!g_loaded_cfg_name.empty() && _stricmp(g_loaded_cfg_name.c_str(), target.c_str()) == 0)
				g_loaded_cfg_name.clear();
			RefreshConfigList();
			snprintf(g_cfg_status, sizeof(g_cfg_status), "Config deleted");
		} else {
			snprintf(g_cfg_status, sizeof(g_cfg_status), "%s", g_cfg_error);
		}
	}
	ImGui::SameLine();
	if (ImGui::Button("Refresh"))
		RefreshConfigList();

	if (g_cfg_status[0])
		ImGui::TextUnformatted(g_cfg_status);

	ImGui::NextColumn();
	ImGui::SeparatorText("Settings");
	KeybindControl("Menu Key", &g_cfg.menu_key, false);
	FlagCheckbox("Streamproof (Exclude from capture)", &g_cfg.streamproof);
	ImGui::Combo("Watermark Position", &g_cfg.wm_top, kWmPos, IM_ARRAYSIZE(kWmPos));
	ImGui::Spacing();
	if (ImGui::Button("Unload / Exit", ImVec2(140.0f, 0.0f)))
		br_request_exit();
	ImGui::Columns(1);
}

bool create_render_target() {
	ID3D11Texture2D* back = nullptr;
	if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)))
		return false;

	HRESULT hr = g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
	back->Release();
	return SUCCEEDED(hr);
}

bool create_device() {
	D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &g_dev, nullptr, &g_ctx);
	if (FAILED(hr))
		return false;

	IDXGIDevice* dxdev = nullptr;
	IDXGIAdapter* adapter = nullptr;
	IDXGIFactory2* factory = nullptr;
	if (FAILED(g_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxdev)))
		return false;

	dxdev->GetAdapter(&adapter);
	adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory);

	DXGI_SWAP_CHAIN_DESC1 sd = {};
	sd.Width = (UINT)g_win_w;
	sd.Height = (UINT)g_win_h;
	sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	sd.SampleDesc.Count = 1;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	sd.BufferCount = 2;
	sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
	sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
	sd.Scaling = DXGI_SCALING_STRETCH;

	hr = factory->CreateSwapChainForComposition(g_dev, &sd, nullptr, &g_swap);
	factory->Release();
	adapter->Release();
	if (FAILED(hr)) {
		dxdev->Release();
		return false;
	}

	hr = DCompositionCreateDevice(dxdev, __uuidof(IDCompositionDevice), (void**)&g_dcomp);
	dxdev->Release();
	if (FAILED(hr))
		return false;

	if (FAILED(g_dcomp->CreateTargetForHwnd(g_menu_hwnd, TRUE, &g_dtarget)))
		return false;

	if (FAILED(g_dcomp->CreateVisual(&g_dvisual)))
		return false;

	g_dvisual->SetContent(g_swap);
	g_dtarget->SetRoot(g_dvisual);
	g_dcomp->Commit();
	return create_render_target();
}

void destroy_device() {
	if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
	if (g_dvisual) { g_dvisual->Release(); g_dvisual = nullptr; }
	if (g_dtarget) { g_dtarget->Release(); g_dtarget = nullptr; }
	if (g_dcomp) { g_dcomp->Release(); g_dcomp = nullptr; }
	if (g_swap) { g_swap->Release(); g_swap = nullptr; }
	if (g_ctx) { g_ctx->Release(); g_ctx = nullptr; }
	if (g_dev) { g_dev->Release(); g_dev = nullptr; }
}

LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
	if (g_imgui_ready && ImGui_ImplWin32_WndProcHandler(h, m, w, l))
		return 1;

	switch (m) {
	case WM_CLOSE:
		br_set_menu_visible(0);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	case WM_ERASEBKGND:
		return 1;
	}

	return DefWindowProcW(h, m, w, l);
}

void set_click_through(bool on) {
	if (!g_menu_hwnd)
		return;

	LONG have = GetWindowLongW(g_menu_hwnd, GWL_EXSTYLE);
	LONG want = on
		? (LONG)(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)
		: (LONG)(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
	if (have != want) {
		SetWindowLongW(g_menu_hwnd, GWL_EXSTYLE, want);
		SetWindowPos(g_menu_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
	}
}

void render_frame() {
	PollActiveBind();

	ImGui_ImplDX11_NewFrame();
	ImGui_ImplWin32_NewFrame();
	{
		ImGuiIO& io = ImGui::GetIO();
		if (!(io.DeltaTime > 0.f) || io.DeltaTime > 1.f / 30.f)
			io.DeltaTime = 1.f / 30.f;
	}

	ImGui::NewFrame();

	bool open = InterlockedCompareExchange(&g_visible, 0, 0) != 0;
	if (open) {
		ImGui::SetNextWindowSize(ImVec2(760.0f, 560.0f), ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowPos(ImVec2(((float)g_win_w - 760.0f) * 0.5f, ((float)g_win_h - 560.0f) * 0.5f), ImGuiCond_FirstUseEver);

		if (ImGui::Begin("RobRun External", &open, ImGuiWindowFlags_NoCollapse)) {
			if (ImGui::BeginTabBar("MainTabs")) {
				if (ImGui::BeginTabItem("Combat")) {
					DrawCombatTab();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Players")) {
					DrawPlayersTab();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Loot")) {
					DrawLootTab();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("World")) {
					DrawWorldTab();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Player & Misc")) {
					DrawPlayerMiscTab();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Skins")) {
					DrawSkinsTab();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Friends")) {
					DrawFriendsTab();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Configs & Settings")) {
					DrawConfigsSettingsTab();
					ImGui::EndTabItem();
				}
				ImGui::EndTabBar();
			}
		}
		ImGui::End();

		if (!open) {
			g_active_bind = nullptr;
			g_cfg.menu_open = 0;
			InterlockedExchange(&g_visible, 0);
		}
	}

	g_cfg.menu_typing = (g_active_bind != nullptr || ImGui::GetIO().WantTextInput) ? 1 : 0;

	ImGui::Render();

	const float clear[4] = { 0.f, 0.f, 0.f, 0.f };
	g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
	g_ctx->ClearRenderTargetView(g_rtv, clear);
	ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
	g_swap->Present(1, 0);
}

DWORD WINAPI menu_thread(LPVOID) {
	LoadLibraryW(L"ole32.dll");
	LoadLibraryW(L"user32.dll");
	LoadLibraryW(L"d3d11.dll");
	LoadLibraryW(L"dcomp.dll");

	HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	if (FAILED(com))
		return 1;

	g_win_w = GetSystemMetrics(SM_CXSCREEN);
	g_win_h = GetSystemMetrics(SM_CYSCREEN);
	if (g_win_w < 800)
		g_win_w = 1920;
	if (g_win_h < 600)
		g_win_h = 1080;

	const std::wstring menu_cls = L"RobRunMenuWindow";
	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.style = CS_CLASSDC;
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = menu_cls.c_str();
	wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
	RegisterClassExW(&wc);

	g_menu_hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
		menu_cls.c_str(), L"RobRun", WS_POPUP,
		0, 0, g_win_w, g_win_h,
		nullptr, nullptr, wc.hInstance, nullptr);
	if (!g_menu_hwnd) {
		UnregisterClassW(menu_cls.c_str(), wc.hInstance);
		CoUninitialize();
		return 1;
	}

	if (!create_device()) {
		destroy_device();
		DestroyWindow(g_menu_hwnd);
		g_menu_hwnd = nullptr;
		UnregisterClassW(menu_cls.c_str(), wc.hInstance);
		CoUninitialize();
		return 1;
	}

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.LogFilename = nullptr;
	io.Fonts->AddFontDefault();
	ImGui::StyleColorsDark();
	ImGui_ImplWin32_Init(g_menu_hwnd);
	ImGui_ImplDX11_Init(g_dev, g_ctx);
	g_imgui_ready = true;

	MSG msg = {};
	int affinity_applied = -1;
	bool was_want_open = false;
	while (msg.message != WM_QUIT && !g_menu_quit) {
		if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
			continue;
		}

		if (g_cfg.streamproof != affinity_applied) {
			affinity_applied = g_cfg.streamproof;
			(void)SetWindowDisplayAffinity(g_menu_hwnd, affinity_applied ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
		}

		const bool want_open = InterlockedCompareExchange(&g_visible, 0, 0) != 0;
		if (want_open && !was_want_open) {
			set_click_through(false);
			g_prev_fg = GetForegroundWindow();
			SetWindowPos(g_menu_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
			SetForegroundWindow(g_menu_hwnd);
		} else if (!want_open && was_want_open) {
			g_active_bind = nullptr;
			g_cfg.menu_typing = 0;
			set_click_through(true);
			if (g_prev_fg && IsWindow(g_prev_fg))
				SetForegroundWindow(g_prev_fg);
			g_prev_fg = nullptr;
		}
		was_want_open = want_open;

		if (!want_open) {
			if (IsWindowVisible(g_menu_hwnd)) {
				ImGuiIO& curIo = ImGui::GetIO();
				curIo.ClearInputKeys();
				curIo.ClearInputCharacters();
				curIo.AddMouseButtonEvent(0, false);
				curIo.AddMouseButtonEvent(1, false);
				curIo.AddMouseButtonEvent(2, false);
				curIo.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
				const float clear[4] = { 0.f, 0.f, 0.f, 0.f };
				g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
				g_ctx->ClearRenderTargetView(g_rtv, clear);
				g_swap->Present(0, 0);
				ShowWindow(g_menu_hwnd, SW_HIDE);
			}
			MsgWaitForMultipleObjectsEx(0, nullptr, 80, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
			continue;
		}

		if (want_open && !IsWindowVisible(g_menu_hwnd)) {
			set_click_through(false);
			g_prev_fg = GetForegroundWindow();
			SetWindowPos(g_menu_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
			SetForegroundWindow(g_menu_hwnd);
		}

		render_frame();
	}

	g_imgui_ready = false;
	ImGui_ImplDX11_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();
	destroy_device();
	DestroyWindow(g_menu_hwnd);
	g_menu_hwnd = nullptr;
	UnregisterClassW(menu_cls.c_str(), wc.hInstance);
	CoUninitialize();
	return 0;
}

} // namespace

int br_start_menu() {
	if (g_thread)
		return 0;

	g_menu_quit = 0;
	g_thread = CreateThread(nullptr, 0, menu_thread, nullptr, 0, &g_thread_id);
	return g_thread ? 0 : 1;
}

void br_stop_menu() {
	if (!g_thread)
		return;

	g_menu_quit = 1;
	if (g_menu_hwnd)
		PostMessageW(g_menu_hwnd, WM_NULL, 0, 0);

	WaitForSingleObject(g_thread, 3000);
	CloseHandle(g_thread);
	g_thread = nullptr;
}

void br_request_toggle() {
	br_set_menu_visible(!InterlockedCompareExchange(&g_visible, 0, 0));
}

void br_set_menu_visible(int visible) {
	config_init();
	g_cfg.menu_open = visible != 0;
	InterlockedExchange(&g_visible, visible != 0);
	if (g_menu_hwnd)
		PostMessageW(g_menu_hwnd, WM_NULL, 0, 0);
}

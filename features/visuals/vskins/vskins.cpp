#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "config/config.hpp"
#include "features/visuals/skins/skins.hpp"
#include "features/visuals/vskins/vskins.hpp"
#include "game/game.hpp"
#include "mem/mem.hpp"
#include "sdk/offsets.hpp"
#include "sdk/sdk-offsets.hpp"
#include "sdk/sdk.hpp"
#include "shared/shared.hpp"

#define VS_TICK_MS           250
#define VS_LISTS_RETRY_MS    2000
#define VS_ID_MAX            48
#define VS_MAX_DICT          192
#define VS_MAX_ENTITIES      2048
#define VS_MAX_PENDING       32
#define VS_MAX_OCCUPIED      256
#define VS_REBUILD_WAIT_MS   1500
#define VS_REBUILD_TRIES     3
#define VS_PENDING_TTL_MS    10000
#define VS_CREATE_TIMEOUT_MS 10000
#define VS_FAMILY_UNKNOWN    255

enum {
	VSK_CAR,
	VSK_HELI,
	VSK_COUNT
};

struct vs_item {
	uint64_t desc;
	uint64_t view;
	uint64_t key;
	uint64_t value_addr;
	uint64_t written;
	uint64_t chassis[3];
	uint64_t trusted;
	uint8_t group;
	uint8_t family;
	char id[VS_ID_MAX];
};

struct vs_dict_entry {
	uint64_t key;
	uint64_t value;
	uint64_t value_addr;
	char id[VS_ID_MAX];
};

struct vs_kind_def {
	uint32_t refs_off;
	uint32_t bsc_off;
	uint32_t group_off;
	uint32_t wem_off;
	uint32_t model_id_off;
	uint32_t model_desc_off;
	uint32_t updater_view_off;
	uint32_t entity_views_off;
	uint32_t chassis_func_off[3];
	uint32_t chassis_closure_off[3];
	int max;
};

struct vs_pending {
	int32_t id;
	DWORD at;
	DWORD seen;
	int tries;
};

struct hs_int {
	uint64_t set;
	uint64_t buckets;
	uint64_t slots;
	int32_t blen;
	int32_t slen;
	int32_t count;
	int32_t last;
	int32_t free_list;
};

struct vs_stats {
	int local_blocked;
	int pending;
	int occupied;
	int failed;
	int unknown;
};

static const vs_kind_def k_vs_kinds[VSK_COUNT] = {
	{ RR_OFF_REFERENCES_CARS, RR_OFF_BSC_CAR_VIEWS, RR_OFF_CAR_DESC_GROUP, RR_OFF_WEM_CARS, RR_OFF_CAR_ID,
		RR_OFF_CAR_DESC, RR_OFF_CAR_SKIN_UPDATER_VIEW, RR_OFF_BEU_CAR_ENTITY_VIEWS,
		{ RR_OFF_CAR_DESC_WHEELS_BASE_FUNC, RR_OFF_CAR_DESC_TRANSMISSION_FUNC, RR_OFF_CAR_DESC_COLLIDERS_FUNC },
		{ RR_OFF_CAR_CLOSURE_WHEELS_BASE, RR_OFF_CAR_CLOSURE_TRANSMISSION, RR_OFF_CAR_CLOSURE_COLLIDERS },
		RR_SV_MAX_CARS },
	{ RR_OFF_REFERENCES_HELICOPTERS, RR_OFF_BSC_HELI_VIEWS, RR_OFF_HELI_DESC_GROUP, RR_OFF_WEM_HELICOPTERS, RR_OFF_HELI_ID,
		RR_OFF_HELI_DESC, RR_OFF_HELI_SKIN_UPDATER_VIEW, RR_OFF_BEU_HELI_ENTITY_VIEWS,
		{ RR_OFF_HELI_DESC_CHASSIS_FUNC, RR_OFF_HELI_DESC_ROTORS_FUNC, RR_OFF_HELI_DESC_COLLIDERS_FUNC },
		{ RR_OFF_HELI_CLOSURE_CHASSIS, RR_OFF_HELI_CLOSURE_ROTORS, RR_OFF_HELI_CLOSURE_COLLIDERS },
		RR_SV_MAX_HELIS },
};

static DWORD g_vs_last_tick;
static DWORD g_vs_lists_retry_at;
static uint64_t g_vs_bsc;
static uint64_t g_vs_refs;
static vs_item g_vs_items[VSK_COUNT][RR_SV_MAX_CARS];
static vs_item g_vs_prev[RR_SV_MAX_CARS];
static int g_vs_n[VSK_COUNT];
static int g_vs_lists_ok[VSK_COUNT];
static int g_vs_cur[VSK_COUNT];
static int32_t g_vs_local_vehicle;
static vs_dict_entry g_vs_dict_scratch[VS_MAX_DICT];
static vs_pending g_vs_pending[VS_MAX_PENDING];
static int g_vs_npending;
static uint32_t g_vs_map_sig;
static int32_t g_vs_occupied[VS_MAX_OCCUPIED];
static int g_vs_nocc;
static int g_vs_occ_valid;
static int g_vs_unknown_logged[VSK_COUNT];
static int g_vs_path_logged;
static uint8_t g_vs_entry_buf[VS_MAX_ENTITIES * RR_DICT_ENTRY_STRIDE];

static int is_kind_desc(uint64_t obj, int kind) {
	return kind == VSK_CAR ? u_is(obj, "CarDescription")
		: u_is(obj, "HelicopterDescription");
}

static int is_kind_view(uint64_t obj, int kind) {
	return kind == VSK_CAR ? u_is(obj, "CarViewDescription")
		: u_is(obj, "HelicopterViewDescription");
}

static int is_kind_views(uint64_t obj, int kind) {
	return kind == VSK_CAR ? u_is(obj, "CarViewDescriptions")
		: u_is(obj, "HelicopterViewDescriptions");
}

static int is_kind_model(uint64_t obj, int kind) {
	return kind == VSK_CAR ? u_is(obj, "CarModel")
		: u_is(obj, "HelicopterModel");
}

static int is_kind_updater(uint64_t obj, int kind) {
	return kind == VSK_CAR ? u_is(obj, "CarEntitySkinViewUpdater")
		: u_is(obj, "HelicopterEntitySkinViewUpdater");
}

static void copy_kind_label(int kind, int which, char* out, size_t n) {
	if (which == 0) {
		snprintf(out, n, "%s",
			kind == VSK_CAR ? "CarDescription" : "HelicopterDescription");
	} else if (which == 1) {
		snprintf(out, n, "%s",
			kind == VSK_CAR ? "CarViewDescriptions" : "HelicopterViewDescriptions");
	} else {
		snprintf(out, n, "%s",
			kind == VSK_CAR ? "CarModel" : "HelicopterModel");
	}
}

static int* slot_of(int kind, int i) {
	return kind == VSK_CAR ? config_vskin_car_slot(&g_cfg, i) : config_vskin_heli_slot(&g_cfg, i);
}

static void forget_kind(int kind) {
	memset(g_vs_items[kind], 0, sizeof(g_vs_items[kind]));
	g_vs_n[kind] = 0;
	g_vs_lists_ok[kind] = 0;
	g_vs_cur[kind] = -1;
}

static void forget_all() {
	for (int kind = 0; kind < VSK_COUNT; ++kind)
		forget_kind(kind);

	g_vs_bsc = 0;
	g_vs_refs = 0;
	g_vs_lists_retry_at = 0;
	g_vs_npending = 0;
	g_vs_local_vehicle = 0;
}

static void restore_kind(int kind) {
	for (int i = 0; i < g_vs_n[kind]; ++i) {
		vs_item* it = &g_vs_items[kind][i];
		if (!it->written)
			continue;

		if (rr_u64(it->value_addr) == it->written &&
			rr_u64(it->value_addr - RR_OFF_DICT_ENTRY_VALUE + RR_OFF_DICT_ENTRY_KEY) == it->key)
			rr_write(it->value_addr, &it->view, sizeof(it->view));

		it->written = 0;
	}
}

static int read_dict(uint64_t views, int kind, vs_dict_entry* out, int max) {
	uint64_t dict = rr_u64(views + RR_OFF_VIEWDESC_DICT);
	int n = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, nullptr))
		return 0;

	int m = 0;
	for (int i = 0; i < n && m < max; ++i) {
		uint64_t e = entries + (uint64_t)i * RR_DICT_ENTRY_STRIDE;
		uint64_t key = rr_u64(e + RR_OFF_DICT_ENTRY_KEY);
		if (!PL(key) || !u_is(key, "String"))
			continue;

		uint64_t val = rr_u64(e + RR_OFF_DICT_ENTRY_VALUE);
		if (!is_kind_view(val, kind))
			continue;

		if (u_string(key, out[m].id, VS_ID_MAX) <= 0)
			continue;

		out[m].key = key;
		out[m].value = val;
		out[m].value_addr = e + RR_OFF_DICT_ENTRY_VALUE;
		m++;
	}

	return m;
}

static const vs_item* prev_by_id(int nprev, const char* id) {
	for (int i = 0; i < nprev; ++i) {
		if (!strcmp(g_vs_prev[i].id, id))
			return &g_vs_prev[i];
	}

	return nullptr;
}

static int chassis_known(const vs_item* it) {
	return it->chassis[0] && it->chassis[1] && it->chassis[2];
}

static int same_chassis(const vs_item* a, const vs_item* b) {
	return chassis_known(a) && chassis_known(b) &&
		a->chassis[0] == b->chassis[0] && a->chassis[1] == b->chassis[1] && a->chassis[2] == b->chassis[2];
}

static int same_drivetrain(const vs_item* a, const vs_item* b) {
	return a->chassis[1] && a->chassis[1] == b->chassis[1];
}

static int vs_compatible(const vs_item* base, const vs_item* target) {
	if (base->group != target->group)
		return 0;

	if (same_chassis(base, target))
		return 1;

	return base->trusted && base->trusted == target->desc && same_drivetrain(base, target);
}

static void assign_families(int kind) {
	int unknown = 0;
	for (int i = 0; i < g_vs_n[kind]; ++i) {
		vs_item* it = &g_vs_items[kind][i];
		it->family = VS_FAMILY_UNKNOWN;
		if (!chassis_known(it)) {
			unknown++;
			continue;
		}

		int j = 0;
		for (; j < i; ++j) {
			if (g_vs_items[kind][j].family != VS_FAMILY_UNKNOWN && same_chassis(it, &g_vs_items[kind][j])) {
				it->family = g_vs_items[kind][j].family;
				break;
			}
		}

		if (j == i)
			it->family = (uint8_t)i;
	}

	if (unknown) {
		char lbl[32];
		copy_kind_label(kind, 0, lbl, sizeof(lbl));
	}
}

static int read_items(int kind) {
	const vs_kind_def* k = &k_vs_kinds[kind];
	int nprev = g_vs_n[kind];
	memcpy(g_vs_prev, g_vs_items[kind], sizeof(g_vs_prev));
	g_vs_n[kind] = 0;
	uint64_t views = rr_u64(g_vs_bsc + k->bsc_off);
	if (!is_kind_views(views, kind))
		return 0;

	int nd = read_dict(views, kind, g_vs_dict_scratch, VS_MAX_DICT);
	if (nd <= 0)
		return 0;

	uint64_t en = rr_u64(g_vs_refs + k->refs_off);
	if (!u_is(en, "Enum`1") && !u_is(en, "ReadOnlyEnum`1"))
		return 0;

	uint64_t list = rr_u64(en + RR_OFF_ENUM_ITEMS);
	uint64_t data = 0;
	int n = u_list(list, &data);
	if (n <= 0)
		return 0;

	int count = 0;
	for (int i = 0; i < n; ++i) {
		vs_item* it = &g_vs_items[kind][count];
		uint64_t d = rr_u64(data + (uint64_t)i * 8);
		if (!is_kind_desc(d, kind) || rr_i32(d + RR_OFF_ENUMITEM_INDEX) != i)
			return 0;

		if (count >= k->max) {
			char lbl[32];
			copy_kind_label(kind, 0, lbl, sizeof(lbl));
			break;
		}

		memset(it, 0, sizeof(*it));
		if (u_string(rr_u64(d + RR_OFF_ENUMITEM_ID), it->id, VS_ID_MAX) <= 0)
			continue;

		uint8_t group = 0;
		if (!rr_read(d + k->group_off, &group, 1) || group > 1)
			continue;

		int j = 0;
		for (; j < nd; ++j) {
			if (!strcmp(g_vs_dict_scratch[j].id, it->id))
				break;
		}

		if (j == nd)
			continue;

		it->desc = d;
		it->view = g_vs_dict_scratch[j].value;
		it->key = g_vs_dict_scratch[j].key;
		it->value_addr = g_vs_dict_scratch[j].value_addr;
		it->group = group;
		for (j = 0; j < 3; ++j) {
			it->chassis[j] = rr_delegate_value(rr_u64(d + k->chassis_func_off[j]),
				(int)k->chassis_closure_off[j],
				"<>c__DisplayClass3_0");
		}

		const vs_item* old = prev_by_id(nprev, it->id);
		if (old) {
			it->trusted = old->trusted;
			if (old->written && old->written == it->view) {
				it->view = old->view;
				it->written = old->written;
			}
		}

		count++;
	}

	g_vs_n[kind] = count;
	assign_families(kind);
	return count > 0;
}

static void publish_lists() {
	for (int i = 0; i < g_vs_n[VSK_CAR]; ++i) {
		snprintf(g_cfg.sv_car_names[i], RR_SK_NAME_MAX, "%s", g_vs_items[VSK_CAR][i].id);
		g_cfg.sv_car_group[i] = g_vs_items[VSK_CAR][i].group;
		g_cfg.sv_car_family[i] = g_vs_items[VSK_CAR][i].family;
	}

	for (int i = 0; i < g_vs_n[VSK_HELI] && i < RR_SV_MAX_HELIS; ++i) {
		snprintf(g_cfg.sv_heli_names[i], RR_SK_NAME_MAX, "%s", g_vs_items[VSK_HELI][i].id);
		g_cfg.sv_heli_group[i] = g_vs_items[VSK_HELI][i].group;
		g_cfg.sv_heli_family[i] = g_vs_items[VSK_HELI][i].family;
	}

	g_cfg.sv_car_count = g_vs_n[VSK_CAR];
	g_cfg.sv_heli_count = g_vs_n[VSK_HELI] < RR_SV_MAX_HELIS ? g_vs_n[VSK_HELI] : RR_SV_MAX_HELIS;
}

static int ensure_lists(DWORD now) {
	if (g_vs_lists_ok[VSK_CAR] && g_vs_lists_ok[VSK_HELI])
		return 1;

	if (g_vs_lists_retry_at && now - g_vs_lists_retry_at < VS_LISTS_RETRY_MS)
		return g_vs_lists_ok[VSK_CAR] || g_vs_lists_ok[VSK_HELI];

	g_vs_lists_retry_at = now;
	int changed = 0;
	for (int kind = 0; kind < VSK_COUNT; ++kind) {
		if (g_vs_lists_ok[kind])
			continue;

		g_vs_lists_ok[kind] = read_items(kind);
		changed = 1;
	}

	if (changed) {
		publish_lists();
	}

	return g_vs_lists_ok[VSK_CAR] || g_vs_lists_ok[VSK_HELI];
}

static int wem_entries(uint32_t off, const uint8_t** data) {
	uint64_t world = game_world_addr();
	*data = nullptr;
	if (!u_is(world, "WorldEntitiesModel"))
		return 0;

	uint64_t dict = rr_u64(world + off);
	int n = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, nullptr))
		return 0;

	if (n > VS_MAX_ENTITIES)
		n = VS_MAX_ENTITIES;

	if (!rr_read(entries, g_vs_entry_buf, (size_t)n * RR_DICT_ENTRY_STRIDE))
		return 0;

	*data = g_vs_entry_buf;
	return n;
}

static int entry_model(const uint8_t* e, int kind, int32_t* id, uint64_t* model) {
	const vs_kind_def* k = &k_vs_kinds[kind];
	memcpy(id, e + RR_OFF_DICT_ENTRY_KEY, sizeof(*id));
	memcpy(model, e + RR_OFF_DICT_ENTRY_VALUE, sizeof(*model));
	if (*id <= 0 || !PL(*model) || !is_kind_model(*model, kind))
		return 0;

	int32_t mid = rr_i32(*model + k->model_id_off);
	return g_mem_ok && mid == *id;
}

static int item_of_desc(int kind, uint64_t desc) {
	for (int j = 0; j < g_vs_n[kind]; ++j) {
		if (g_vs_items[kind][j].desc == desc)
			return j;
	}

	return -1;
}

static int current_vehicle(int kind, int32_t id) {
	const vs_kind_def* k = &k_vs_kinds[kind];
	const uint8_t* data = nullptr;
	int n = wem_entries(k->wem_off, &data);

	for (int i = 0; i < n; ++i) {
		const uint8_t* e = data + (size_t)i * RR_DICT_ENTRY_STRIDE;
		int32_t eid = 0;
		uint64_t model = 0;
		memcpy(&eid, e + RR_OFF_DICT_ENTRY_KEY, sizeof(eid));
		if (eid != id)
			continue;

		if (!entry_model(e, kind, &eid, &model))
			continue;

		return item_of_desc(kind, rr_u64(model + k->model_desc_off));
	}

	return -1;
}

static void detect_current() {
	g_vs_cur[VSK_CAR] = -1;
	g_vs_cur[VSK_HELI] = -1;
	g_vs_local_vehicle = 0;
	uint64_t lp = rr_local_player();
	if (u_is(lp, "BattleCharacterModel")) {
		uint64_t data = rr_u64(lp + RR_OFF_CHAR_DATA);
		uint64_t common = u_is(data, "BattleCharacterData") ? rr_u64(data + RR_OFF_DATA_COMMON) : 0;
		uint64_t veh = u_is(common, "BattleCharacterCommonData")
			? rr_u64(common + RR_OFF_COMMON_VEHICLE_ENTITY)
			: 0;
		if (u_is(veh, "IntData") ||
			u_is(veh, "BattleEntityIdData") ||
			u_is(veh, "PrimitiveData`1")) {
			int32_t id = rr_i32(veh + RR_OFF_PRIM_VALUE_INT);
			if (g_mem_ok && id > 0) {
				g_vs_local_vehicle = id;
				g_vs_cur[VSK_CAR] = current_vehicle(VSK_CAR, id);
				if (g_vs_cur[VSK_CAR] < 0)
					g_vs_cur[VSK_HELI] = current_vehicle(VSK_HELI, id);
			}
		}
	}

	g_cfg.sv_cur_car = g_vs_cur[VSK_CAR];
	g_cfg.sv_cur_heli = g_vs_cur[VSK_HELI] < RR_SV_MAX_HELIS ? g_vs_cur[VSK_HELI] : -1;
}

static int apply_kind(int kind, int* mismatch) {
	int applied = 0;
	if (!g_vs_lists_ok[kind])
		return 0;

	for (int i = 0; i < g_vs_n[kind]; ++i) {
		vs_item* it = &g_vs_items[kind][i];
		int* slot = slot_of(kind, i);
		int sel = (g_cfg.sv_on && slot) ? *slot : 0;
		const vs_item* target = (sel > 0 && sel <= g_vs_n[kind]) ? &g_vs_items[kind][sel - 1] : nullptr;
		if (target == it)
			target = nullptr;

		if (rr_u64(it->value_addr - RR_OFF_DICT_ENTRY_VALUE + RR_OFF_DICT_ENTRY_KEY) != it->key) {
			char lbl[32];
			copy_kind_label(kind, 1, lbl, sizeof(lbl));
			g_vs_lists_ok[kind] = 0;
			g_vs_lists_retry_at = 0;
			return applied;
		}

		uint64_t cur = rr_u64(it->value_addr);
		if (!g_mem_ok)
			continue;

		if (target && !vs_compatible(it, target)) {
			(*mismatch)++;
			target = nullptr;
		}

		if (target) {
			if (cur == target->view) {
				it->written = target->view;
				applied++;
				continue;
			}

			if (cur != it->view && cur != it->written)
				it->view = cur;

			if (rr_write(it->value_addr, &target->view, sizeof(target->view))) {
				it->written = target->view;
				applied++;
			}

			continue;
		}

		if (it->written) {
			if (cur == it->written)
				rr_write(it->value_addr, &it->view, sizeof(it->view));

			it->written = 0;
		}
	}

	return applied;
}

static int dict_int_find(uint64_t dict, int32_t key, uint64_t* value) {
	uint32_t hash = (uint32_t)key & 0x7FFFFFFFu;
	*value = 0;
	if (!PL(dict))
		return 0;

	uint64_t buckets = rr_u64(dict + RR_OFF_DICT_BUCKETS);
	uint64_t entries = rr_u64(dict + U_DICT_ENTRIES);
	int32_t count = rr_i32(dict + U_DICT_COUNT);
	if (!PL(buckets) || !PL(entries) || count <= 0)
		return 0;

	int32_t blen = rr_i32(buckets + U_ARR_LEN);
	int32_t elen = rr_i32(entries + U_ARR_LEN);
	if (blen <= 0 || elen <= 0)
		return 0;

	int32_t i = rr_i32(buckets + U_ARR_DATA + 4ULL * (hash % (uint32_t)blen)) - 1;
	int32_t guard = 0;
	while (i >= 0 && i < elen && guard++ < elen) {
		uint64_t e = entries + U_ARR_DATA + (uint64_t)i * RR_DICT_ENTRY_STRIDE;
		int32_t k = rr_i32(e + RR_OFF_DICT_ENTRY_KEY);
		if (g_mem_ok && k == key) {
			*value = rr_u64(e + RR_OFF_DICT_ENTRY_VALUE);
			return g_mem_ok;
		}

		i = rr_i32(e + RR_OFF_DICT_ENTRY_NEXT);
		if (!g_mem_ok)
			return 0;
	}

	return 0;
}

static int hs_int_read(uint64_t set, hs_int* h) {
	memset(h, 0, sizeof(*h));
	if (!u_is(set, "HashSet`1"))
		return 0;

	h->set = set;
	h->buckets = rr_u64(set + RR_OFF_HASHSET_BUCKETS);
	h->slots = rr_u64(set + RR_OFF_HASHSET_SLOTS);
	if (!PL(h->buckets) || !PL(h->slots))
		return 0;

	h->blen = rr_i32(h->buckets + U_ARR_LEN);
	if (!g_mem_ok)
		return 0;

	h->slen = rr_i32(h->slots + U_ARR_LEN);
	if (!g_mem_ok)
		return 0;

	h->count = rr_i32(set + RR_OFF_HASHSET_COUNT);
	if (!g_mem_ok)
		return 0;

	h->last = rr_i32(set + RR_OFF_HASHSET_LAST_INDEX);
	if (!g_mem_ok)
		return 0;

	h->free_list = rr_i32(set + RR_OFF_HASHSET_FREE_LIST);
	return g_mem_ok && h->blen > 0 && h->slen > 0;
}

static uint64_t hs_bucket_addr(const hs_int* h, int32_t id) {
	uint32_t hash = (uint32_t)id & 0x7FFFFFFFu;
	return h->buckets + U_ARR_DATA + 4ULL * (hash % (uint32_t)h->blen);
}

static int hs_slot0_is(const hs_int* h, int32_t id) {
	int32_t slot[3];
	if (!rr_read(h->slots + U_ARR_DATA, slot, sizeof(slot)))
		return 0;

	return slot[0] == (int32_t)((uint32_t)id & 0x7FFFFFFFu) && slot[2] == id;
}

static void hs_int_unprepare(const hs_int* h, int32_t id) {
	int32_t dead[3] = { -1, -1, 0 };
	int32_t zero = 0;
	int32_t last = rr_i32(h->set + RR_OFF_HASHSET_LAST_INDEX);
	if (!g_mem_ok || last != 0)
		return;

	if (!hs_slot0_is(h, id))
		return;

	if (rr_i32(hs_bucket_addr(h, id)) == 1 && g_mem_ok)
		rr_write(hs_bucket_addr(h, id), &zero, sizeof(zero));

	rr_write(h->slots + U_ARR_DATA, dead, sizeof(dead));
}

static int hs_int_prepare(const hs_int* h, int32_t id) {
	if (h->count != 0 || h->last != 0 || h->free_list != -1)
		return 0;

	int32_t bval = rr_i32(hs_bucket_addr(h, id));
	if (!g_mem_ok || bval != 0)
		return 0;

	int32_t slot[3] = { (int32_t)((uint32_t)id & 0x7FFFFFFFu), -1, id };
	int32_t one = 1;
	if (!rr_write(h->slots + U_ARR_DATA, slot, sizeof(slot)))
		return 0;

	if (!rr_write(hs_bucket_addr(h, id), &one, sizeof(one))) {
		hs_int_unprepare(h, id);
		return 0;
	}

	return 1;
}

static int hs_int_publish(const hs_int* h) {
	uint32_t visible[2] = { 1u, 1u };
	return rr_write(h->set + RR_OFF_HASHSET_COUNT, visible, sizeof(visible));
}

static int hs_int_holds(const hs_int* h, int32_t id) {
	int32_t last = rr_i32(h->set + RR_OFF_HASHSET_LAST_INDEX);
	if (!g_mem_ok || last != 1)
		return 0;

	return hs_slot0_is(h, id);
}

static void hs_int_withdraw(const hs_int* h, int32_t id) {
	int32_t dead[3] = { -1, -1, 0 };
	int32_t zero = 0;
	if (!hs_int_holds(h, id))
		return;

	if (rr_i32(hs_bucket_addr(h, id)) == 1 && g_mem_ok)
		rr_write(hs_bucket_addr(h, id), &zero, sizeof(zero));

	rr_write(h->slots + U_ARR_DATA, dead, sizeof(dead));
	rr_write(h->set + RR_OFF_HASHSET_COUNT, &zero, sizeof(zero));
}

static int rebuild_entity(uint64_t uem, int32_t id) {
	hs_int added;
	hs_int removed;
	if (!hs_int_read(rr_u64(uem + RR_OFF_UEM_ADDED), &added))
		return 0;

	if (!hs_int_read(rr_u64(uem + RR_OFF_UEM_REMOVED), &removed))
		return 0;

	if (!hs_int_prepare(&added, id))
		return 0;

	if (!hs_int_prepare(&removed, id)) {
		hs_int_unprepare(&added, id);
		return 0;
	}

	if (!hs_int_publish(&removed)) {
		hs_int_unprepare(&removed, id);
		hs_int_unprepare(&added, id);
		return 0;
	}

	if (!hs_int_publish(&added)) {
		hs_int_withdraw(&removed, id);
		hs_int_unprepare(&added, id);
		return 0;
	}

	if (!hs_int_holds(&removed, id)) {
		hs_int_withdraw(&added, id);
		return 0;
	}

	return 1;
}

static vs_pending* pending_find(int32_t id) {
	for (int i = 0; i < g_vs_npending; ++i) {
		if (g_vs_pending[i].id == id)
			return &g_vs_pending[i];
	}

	return nullptr;
}

static vs_pending* pending_add(int32_t id, DWORD now) {
	if (g_vs_npending >= VS_MAX_PENDING)
		return nullptr;

	vs_pending* p = &g_vs_pending[g_vs_npending++];
	p->id = id;
	p->at = now;
	p->seen = now;
	p->tries = 0;
	return p;
}

static void pending_drop(vs_pending* p) {
	int i = (int)(p - g_vs_pending);
	if (i < 0 || i >= g_vs_npending)
		return;

	if (i != g_vs_npending - 1)
		g_vs_pending[i] = g_vs_pending[g_vs_npending - 1];

	g_vs_npending--;
}

static void sweep_pending(DWORD now) {
	for (int i = 0; i < g_vs_npending;) {
		if (now - g_vs_pending[i].seen > VS_PENDING_TTL_MS)
			pending_drop(&g_vs_pending[i]);
		else
			++i;
	}
}

static int collect_occupied() {
	const uint8_t* data = nullptr;
	int n = wem_entries(RR_OFF_WEM_BATTLE_CHARS, &data);
	if (n <= 0)
		return -1;

	int m = 0;
	for (int i = 0; i < n && m < VS_MAX_OCCUPIED; ++i) {
		const uint8_t* e = data + (size_t)i * RR_DICT_ENTRY_STRIDE;
		int32_t key = 0;
		uint64_t obj = 0;
		memcpy(&key, e + RR_OFF_DICT_ENTRY_KEY, sizeof(key));
		memcpy(&obj, e + RR_OFF_DICT_ENTRY_VALUE, sizeof(obj));
		if (key <= 0 || !PL(obj) || !u_is(obj, "BattleCharacterModel"))
			continue;

		uint64_t cdata = rr_u64(obj + RR_OFF_CHAR_DATA);
		if (!PL(cdata))
			continue;

		uint64_t common = rr_u64(cdata + RR_OFF_DATA_COMMON);
		if (!PL(common))
			continue;

		uint64_t veh = rr_u64(common + RR_OFF_COMMON_VEHICLE_ENTITY);
		if (!PL(veh))
			continue;

		int32_t v = rr_i32(veh + RR_OFF_PRIM_VALUE_INT);
		if (g_mem_ok && v > 0)
			g_vs_occupied[m++] = v;
	}

	return m;
}

static int is_occupied(int32_t id) {
	if (!g_vs_occ_valid) {
		g_vs_nocc = collect_occupied();
		g_vs_occ_valid = 1;
	}

	if (g_vs_nocc < 0)
		return 1;

	for (int i = 0; i < g_vs_nocc; ++i) {
		if (g_vs_occupied[i] == id)
			return 1;
	}

	return 0;
}

static std::string view_name(int kind, uint64_t view) {
	for (int i = 0; i < g_vs_n[kind]; ++i) {
		if (g_vs_items[kind][i].view == view)
			return g_vs_items[kind][i].id;
	}

	return "?";
}

static void revert_item(int kind, int j) {
	vs_item* it = &g_vs_items[kind][j];
	int* slot = slot_of(kind, j);
	if (it->written && rr_u64(it->value_addr) == it->written)
		rr_write(it->value_addr, &it->view, sizeof(it->view));

	char lbl[32];
	copy_kind_label(kind, 2, lbl, sizeof(lbl));
	it->written = 0;
	it->trusted = 0;
	if (slot)
		*slot = 0;
}

static void refresh_kind(int kind, uint64_t uem, uint64_t views_upd, uint64_t entity_views, DWORD now, int* budget, vs_stats* st) {
	const vs_kind_def* k = &k_vs_kinds[kind];
	const uint8_t* data = nullptr;
	if (!g_vs_lists_ok[kind])
		return;

	int n = wem_entries(k->wem_off, &data);
	char lbl[32];
	copy_kind_label(kind, 2, lbl, sizeof(lbl));

	for (int i = 0; i < n; ++i) {
		const uint8_t* e = data + (size_t)i * RR_DICT_ENTRY_STRIDE;
		int32_t id = 0;
		uint64_t model = 0;
		if (!entry_model(e, kind, &id, &model))
			continue;

		int j = item_of_desc(kind, rr_u64(model + k->model_desc_off));
		if (j < 0)
			continue;

		vs_item* it = &g_vs_items[kind][j];
		uint64_t desired = it->written ? it->written : it->view;
		uint64_t upd = 0;
		if (!dict_int_find(views_upd, id, &upd) || !PL(upd))
			continue;

		if (!is_kind_updater(upd, kind)) {
			if (!g_vs_unknown_logged[kind]) {
				g_vs_unknown_logged[kind] = 1;
			}

			st->unknown++;
			continue;
		}

		uint64_t cur = rr_u64(upd + k->updater_view_off);
		if (!g_mem_ok || !PL(cur))
			continue;

		vs_pending* p = pending_find(id);
		if (cur == desired) {
			if (!it->written || id == g_vs_local_vehicle) {
				if (p)
					pending_drop(p);

				continue;
			}

			uint64_t ev = 0;
			if (u_is(entity_views, "Dictionary`2") && dict_int_find(entity_views, id, &ev) && PL(ev)) {
				if (p) {
					pending_drop(p);
				}

				continue;
			}

			if (!p) {
				p = pending_add(id, now);
				if (p)
					p->tries = VS_REBUILD_TRIES;

				st->pending++;
				continue;
			}

			p->seen = now;
			if (now - p->at >= VS_CREATE_TIMEOUT_MS) {
				revert_item(kind, j);
				pending_drop(p);
				st->failed++;
			} else {
				st->pending++;
			}

			continue;
		}

		if (p)
			p->seen = now;

		if (id == g_vs_local_vehicle) {
			st->local_blocked++;
			continue;
		}

		if (p && now - p->at < VS_REBUILD_WAIT_MS) {
			st->pending++;
			continue;
		}

		if (p && p->tries >= VS_REBUILD_TRIES) {
			st->failed++;
			continue;
		}

		if (*budget <= 0) {
			st->pending++;
			continue;
		}

		if (is_occupied(id)) {
			st->occupied++;
			continue;
		}

		if (!p)
			p = pending_add(id, now);

		if (!p)
			continue;

		p->at = now;
		p->tries++;
		(*budget)--;
		if (rebuild_entity(uem, id)) {
			st->pending++;
		} else {
		}
	}
}

static uint32_t map_signature() {
	uint32_t s = g_cfg.sv_on ? 1u : 0u;
	for (int kind = 0; kind < VSK_COUNT; ++kind) {
		for (int i = 0; i < g_vs_n[kind]; ++i) {
			int* slot = slot_of(kind, i);
			s = s * 31u + (uint32_t)((slot ? *slot : 0) + 1);
		}
	}

	return s;
}

static void refresh_views(DWORD now, vs_stats* st) {
	uint64_t updater = 0;
	int budget = 1;
	game_scene_debug(nullptr, &updater, nullptr);
	if (!PL(updater) || !u_is(updater, "BattleEntitiesUpdater"))
		return;

	uint64_t uem = rr_u64(updater + RR_OFF_BEU_UPDATED_ENTITIES);
	uint64_t views_upd = rr_u64(updater + RR_OFF_BEU_VIEWS_UPDATERS);
	if (!u_is(uem, "UpdatedEntitiesModel") || !u_is(views_upd, "Dictionary`2")) {
		if (!g_vs_path_logged) {
			g_vs_path_logged = 1;
		}

		return;
	}

	uint32_t sig = map_signature();
	if (sig != g_vs_map_sig) {
		g_vs_map_sig = sig;
		g_vs_npending = 0;
	}

	g_vs_occ_valid = 0;
	for (int kind = 0; kind < VSK_COUNT; ++kind)
		refresh_kind(kind, uem, views_upd, rr_u64(updater + k_vs_kinds[kind].entity_views_off), now, &budget, st);

	sweep_pending(now);
}

void vs_tick(DWORD now) {
	int mismatch = 0;
	vs_stats st = {};
	if (now - g_vs_last_tick < VS_TICK_MS)
		return;

	g_vs_last_tick = now;
	if (!g_rr_pid)
		return;

	uint64_t refs = sk_references();
	uint64_t bsc = sk_screen_content();
	if (!refs || !bsc) {
		if (g_vs_bsc)
			forget_all();

		g_cfg.sv_cur_car = -1;
		g_cfg.sv_cur_heli = -1;
		return;
	}

	if (bsc != g_vs_bsc || refs != g_vs_refs) {
		forget_all();
		g_vs_bsc = bsc;
		g_vs_refs = refs;
	}

	if (!ensure_lists(now)) {
		g_cfg.sv_cur_car = -1;
		g_cfg.sv_cur_heli = -1;
		return;
	}

	detect_current();
	apply_kind(VSK_CAR, &mismatch);
	apply_kind(VSK_HELI, &mismatch);
	refresh_views(now, &st);
}

uint64_t vs_current_base_desc(int kind) {
	if (kind < 0 || kind >= VSK_COUNT || g_vs_cur[kind] < 0 || g_vs_cur[kind] >= g_vs_n[kind])
		return 0;

	return g_vs_items[kind][g_vs_cur[kind]].desc;
}

static int pick_desc(int kind, uint64_t base_desc, uint64_t target_desc, int trusted) {
	if (kind < 0 || kind >= VSK_COUNT || !g_vs_lists_ok[kind] || !PL(base_desc) || !PL(target_desc))
		return 0;

	int i = 0;
	for (; i < g_vs_n[kind]; ++i) {
		if (g_vs_items[kind][i].desc == base_desc)
			break;
	}

	if (i == g_vs_n[kind])
		return 0;

	int j = 0;
	for (; j < g_vs_n[kind]; ++j) {
		if (g_vs_items[kind][j].desc == target_desc)
			break;
	}

	if (j == g_vs_n[kind])
		return 0;

	int* slot = slot_of(kind, i);
	if (!slot)
		return 0;

	*slot = (i == j) ? 0 : j + 1;
	g_vs_items[kind][i].trusted = (trusted && i != j) ? target_desc : 0;
	g_cfg.sv_on = 1;
	return 1;
}

int vs_pick_by_desc(int kind, uint64_t base_desc, uint64_t target_desc) {
	return pick_desc(kind, base_desc, target_desc, 0);
}

int vs_pick_same_slot(int kind, uint64_t base_desc, uint64_t target_desc) {
	return pick_desc(kind, base_desc, target_desc, 1);
}

void vs_reset() {
	if (PL(g_vs_bsc) && u_is(g_vs_bsc, "BattleScreenContent")) {
		for (int kind = 0; kind < VSK_COUNT; ++kind)
			restore_kind(kind);
	}

	forget_all();
}

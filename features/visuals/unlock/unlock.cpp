#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>

#include "config/config.hpp"
#include "features/visuals/skins/skins.hpp"
#include "features/visuals/unlock/unlock.hpp"
#include "features/visuals/vskins/vskins.hpp"
#include "game/game.hpp"
#include "mem/mem.hpp"
#include "sdk/sdk-offsets.hpp"
#include "sdk/sdk.hpp"
#include "shared/shared.hpp"

#define UL_TICK_MS        2000
#define UL_FOLLOW_MS      100
#define UL_SCENE_RETRY_MS 4000
#define UL_MAX_PATCHED    2048
#define UL_MAX_LIST       256
#define UL_MAX_BUCKETS    4096
#define UL_WATCH_MAX      160
#define UL_MAX_DICT       64
#define UL_BUSY_MS        1500

struct ul_field {
	uint32_t off;
	uint8_t size;
	uint32_t value;
};

struct ul_list_def {
	uint32_t refs_off;
	ul_field fields[3];
	int nfields;
};

struct ul_patch {
	uint64_t addr;
	uint32_t original;
	uint8_t size;
};

struct ul_watch {
	uint64_t tev;
	uint64_t orig;
	int32_t ver;
};

struct ul_char_field {
	int cat;
	uint32_t off;
};

struct ul_seen {
	uint64_t tev;
	uint64_t value;
	uint64_t last;
	uint64_t key;
	int32_t ver;
	int kind;
	int cat;
	int watch;
	int changed;
};

static const ul_list_def k_ul_lists[] = {
	{ RR_OFF_REFERENCES_BODIES, { { RR_OFF_CUSTOMIZER_IS_AVAILABLE, 1, 1 }, { RR_OFF_CUSTOMIZER_PRICE, 4, 0 }, { RR_OFF_CUSTOMIZER_PRISON_YEARS, 4, 0 } }, 3 },
	{ RR_OFF_REFERENCES_FBODIES, { { RR_OFF_CUSTOMIZER_IS_AVAILABLE, 1, 1 }, { RR_OFF_CUSTOMIZER_PRICE, 4, 0 }, { RR_OFF_CUSTOMIZER_PRISON_YEARS, 4, 0 } }, 3 },
	{ RR_OFF_REFERENCES_BAGS, { { RR_OFF_CUSTOMIZER_IS_AVAILABLE, 1, 1 }, { RR_OFF_CUSTOMIZER_PRICE, 4, 0 }, { RR_OFF_CUSTOMIZER_PRISON_YEARS, 4, 0 } }, 3 },
	{ RR_OFF_REFERENCES_MASKS, { { RR_OFF_CUSTOMIZER_IS_AVAILABLE, 1, 1 }, { RR_OFF_CUSTOMIZER_PRICE, 4, 0 }, { RR_OFF_CUSTOMIZER_PRISON_YEARS, 4, 0 } }, 3 },
	{ RR_OFF_REFERENCES_KEYCHAINS, { { RR_OFF_CUSTOMIZER_IS_AVAILABLE, 1, 1 }, { RR_OFF_CUSTOMIZER_PRICE, 4, 0 }, { RR_OFF_CUSTOMIZER_PRISON_YEARS, 4, 0 } }, 3 },
	{ RR_OFF_REFERENCES_EMOTIONS, { { RR_OFF_EMOTION_PRICE, 4, 0 }, { RR_OFF_EMOTION_PRISON_YEARS, 4, 0 }, { 0, 0, 0 } }, 2 },
	{ RR_OFF_REFERENCES_WEAPON_SKINS, { { RR_OFF_WEAPON_SKIN_PRICE, 4, 0 }, { RR_OFF_WEAPON_SKIN_PRISON_YEARS, 4, 0 }, { 0, 0, 0 } }, 2 },
	{ RR_OFF_REFERENCES_CARS, { { RR_OFF_CAR_DESC_PRICE, 4, 0 }, { RR_OFF_CAR_DESC_PRISON_YEARS, 4, 0 }, { 0, 0, 0 } }, 2 },
	{ RR_OFF_REFERENCES_HELICOPTERS, { { RR_OFF_HELI_DESC_PRICE, 4, 0 }, { RR_OFF_HELI_DESC_PRISON_YEARS, 4, 0 }, { 0, 0, 0 } }, 2 },
};

#define UL_LIST_COUNT (sizeof(k_ul_lists) / sizeof(k_ul_lists[0]))

static const ul_char_field k_ul_char_fields[] = {
	{ 0, RR_OFF_CTM_BODY },
	{ 1, RR_OFF_CTM_FBODY },
	{ 2, RR_OFF_CTM_BAG },
	{ 2, RR_OFF_CTM_FBAG },
	{ 3, RR_OFF_CTM_MASK },
	{ 3, RR_OFF_CTM_FMASK },
	{ 4, RR_OFF_CTM_KEYCHAIN },
	{ 4, RR_OFF_CTM_FKEYCHAIN },
};

#define UL_CHAR_FIELD_COUNT (sizeof(k_ul_char_fields) / sizeof(k_ul_char_fields[0]))
#define UL_SEEN_MAX         (UL_CHAR_FIELD_COUNT + 3 * UL_MAX_DICT)

static ul_patch g_ul_patched[UL_MAX_PATCHED];
static int g_ul_npatched;
static uint64_t g_ul_refs;
static DWORD g_ul_last_tick;
static int g_ul_seen;
static int g_ul_changed;
static uint64_t g_ul_ach_buckets;
static int32_t g_ul_ach_len;
static int32_t g_ul_ach_saved[UL_MAX_BUCKETS];
static int g_ul_ach_cleared;
static int g_ul_logged;

static DWORD g_ul_follow_tick;
static uint64_t g_ul_scene;
static volatile LONG64 g_ul_scene_found;
static volatile LONG g_ul_scene_busy;
static DWORD g_ul_scene_asked_at;
static uint64_t g_ul_temp_model;
static ul_watch g_ul_watch[UL_WATCH_MAX];
static int g_ul_nwatch;
static uint64_t g_ul_veh_pick[2];
static DWORD g_ul_last_change_at;

static int is_list_item_class(uint64_t item, size_t idx) {
	switch (idx) {
	case 0: return u_is(item, "CharacterBodyDescription");
	case 1: return u_is(item, "CharacterFBodyDescription");
	case 2: return u_is(item, "CharacterBagDescription");
	case 3: return u_is(item, "CharacterMaskDescription");
	case 4: return u_is(item, "CharacterKeychainDescription");
	case 5: return u_is(item, "EmotionDescription");
	case 6: return u_is(item, "WeaponSkinDescription");
	case 7: return u_is(item, "CarDescription");
	case 8: return u_is(item, "HelicopterDescription");
	default: return 0;
	}
}

static int patched_find(uint64_t addr) {
	for (int i = 0; i < g_ul_npatched; ++i) {
		if (g_ul_patched[i].addr == addr)
			return i;
	}

	return -1;
}

static int read_field(uint64_t addr, uint8_t size, uint32_t* out) {
	uint32_t v = 0;
	if (!rr_read(addr, &v, size))
		return 0;

	*out = size == 1 ? (v & 0xFFu) : v;
	return 1;
}

static int apply_field(uint64_t item, const ul_field* f) {
	uint64_t addr = item + f->off;
	uint32_t cur = 0;
	if (!read_field(addr, f->size, &cur))
		return 0;

	if (cur == f->value)
		return 1;

	if (patched_find(addr) >= 0 || g_ul_npatched >= UL_MAX_PATCHED)
		return 0;

	if (!rr_write(addr, &f->value, f->size))
		return 0;

	g_ul_patched[g_ul_npatched].addr = addr;
	g_ul_patched[g_ul_npatched].original = cur;
	g_ul_patched[g_ul_npatched].size = f->size;
	g_ul_npatched++;
	return 1;
}

static void apply_list(size_t list_idx) {
	const ul_list_def* d = &k_ul_lists[list_idx];
	uint64_t en = rr_u64(g_ul_refs + d->refs_off);
	if (!u_is(en, "Enum`1") && !u_is(en, "ReadOnlyEnum`1"))
		return;

	uint64_t list = rr_u64(en + RR_OFF_ENUM_ITEMS);
	uint64_t data = 0;
	int n = u_list(list, &data);
	if (n <= 0 || n > UL_MAX_LIST)
		return;

	for (int i = 0; i < n; ++i) {
		uint64_t item = rr_u64(data + (uint64_t)i * 8);
		int touched = 0;
		if (!is_list_item_class(item, list_idx))
			continue;

		g_ul_seen++;
		for (int j = 0; j < d->nfields; ++j)
			touched |= apply_field(item, &d->fields[j]);

		if (touched)
			g_ul_changed++;
	}
}

static void restore_fields() {
	if (PL(g_ul_refs) && sk_references() == g_ul_refs) {
		for (int i = 0; i < g_ul_npatched; ++i) {
			uint32_t cur = 0;
			const ul_patch* p = &g_ul_patched[i];
			if (read_field(p->addr, p->size, &cur) && cur != p->original)
				rr_write(p->addr, &p->original, p->size);
		}
	}

	g_ul_npatched = 0;
}

static uint64_t achievement_buckets(int32_t* len) {
	uint64_t computed = sk_computed_references();
	*len = 0;
	if (!PL(computed))
		return 0;

	uint64_t cfg = rr_u64(computed + RR_OFF_COMPUTED_ACHIEVEMENTS);
	if (!u_is(cfg, "AchievementComputedConfig"))
		return 0;

	uint64_t dict = rr_u64(cfg + RR_OFF_ACHIEVEMENTS_BY_REWARDS);
	if (!u_is(dict, "Dictionary`2"))
		return 0;

	uint64_t buckets = rr_u64(dict + RR_OFF_DICT_BUCKETS);
	if (!PL(buckets))
		return 0;

	*len = rr_i32(buckets + U_ARR_LEN);
	if (!g_mem_ok || *len <= 0 || *len > UL_MAX_BUCKETS)
		return 0;

	return buckets;
}

static int achievements_hide() {
	static int32_t zeros[UL_MAX_BUCKETS];
	int32_t len = 0;
	int32_t probe[8];
	uint64_t buckets = achievement_buckets(&len);
	int dirty = 0;
	if (!buckets)
		return 0;

	if (g_ul_ach_cleared && buckets == g_ul_ach_buckets && len == g_ul_ach_len) {
		int n = len < 8 ? len : 8;
		if (rr_read(buckets + U_ARR_DATA, probe, (size_t)n * 4)) {
			for (int i = 0; i < n; ++i) {
				if (probe[i])
					dirty = 1;
			}
		}

		if (!dirty)
			return 1;
	} else {
		if (!rr_read(buckets + U_ARR_DATA, g_ul_ach_saved, (size_t)len * 4))
			return 0;

		g_ul_ach_buckets = buckets;
		g_ul_ach_len = len;
	}

	if (!rr_write(buckets + U_ARR_DATA, zeros, (size_t)len * 4))
		return 0;

	g_ul_ach_cleared = 1;
	return 1;
}

static void achievements_restore() {
	int32_t len = 0;
	if (!g_ul_ach_cleared)
		return;

	uint64_t buckets = achievement_buckets(&len);
	if (buckets && buckets == g_ul_ach_buckets && len == g_ul_ach_len)
		rr_write(buckets + U_ARR_DATA, g_ul_ach_saved, (size_t)len * 4);

	g_ul_ach_cleared = 0;
	g_ul_ach_buckets = 0;
	g_ul_ach_len = 0;
}

static void forget() {
	g_ul_npatched = 0;
	g_ul_refs = 0;
	g_ul_ach_cleared = 0;
	g_ul_ach_buckets = 0;
	g_ul_ach_len = 0;
	g_ul_seen = 0;
	g_ul_changed = 0;
}

static DWORD WINAPI scene_lookup_thread(LPVOID p) {
	(void)p;
	uint64_t k = rr_resolve_class("SkinCenterSceneModel",
		"<TemporaryModel>k__BackingField");
	uint64_t inst = 0;
	if (PL(k)) {
		inst = rr_find_instance_of(k, RR_OFF_SCENE_YAW_ROTATION,
			"CharacterRotationModel", 0);
	}

	InterlockedExchange64(&g_ul_scene_found, (LONG64)inst);
	InterlockedExchange(&g_ul_scene_busy, 0);
	return 0;
}

static uint64_t scene_model(DWORD now) {
	if (PL(g_ul_scene) && u_is(g_ul_scene, "SkinCenterSceneModel"))
		return g_ul_scene;

	g_ul_scene = 0;
	uint64_t inst = (uint64_t)InterlockedExchange64(&g_ul_scene_found, 0);
	if (PL(inst) && u_is(inst, "SkinCenterSceneModel")) {
		g_ul_scene = inst;
		return g_ul_scene;
	}

	if (!InterlockedCompareExchange(&g_ul_scene_busy, 0, 0) &&
		(!g_ul_scene_asked_at || now - g_ul_scene_asked_at >= UL_SCENE_RETRY_MS)) {
		g_ul_scene_asked_at = now;
		if (!InterlockedCompareExchange(&g_ul_scene_busy, 1, 0)) {
			HANDLE h = CreateThread(nullptr, 0, scene_lookup_thread, nullptr, 0, nullptr);
			if (h)
				CloseHandle(h);
			else
				InterlockedExchange(&g_ul_scene_busy, 0);
		}
	}

	return 0;
}

static int watch_find(uint64_t tev, int32_t ver, uint64_t value) {
	for (int i = 0; i < g_ul_nwatch; ++i) {
		if (g_ul_watch[i].tev == tev)
			return i;
	}

	if (g_ul_nwatch < UL_WATCH_MAX) {
		g_ul_watch[g_ul_nwatch].tev = tev;
		g_ul_watch[g_ul_nwatch].orig = value;
		g_ul_watch[g_ul_nwatch].ver = ver;
		g_ul_nwatch++;
	}

	return -1;
}

static int seen_add(ul_seen* s, int n, uint64_t tev, int kind, int cat, uint64_t key) {
	if (n >= UL_SEEN_MAX || !PL(tev))
		return n;

	ul_seen* e = &s[n];
	e->tev = tev;
	e->kind = kind;
	e->cat = cat;
	e->key = key;
	e->ver = rr_i32(tev + RR_OFF_TEV_VERSION);
	if (!g_mem_ok)
		return n;

	e->value = rr_u64(tev + RR_OFF_TEV_VALUE);
	if (!g_mem_ok)
		return n;

	e->last = rr_u64(tev + RR_OFF_TEV_LAST_CAN_APPLY);
	if (!g_mem_ok)
		return n;

	e->watch = watch_find(tev, e->ver, e->value);
	e->changed = e->watch >= 0 && g_ul_watch[e->watch].ver != e->ver;
	return n + 1;
}

static int seen_dict(ul_seen* s, int n, uint64_t rodict, int kind) {
	static uint8_t rows[UL_MAX_DICT * RR_DICT_ENTRY_STRIDE];
	int cnt = 0;
	int stride = 0;
	uint64_t entries = 0;
	if (!PL(rodict))
		return n;

	uint64_t dict = rr_u64(rodict + RR_OFF_RODICT_DICTIONARY);
	if (!u_dict(dict, &cnt, &entries, &stride) || cnt <= 0 || cnt > UL_MAX_DICT || stride != RR_DICT_ENTRY_STRIDE)
		return n;

	if (!rr_read(entries, rows, (size_t)cnt * RR_DICT_ENTRY_STRIDE))
		return n;

	for (int i = 0; i < cnt; ++i) {
		const uint8_t* e = rows + (size_t)i * RR_DICT_ENTRY_STRIDE;
		int32_t hash = 0;
		uint64_t key = 0;
		uint64_t tev = 0;
		memcpy(&hash, e, 4);
		memcpy(&key, e + RR_OFF_DICT_ENTRY_KEY, 8);
		memcpy(&tev, e + RR_OFF_DICT_ENTRY_VALUE, 8);
		if (hash < 0 || !PL(key) || !PL(tev))
			continue;

		n = seen_add(s, n, tev, kind, -1, key);
	}

	return n;
}

static void apply_vehicle_pick(int kind) {
	if (!g_ul_veh_pick[kind])
		return;

	uint64_t base = vs_current_base_desc(kind);
	if (!base)
		return;

	if (vs_pick_by_desc(kind, base, g_ul_veh_pick[kind])) {
	}

	g_ul_veh_pick[kind] = 0;
}

int ul_customization_busy() {
	return g_ul_last_change_at && GetTickCount() - g_ul_last_change_at < UL_BUSY_MS;
}

static void mark_change() {
	g_ul_last_change_at = GetTickCount();
	if (!g_ul_last_change_at)
		g_ul_last_change_at = 1;
}

static void adopt_pick(const ul_seen* e) {
	if (!PL(e->value))
		return;

	if (e->kind < 0) {
		(void)sk_pick_by_desc(e->cat, e->value);
	} else if (e->kind == 0) {
		(void)sk_pick_weapon_by_desc(e->key, e->value);
	} else {
		uint64_t base = e->watch >= 0 ? g_ul_watch[e->watch].orig : 0;
		if (PL(base) && vs_pick_same_slot(e->kind - 1, base, e->value)) {
			g_ul_veh_pick[e->kind - 1] = 0;
		} else {
			g_ul_veh_pick[e->kind - 1] = e->value;
			apply_vehicle_pick(e->kind - 1);
		}
	}
}

static void follow_picks(DWORD now) {
	static ul_seen seen[UL_SEEN_MAX];
	apply_vehicle_pick(0);
	apply_vehicle_pick(1);
	uint64_t scene = scene_model(now);
	if (!scene)
		return;

	uint64_t tm = rr_u64(scene + RR_OFF_SCENE_TEMPORARY);
	if (!PL(tm) || !u_is(tm, "SkinCenterTemporaryModel")) {
		g_ul_temp_model = 0;
		return;
	}

	if (tm != g_ul_temp_model) {
		g_ul_temp_model = tm;
		g_ul_nwatch = 0;
	}

	int n = 0;
	uint64_t ch = rr_u64(tm + RR_OFF_TEMP_CHARACTER);
	if (u_is(ch, "CharacterTemporaryModel")) {
		for (size_t f = 0; f < UL_CHAR_FIELD_COUNT; ++f)
			n = seen_add(seen, n, rr_u64(ch + k_ul_char_fields[f].off), -1, k_ul_char_fields[f].cat, 0);
	}

	n = seen_dict(seen, n, rr_u64(tm + RR_OFF_TEMP_WEAPONS), 0);
	n = seen_dict(seen, n, rr_u64(tm + RR_OFF_TEMP_CARS), 1);
	n = seen_dict(seen, n, rr_u64(tm + RR_OFF_TEMP_HELIS), 2);
	int changed = 0;
	int reverted = 0;
	for (int i = 0; i < n; ++i) {
		if (!seen[i].changed)
			continue;

		changed++;
		if (seen[i].value == seen[i].last)
			reverted++;
	}

	int revert = changed >= 2 && reverted == changed;
	if (revert) {
		mark_change();
	}

	for (int i = 0; i < n; ++i) {
		if (!seen[i].changed)
			continue;

		g_ul_watch[seen[i].watch].ver = seen[i].ver;
		if (revert)
			continue;

		mark_change();
		adopt_pick(&seen[i]);
	}
}

void ul_tick(DWORD now) {
	if (g_rr_pid && g_cfg.ul_follow && now - g_ul_follow_tick >= UL_FOLLOW_MS) {
		g_ul_follow_tick = now;
		follow_picks(now);
	}

	if (now - g_ul_last_tick < UL_TICK_MS)
		return;

	g_ul_last_tick = now;
	if (!g_rr_pid) {
		forget();
		g_ul_scene = 0;
		g_ul_temp_model = 0;
		g_ul_nwatch = 0;
		g_ul_veh_pick[0] = 0;
		g_ul_veh_pick[1] = 0;
		return;
	}

	uint64_t refs = sk_references();
	if (!PL(refs)) {
		forget();
		return;
	}

	if (refs != g_ul_refs) {
		forget();
		g_ul_refs = refs;
	}

	if (!g_cfg.ul_on) {
		if (g_ul_npatched || g_ul_ach_cleared) {
			restore_fields();
			achievements_restore();
		}

		return;
	}

	g_ul_seen = 0;
	g_ul_changed = 0;
	for (size_t i = 0; i < UL_LIST_COUNT; ++i)
		apply_list(i);

	if (!g_ul_logged && g_ul_seen) {
		g_ul_logged = 1;
	} else {
		achievements_hide();
	}
}

void ul_reset() {
	if (g_ul_npatched)
		restore_fields();

	achievements_restore();
	forget();
	g_ul_scene = 0;
	g_ul_temp_model = 0;
	g_ul_nwatch = 0;
	g_ul_veh_pick[0] = 0;
	g_ul_veh_pick[1] = 0;
}

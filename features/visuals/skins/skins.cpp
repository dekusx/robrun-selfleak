#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "config/config.hpp"
#include "features/visuals/skins/skins.hpp"
#include "features/visuals/unlock/unlock.hpp"
#include "game/game.hpp"
#include "mem/mem.hpp"
#include "sdk/offsets.hpp"
#include "sdk/sdk-offsets.hpp"
#include "sdk/sdk.hpp"
#include "shared/shared.hpp"

#define SK_TICK_MS         120
#define SK_LOOKUP_RETRY_MS 5000
#define SK_LISTS_RETRY_MS  2000
#define SK_MAX_KEYS        512
#define SK_KEY_MAX         64
#define SK_VER_RANGE_MAX   0x10000
#define SK_BURST_MS        300
#define SK_CAT_MASK        3

enum {
	SKV_BODIES,
	SKV_FBODIES,
	SKV_BAGS,
	SKV_MASKS,
	SKV_FMASKS,
	SKV_KEYCHAINS,
	SKV_WEAPONS,
	SKV_COUNT
};

struct sk_cat_def {
	uint32_t refs_off;
	uint32_t field_m;
	uint32_t field_f;
	int view_m;
	int view_f;
};

struct sk_list {
	uint64_t ptr[RR_SK_MAX_ITEMS];
	uint8_t ok[RR_SK_MAX_ITEMS];
	int n;
};

struct sk_keys {
	char key[SK_MAX_KEYS][SK_KEY_MAX];
	int n;
};

struct sk_wbase {
	uint64_t base;
	int index;
	int nskins;
	uint64_t skin[RR_SK_MAX_BASE_SKINS];
	int skin_index[RR_SK_MAX_BASE_SKINS];
};

struct sk_bind {
	uint64_t chr;
	uint64_t cust;
	uint64_t ver;
	uint64_t wskin;
	uint64_t role_ref;
	uint64_t showmask;
};

static const uint32_t k_sk_view_offs[SKV_COUNT] = {
	RR_OFF_CUSTOMIZER_BODIES,
	RR_OFF_CUSTOMIZER_FBODIES,
	RR_OFF_CUSTOMIZER_BAGS,
	RR_OFF_CUSTOMIZER_MASKS,
	RR_OFF_CUSTOMIZER_FMASKS,
	RR_OFF_CUSTOMIZER_KEYCHAINS,
	RR_OFF_BSC_WEAPON_SKIN_VIEWS,
};

static const sk_cat_def k_sk_cats[RR_SK_CATS] = {
	{ RR_OFF_REFERENCES_BODIES, RR_OFF_CUST_BODY, 0, SKV_BODIES, -1 },
	{ RR_OFF_REFERENCES_FBODIES, 0, RR_OFF_CUST_FBODY, -1, SKV_FBODIES },
	{ RR_OFF_REFERENCES_BAGS, RR_OFF_CUST_BAG, RR_OFF_CUST_FBAG, SKV_BAGS, SKV_BAGS },
	{ RR_OFF_REFERENCES_MASKS, RR_OFF_CUST_MASK, RR_OFF_CUST_FMASK, SKV_MASKS, SKV_FMASKS },
	{ RR_OFF_REFERENCES_KEYCHAINS, RR_OFF_CUST_KEYCHAIN, RR_OFF_CUST_FKEYCHAIN, SKV_KEYCHAINS, SKV_KEYCHAINS },
};

static volatile LONG g_sk_lookup_running;
static volatile LONG64 g_sk_found_gm;
static volatile LONG64 g_sk_found_cvd;
static volatile LONG64 g_sk_found_bsc;
static volatile LONG g_sk_want_bsc;
static DWORD g_sk_lookup_retry_at;
static DWORD g_sk_last_tick;
static DWORD g_sk_lists_retry_at;
static DWORD g_sk_wlists_retry_at;

static uint64_t g_sk_k_gm;
static uint64_t g_sk_refs;
static uint64_t g_sk_computed;
static uint64_t g_sk_cvd;
static uint64_t g_sk_bsc;
static sk_keys g_sk_keys[SKV_COUNT];
static sk_list g_sk_cat[RR_SK_CATS];
static sk_wbase g_sk_wbase[RR_SK_MAX_BASES];
static int g_sk_nbases;
static int g_sk_lists_ok;
static int g_sk_wlists_ok;

static sk_bind g_sk_b;
static uint64_t g_sk_orig[RR_SK_CATS][2];
static uint64_t g_sk_written[RR_SK_CATS][2];
static uint64_t g_sk_w_orig;
static uint64_t g_sk_w_written;
static int g_sk_cur_base = -1;
static int g_sk_layout_warned;
static int g_sk_burst_phase;
static DWORD g_sk_burst_at;
static int32_t g_sk_base_version;
static int32_t g_sk_ver_lo;
static int32_t g_sk_ver_hi;
static int g_sk_ver_bounds;
static uint64_t g_sk_last_sig;
static int g_sk_just_bound;
static int g_sk_pending_burst;
static uint64_t g_sk_role_patched;
static uint8_t g_sk_role_patch_orig;

static void restore_role_patch();

static int is_view_class(uint64_t obj, int v) {
	switch (v) {
	case SKV_BODIES: return u_is(obj, "CharacterBodiesViewDescription");
	case SKV_FBODIES: return u_is(obj, "CharacterFBodiesViewDescription");
	case SKV_BAGS: return u_is(obj, "CharacterBagsViewDescription");
	case SKV_MASKS: return u_is(obj, "CharacterMasksViewDescription");
	case SKV_FMASKS: return u_is(obj, "CharacterFMasksViewDescription");
	case SKV_KEYCHAINS: return u_is(obj, "CharacterKeychainsViewDescription");
	case SKV_WEAPONS: return u_is(obj, "BattleWeaponSkinViewDescriptions");
	default: return 0;
	}
}

static int is_cat_class(uint64_t obj, int c) {
	switch (c) {
	case 0: return u_is(obj, "CharacterBodyDescription");
	case 1: return u_is(obj, "CharacterFBodyDescription");
	case 2: return u_is(obj, "CharacterBagDescription");
	case 3: return u_is(obj, "CharacterMaskDescription");
	case 4: return u_is(obj, "CharacterKeychainDescription");
	default: return 0;
	}
}

static DWORD WINAPI lookup_thread(LPVOID p) {
	(void)p;
	if (!InterlockedCompareExchange64(&g_sk_found_gm, 0, 0)) {
		uint64_t k = rr_resolve_class_in("Models.Models",
			"GameModels",
			"ComputedReferences");
		if (PL(k))
			InterlockedExchange64(&g_sk_found_gm, (LONG64)k);
	} else if (!InterlockedCompareExchange64(&g_sk_found_cvd, 0, 0)) {
		uint64_t k = rr_resolve_class("CustomizerViewDescription",
			"BodiesViewDescription");
		uint64_t inst = PL(k) ? rr_find_instance_of(k, RR_OFF_CUSTOMIZER_BODIES,
			"CharacterBodiesViewDescription", 0) : 0;
		if (PL(inst))
			InterlockedExchange64(&g_sk_found_cvd, (LONG64)inst);
	} else if (InterlockedCompareExchange(&g_sk_want_bsc, 0, 0) && !InterlockedCompareExchange64(&g_sk_found_bsc, 0, 0)) {
		uint64_t k = rr_resolve_class("BattleScreenContent",
			"BattleWeaponSkinViewDescriptions");
		uint64_t inst = PL(k) ? rr_find_instance_of(k, RR_OFF_BSC_WEAPON_SKIN_VIEWS,
			"BattleWeaponSkinViewDescriptions", 0) : 0;
		if (PL(inst))
			InterlockedExchange64(&g_sk_found_bsc, (LONG64)inst);
	}

	InterlockedExchange(&g_sk_lookup_running, 0);
	return 0;
}

static void start_lookup(DWORD now) {
	if (InterlockedCompareExchange(&g_sk_lookup_running, 0, 0))
		return;

	if (g_sk_lookup_retry_at && now - g_sk_lookup_retry_at < SK_LOOKUP_RETRY_MS)
		return;

	g_sk_lookup_retry_at = now;
	InterlockedExchange(&g_sk_lookup_running, 1);
	HANDLE h = CreateThread(nullptr, 0, lookup_thread, nullptr, 0, nullptr);
	if (h)
		CloseHandle(h);
	else
		InterlockedExchange(&g_sk_lookup_running, 0);
}

static int refs_valid() {
	if (!PL(g_sk_k_gm))
		return 0;

	uint64_t statics = u_static_fields(g_sk_k_gm);
	if (!PL(statics))
		return 0;

	g_sk_refs = rr_u64(statics + RR_OFF_GAMEMODELS_REFERENCES);
	g_sk_computed = rr_u64(statics + RR_OFF_GAMEMODELS_COMPUTED);
	return u_is(g_sk_refs, "References") &&
		u_is(g_sk_computed, "ComputedReferences");
}

static int ensure_refs(DWORD now) {
	if (refs_valid())
		return 1;

	uint64_t k = (uint64_t)InterlockedCompareExchange64(&g_sk_found_gm, 0, 0);
	if (PL(k)) {
		g_sk_k_gm = k;
		if (refs_valid()) {
			return 1;
		}

		g_sk_k_gm = 0;
		InterlockedExchange64(&g_sk_found_gm, 0);
	}

	start_lookup(now);
	return 0;
}

static int views_valid() {
	if (!u_is(g_sk_cvd, "CustomizerViewDescription"))
		return 0;

	for (int v = 0; v < SKV_WEAPONS; ++v) {
		if (!is_view_class(rr_u64(g_sk_cvd + k_sk_view_offs[v]), v))
			return 0;
	}

	return 1;
}

static uint64_t screen_content_from_updater() {
	uint64_t updater = 0;
	game_scene_debug(nullptr, &updater, nullptr);
	if (!PL(updater) || !u_is(updater, "BattleEntitiesUpdater"))
		return 0;

	uint64_t bsc = rr_u64(updater + RR_OFF_BEU_SCREEN_CONTENT);
	return u_is(bsc, "BattleScreenContent") ? bsc : 0;
}

uint64_t sk_references() {
	return refs_valid() ? g_sk_refs : 0;
}

uint64_t sk_computed_references() {
	return refs_valid() ? g_sk_computed : 0;
}

int sk_pick_by_desc(int cat, uint64_t desc) {
	if (cat < 0 || cat >= RR_SK_CATS || !g_sk_lists_ok || !PL(desc))
		return 0;

	int* slot = config_skin_category_slot(&g_cfg, cat);
	if (!slot)
		return 0;

	int i = 0;
	for (; i < g_sk_cat[cat].n; ++i) {
		if (g_sk_cat[cat].ptr[i] == desc)
			break;
	}

	if (i == g_sk_cat[cat].n)
		return 0;

	if (*slot != i + 1) {
		*slot = i + 1;
		g_cfg.sk_on = 1;
	}

	return 1;
}

int sk_pick_weapon_by_desc(uint64_t base, uint64_t skin) {
	if (!g_sk_wlists_ok || !PL(base) || !PL(skin))
		return 0;

	int i = 0;
	for (; i < g_sk_nbases; ++i) {
		if (g_sk_wbase[i].base == base)
			break;
	}

	if (i == g_sk_nbases)
		return 0;

	int j = 0;
	for (; j < g_sk_wbase[i].nskins; ++j) {
		if (g_sk_wbase[i].skin[j] == skin)
			break;
	}

	if (j == g_sk_wbase[i].nskins)
		return 0;

	int* slot = config_skin_weapon_slot(&g_cfg, i);
	if (!slot)
		return 0;

	if (*slot != j + 1) {
		*slot = j + 1;
		g_cfg.sk_weapon_on = 1;
	}

	return 1;
}

uint64_t sk_screen_content() {
	return screen_content_from_updater();
}

static int ensure_views(DWORD now) {
	if (views_valid())
		return 1;

	uint64_t bsc = screen_content_from_updater();
	if (bsc) {
		g_sk_cvd = rr_u64(bsc + RR_OFF_BSC_CUSTOMIZER);
		if (views_valid()) {
			return 1;
		}

		g_sk_cvd = 0;
	}

	uint64_t inst = (uint64_t)InterlockedCompareExchange64(&g_sk_found_cvd, 0, 0);
	if (PL(inst)) {
		g_sk_cvd = inst;
		if (views_valid()) {
			return 1;
		}

		g_sk_cvd = 0;
		InterlockedExchange64(&g_sk_found_cvd, 0);
	}

	start_lookup(now);
	return 0;
}

static int weapon_views_valid() {
	return u_is(g_sk_bsc, "BattleScreenContent") &&
		is_view_class(rr_u64(g_sk_bsc + RR_OFF_BSC_WEAPON_SKIN_VIEWS), SKV_WEAPONS);
}

static int ensure_weapon_views(DWORD now) {
	if (weapon_views_valid())
		return 1;

	uint64_t bsc = screen_content_from_updater();
	if (bsc) {
		g_sk_bsc = bsc;
		if (weapon_views_valid()) {
			return 1;
		}

		g_sk_bsc = 0;
	}

	InterlockedExchange(&g_sk_want_bsc, 1);
	uint64_t inst = (uint64_t)InterlockedCompareExchange64(&g_sk_found_bsc, 0, 0);
	if (PL(inst)) {
		g_sk_bsc = inst;
		if (weapon_views_valid()) {
			return 1;
		}

		g_sk_bsc = 0;
		InterlockedExchange64(&g_sk_found_bsc, 0);
	}

	start_lookup(now);
	return 0;
}

static int load_keys(uint64_t view, int view_id, sk_keys* out) {
	out->n = 0;
	if (!is_view_class(view, view_id))
		return 0;

	uint64_t dict = rr_u64(view + RR_OFF_VIEWDESC_DICT);
	int n = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, nullptr))
		return 0;

	for (int i = 0; i < n && out->n < SK_MAX_KEYS; ++i) {
		uint64_t e = entries + (uint64_t)i * RR_DICT_ENTRY_STRIDE;
		uint64_t key = rr_u64(e + RR_OFF_DICT_ENTRY_KEY);
		if (!PL(key) || !u_is(key, "String"))
			continue;

		if (u_string(key, out->key[out->n], SK_KEY_MAX) <= 0)
			continue;

		out->n++;
	}

	return out->n > 0;
}

static int has_key(const sk_keys* keys, const char* id) {
	for (int i = 0; i < keys->n; ++i) {
		if (!strcmp(keys->key[i], id))
			return 1;
	}

	return 0;
}

static uint8_t view_mask(uint64_t desc, int view_m, int view_f) {
	char id[SK_KEY_MAX];
	uint8_t ok = 0;
	if (u_string(rr_u64(desc + RR_OFF_ENUMITEM_ID), id, sizeof(id)) <= 0)
		return 0;

	if (view_m >= 0 && has_key(&g_sk_keys[view_m], id))
		ok |= 1;

	if (view_f >= 0 && has_key(&g_sk_keys[view_f], id))
		ok |= 2;

	return ok;
}

static void filter_list(sk_list* l, int view_m, int view_f) {
	int n = 0;
	for (int i = 0; i < l->n; ++i) {
		uint8_t ok = view_mask(l->ptr[i], view_m, view_f);
		if (!ok)
			continue;

		l->ptr[n] = l->ptr[i];
		l->ok[n] = ok;
		n++;
	}

	l->n = n;
}

static int read_enum_list(uint32_t off, int cat, sk_list* out) {
	out->n = 0;
	uint64_t en = rr_u64(g_sk_refs + off);
	if (!u_is(en, "Enum`1") && !u_is(en, "ReadOnlyEnum`1"))
		return 0;

	uint64_t list = rr_u64(en + RR_OFF_ENUM_ITEMS);
	uint64_t data = 0;
	int n = u_list(list, &data);
	if (n <= 0)
		return 0;

	if (n > RR_SK_MAX_ITEMS)
		n = RR_SK_MAX_ITEMS;

	for (int i = 0; i < n; ++i) {
		uint64_t d = rr_u64(data + (uint64_t)i * 8);
		if (!is_cat_class(d, cat) || rr_i32(d + RR_OFF_ENUMITEM_INDEX) != i)
			return 0;

		out->ptr[i] = d;
	}

	out->n = n;
	return 1;
}

static int desc_name(uint64_t d, char* out, size_t n) {
	out[0] = 0;
	return u_string(rr_u64(d + RR_OFF_ENUMITEM_ID), out, n) > 0;
}

static void sort_base_skins(sk_wbase* w) {
	for (int i = 1; i < w->nskins; ++i) {
		uint64_t p = w->skin[i];
		int idx = w->skin_index[i];
		int j = i - 1;
		for (; j >= 0 && w->skin_index[j] > idx; --j) {
			w->skin[j + 1] = w->skin[j];
			w->skin_index[j + 1] = w->skin_index[j];
		}

		w->skin[j + 1] = p;
		w->skin_index[j + 1] = idx;
	}
}

static int read_weapon_table() {
	g_sk_nbases = 0;
	uint64_t cfg = rr_u64(g_sk_computed + RR_OFF_COMPUTED_WEAPON_CONFIG);
	if (!u_is(cfg, "WeaponComputedConfig"))
		return 0;

	uint64_t dict = rr_u64(cfg + RR_OFF_WCFG_SKINS_BY_BASE);
	int n = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, nullptr))
		return 0;

	for (int i = 0; i < n && g_sk_nbases < RR_SK_MAX_BASES; ++i) {
		uint64_t e = entries + (uint64_t)i * RR_DICT_ENTRY_STRIDE;
		uint64_t key = rr_u64(e + RR_OFF_DICT_ENTRY_KEY);
		uint64_t val = rr_u64(e + RR_OFF_DICT_ENTRY_VALUE);
		if (!u_is(key, "WeaponBaseDescription"))
			continue;

		uint64_t hs = val;
		uint64_t w = rr_u64(val + RR_OFF_ROHASHSET_SET);
		if (u_is(w, "HashSet`1"))
			hs = w;
		else if (!u_is(hs, "HashSet`1"))
			continue;

		uint64_t slots = rr_u64(hs + RR_OFF_HASHSET_SLOTS);
		uint64_t sdata = 0;
		int alen = u_array(slots, &sdata);
		int last = rr_i32(hs + RR_OFF_HASHSET_LAST_INDEX);
		if (alen <= 0 || last <= 0)
			continue;

		if (last > alen)
			last = alen;

		sk_wbase* wb = &g_sk_wbase[g_sk_nbases];
		memset(wb, 0, sizeof(*wb));
		wb->base = key;
		wb->index = rr_i32(key + RR_OFF_ENUMITEM_INDEX);

		for (int j = 0; j < last && wb->nskins < RR_SK_MAX_BASE_SKINS; ++j) {
			uint64_t v = rr_u64(sdata + (uint64_t)j * RR_HASHSET_SLOT_STRIDE + RR_OFF_HASHSET_SLOT_VALUE);
			if (!u_is(v, "WeaponSkinDescription"))
				continue;

			wb->skin[wb->nskins] = v;
			wb->skin_index[wb->nskins] = rr_i32(v + RR_OFF_ENUMITEM_INDEX);
			wb->nskins++;
		}

		if (!wb->nskins)
			continue;

		sort_base_skins(wb);
		g_sk_nbases++;
	}

	for (int i = 1; i < g_sk_nbases; ++i) {
		sk_wbase t = g_sk_wbase[i];
		int j = i - 1;
		for (; j >= 0 && g_sk_wbase[j].index > t.index; --j)
			g_sk_wbase[j + 1] = g_sk_wbase[j];

		g_sk_wbase[j + 1] = t;
	}

	return g_sk_nbases > 0;
}

static void publish_lists() {
	char name[RR_SK_NAME_MAX];
	for (int c = 0; c < RR_SK_CATS; ++c) {
		for (int i = 0; i < g_sk_cat[c].n; ++i) {
			if (!desc_name(g_sk_cat[c].ptr[i], name, sizeof(name)))
				snprintf(name, sizeof(name), "#%d", i);

			memcpy(g_cfg.sk_names[c][i], name, sizeof(name));
		}

		g_cfg.sk_count[c] = g_sk_cat[c].n;
	}
}

static void publish_weapon_lists() {
	char name[RR_SK_NAME_MAX];
	for (int i = 0; i < g_sk_nbases; ++i) {
		if (!desc_name(g_sk_wbase[i].base, name, sizeof(name)))
			snprintf(name, sizeof(name), "base#%d", g_sk_wbase[i].index);

		memcpy(g_cfg.sk_wbase_names[i], name, sizeof(name));
		for (int j = 0; j < g_sk_wbase[i].nskins; ++j) {
			if (!desc_name(g_sk_wbase[i].skin[j], name, sizeof(name)))
				snprintf(name, sizeof(name), "skin#%d", g_sk_wbase[i].skin_index[j]);

			memcpy(g_cfg.sk_wskin_names[i][j], name, sizeof(name));
		}

		g_cfg.sk_wskin_count[i] = g_sk_wbase[i].nskins;
	}

	g_cfg.sk_wbase_count = g_sk_nbases;
}

static int ensure_lists(DWORD now) {
	if (g_sk_lists_ok)
		return 1;

	if (g_sk_lists_retry_at && now - g_sk_lists_retry_at < SK_LISTS_RETRY_MS)
		return 0;

	g_sk_lists_retry_at = now;
	for (int v = 0; v < SKV_WEAPONS; ++v) {
		if (!load_keys(rr_u64(g_sk_cvd + k_sk_view_offs[v]), v, &g_sk_keys[v]))
			return 0;
	}

	for (int c = 0; c < RR_SK_CATS; ++c) {
		if (!read_enum_list(k_sk_cats[c].refs_off, c, &g_sk_cat[c]))
			return 0;

		filter_list(&g_sk_cat[c], k_sk_cats[c].view_m, k_sk_cats[c].view_f);
	}

	publish_lists();
	g_sk_lists_ok = 1;
	return 1;
}

static void filter_weapon_table() {
	int n = 0;
	for (int i = 0; i < g_sk_nbases; ++i) {
		sk_wbase* wb = &g_sk_wbase[i];
		int m = 0;
		for (int j = 0; j < wb->nskins; ++j) {
			if (!view_mask(wb->skin[j], SKV_WEAPONS, -1))
				continue;

			wb->skin[m] = wb->skin[j];
			wb->skin_index[m] = wb->skin_index[j];
			m++;
		}

		wb->nskins = m;
		if (!m)
			continue;

		if (n != i)
			g_sk_wbase[n] = *wb;

		n++;
	}

	g_sk_nbases = n;
}

static int ensure_weapon_lists(DWORD now) {
	if (g_sk_wlists_ok && weapon_views_valid())
		return 1;

	g_sk_wlists_ok = 0;
	g_cfg.sk_wbase_count = 0;
	if (!ensure_weapon_views(now))
		return 0;

	if (g_sk_wlists_retry_at && now - g_sk_wlists_retry_at < SK_LISTS_RETRY_MS)
		return 0;

	g_sk_wlists_retry_at = now;
	if (!load_keys(rr_u64(g_sk_bsc + RR_OFF_BSC_WEAPON_SKIN_VIEWS), SKV_WEAPONS, &g_sk_keys[SKV_WEAPONS]))
		return 0;

	if (!read_weapon_table())
		return 0;

	filter_weapon_table();
	if (!g_sk_nbases)
		return 0;

	publish_weapon_lists();
	g_sk_wlists_ok = 1;
	return 1;
}

static void forget_character() {
	restore_role_patch();
	memset(&g_sk_b, 0, sizeof(g_sk_b));
	memset(g_sk_orig, 0, sizeof(g_sk_orig));
	memset(g_sk_written, 0, sizeof(g_sk_written));
	g_sk_w_orig = 0;
	g_sk_w_written = 0;
	g_sk_cur_base = -1;
	g_sk_burst_phase = 0;
	g_sk_pending_burst = 0;
	g_sk_ver_bounds = 0;
	g_sk_ver_lo = 0;
	g_sk_ver_hi = 0;
	g_sk_last_sig = 0;
}

static int prim_ref_ok(uint64_t prim) {
	return u_is(prim, "ReferenceData`1") ||
		u_is(prim, "NullablePrimitiveData`1") ||
		u_is(prim, "PrimitiveData`1");
}

static int prim_int_ok(uint64_t prim) {
	return u_is(prim, "IntData") || u_is(prim, "PrimitiveData`1");
}

static int prim_bool_ok(uint64_t prim) {
	return u_is(prim, "BoolData") || u_is(prim, "PrimitiveData`1");
}

static void restore_role_patch() {
	uint8_t v = 0;
	if (PL(g_sk_role_patched) && u_is(g_sk_role_patched, "PlayerRoleDescription") &&
		rr_read(g_sk_role_patched + RR_OFF_ROLE_MASK_BY_CUSTOMIZATION, &v, 1) && v == 1)
		rr_write(g_sk_role_patched + RR_OFF_ROLE_MASK_BY_CUSTOMIZATION, &g_sk_role_patch_orig, 1);

	g_sk_role_patched = 0;
}

static void apply_mask_visibility(int want) {
	static const uint8_t one = 1;
	uint8_t v = 0;
	if (!want) {
		restore_role_patch();
		return;
	}

	uint64_t role = PL(g_sk_b.role_ref) ? rr_u64(g_sk_b.role_ref + RR_OFF_PRIM_VALUE_REF) : 0;
	if (!u_is(role, "PlayerRoleDescription"))
		role = 0;

	if (g_sk_role_patched && g_sk_role_patched != role)
		restore_role_patch();

	if (role && !g_sk_role_patched && rr_read(role + RR_OFF_ROLE_MASK_BY_CUSTOMIZATION, &v, 1) && v == 0) {
		g_sk_role_patch_orig = v;
		if (rr_write(role + RR_OFF_ROLE_MASK_BY_CUSTOMIZATION, &one, 1))
			g_sk_role_patched = role;
	}
}

static int read_int_bounds(uint64_t prim, int32_t* lo, int32_t* hi) {
	*lo = 0;
	*hi = 0;
	uint64_t ser = rr_u64(prim + RR_OFF_PRIM_SERIALIZER);
	if (!u_is(ser, "IntPrimitiveSerializer"))
		return 0;

	int32_t a = rr_i32(ser + RR_OFF_BOUNDED_MIN);
	if (!g_mem_ok)
		return 0;

	int32_t b = rr_i32(ser + RR_OFF_BOUNDED_MAX);
	if (!g_mem_ok || a >= b || (int64_t)b - (int64_t)a > SK_VER_RANGE_MAX)
		return 0;

	*lo = a;
	*hi = b;
	return 1;
}

static int ver_alt(int32_t base, int32_t* out) {
	if (!g_sk_ver_bounds || base < g_sk_ver_lo || base > g_sk_ver_hi)
		return 0;

	*out = base < g_sk_ver_hi ? base + 1 : g_sk_ver_lo;
	return 1;
}

static void bind_trace(const char* stage, uint64_t obj) {
	static DWORD last_at;
	static uint64_t last_obj;
	static const char* last_stage;
	char name[96];
	DWORD now = GetTickCount();
	if (stage == last_stage && obj == last_obj && now - last_at < 5000)
		return;

	last_at = now;
	last_obj = obj;
	last_stage = stage;
	name[0] = 0;
	if (PL(obj))
		u_class_name(u_klass(obj), name, sizeof(name));

}

static int any_selection() {
	if (g_cfg.sk_weapon_on)
		return 1;

	if (!g_cfg.sk_on)
		return 0;

	for (int c = 0; c < RR_SK_CATS; ++c) {
		int* slot = config_skin_category_slot(&g_cfg, c);
		if (slot && *slot > 0)
			return 1;
	}

	return 0;
}

static int bind_character() {
	uint64_t lp = rr_local_player();
	if (!u_is(lp, "BattleCharacterModel")) {
		if (g_sk_b.chr)
			forget_character();

		bind_trace("local", lp);
		return 0;
	}

	if (lp == g_sk_b.chr && u_is(g_sk_b.cust, "CustomizationData") &&
		prim_int_ok(g_sk_b.ver) && prim_ref_ok(g_sk_b.wskin))
		return 1;

	forget_character();
	uint64_t data = rr_u64(lp + RR_OFF_CHAR_DATA);
	if (!u_is(data, "BattleCharacterData")) {
		bind_trace("data", data);
		return 0;
	}

	uint64_t common = rr_u64(data + RR_OFF_DATA_COMMON);
	if (!u_is(common, "BattleCharacterCommonData")) {
		bind_trace("common", common);
		return 0;
	}

	uint64_t cust = rr_u64(common + RR_OFF_COMMON_CUSTOMIZATION);
	uint64_t ver = rr_u64(common + RR_OFF_COMMON_CUSTOM_VERSION);
	uint64_t wsk = rr_u64(common + RR_OFF_COMMON_WEAPON_SKIN);

	uint64_t m = rr_u64(lp + RR_OFF_CHAR_CUSTOM_MODEL);
	if (u_is(m, "CustomizationModel")) {
		uint64_t d = rr_u64(m + RR_OFF_MODEL_DATA);
		if (u_is(d, "CustomizationData")) {
			if (d != cust) {
			}

			cust = d;
		}
	}

	m = rr_u64(lp + RR_OFF_CHAR_CUSTOM_VERSION_MODEL);
	if (u_is(m, "CustomizationVersionModel")) {
		uint64_t d = rr_u64(m + RR_OFF_MODEL_DATA);
		if (prim_int_ok(d)) {
			if (d != ver) {
			}

			ver = d;
		}
	}

	m = rr_u64(lp + RR_OFF_CHAR_WEAPON_SKIN_MODEL);
	if (u_is(m, "PrimitiveModel`1")) {
		uint64_t d = rr_u64(m + RR_OFF_MODEL_DATA);
		if (prim_ref_ok(d)) {
			if (d != wsk) {
			}

			wsk = d;
		}
	}

	if (!u_is(cust, "CustomizationData")) {
		bind_trace("customization", cust);
		return 0;
	}

	if (!prim_int_ok(ver)) {
		bind_trace("version", ver);
		return 0;
	}

	if (!prim_ref_ok(wsk)) {
		bind_trace("weaponskin", wsk);
		return 0;
	}

	uint64_t sex = rr_u64(rr_u64(cust + RR_OFF_CUST_SEX) + RR_OFF_PRIM_VALUE_REF);
	if (!u_is(sex, "CharacterSexDescription")) {
		bind_trace("sexprim", rr_u64(cust + RR_OFF_CUST_SEX));
		bind_trace("sex", sex);
		if (!g_sk_layout_warned) {
			g_sk_layout_warned = 1;
		}

		return 0;
	}

	g_sk_b.chr = lp;
	g_sk_b.cust = cust;
	g_sk_b.ver = ver;
	g_sk_b.wskin = wsk;
	g_sk_b.showmask = rr_u64(cust + RR_OFF_CUST_SHOW_MASK);
	if (!prim_bool_ok(g_sk_b.showmask))
		g_sk_b.showmask = 0;

	g_sk_b.role_ref = rr_u64(common + RR_OFF_COMMON_ROLE);
	if (!u_is(g_sk_b.role_ref, "ReferenceData`1"))
		g_sk_b.role_ref = 0;

	g_sk_ver_bounds = read_int_bounds(ver, &g_sk_ver_lo, &g_sk_ver_hi);
	g_sk_base_version = rr_i32(ver + RR_OFF_PRIM_VALUE_INT);
	if (g_sk_ver_bounds && (g_sk_base_version < g_sk_ver_lo || g_sk_base_version > g_sk_ver_hi)) {
		int32_t fixed = g_sk_base_version < g_sk_ver_lo ? g_sk_ver_lo : g_sk_ver_hi;
		if (rr_write(ver + RR_OFF_PRIM_VALUE_INT, &fixed, sizeof(fixed)))
			g_sk_base_version = fixed;
	}

	g_sk_burst_phase = 0;
	g_sk_just_bound = 1;
	return 1;
}

static int apply_field(uint32_t off, int cat, uint64_t desired, uint64_t* orig, uint64_t* written) {
	if (!off)
		return 0;

	uint64_t prim = rr_u64(g_sk_b.cust + off);
	if (!prim_ref_ok(prim)) {
		bind_trace("field", prim);
		return 0;
	}

	uint64_t v = rr_u64(prim + RR_OFF_PRIM_VALUE_REF);
	if (v && !is_cat_class(v, cat))
		return 0;

	if (desired) {
		if (v == desired)
			return 0;

		if (v != *written)
			*orig = v;

		if (!rr_write(prim + RR_OFF_PRIM_VALUE_REF, &desired, sizeof(desired)))
			return 0;

		*written = desired;
		return 1;
	}

	if (*written) {
		int changed = 0;
		if (v == *written)
			changed = rr_write(prim + RR_OFF_PRIM_VALUE_REF, orig, sizeof(*orig)) ? 1 : 0;

		*written = 0;
		return changed;
	}

	return 0;
}

static void bump_version() {
	int32_t n = 0;
	if (!ver_alt(rr_i32(g_sk_b.ver + RR_OFF_PRIM_VALUE_INT), &n))
		return;

	rr_write(g_sk_b.ver + RR_OFF_PRIM_VALUE_INT, &n, sizeof(n));
}

static int base_of_skin(uint64_t skin) {
	if (!PL(skin))
		return -1;

	for (int i = 0; i < g_sk_nbases; ++i) {
		for (int j = 0; j < g_sk_wbase[i].nskins; ++j) {
			if (g_sk_wbase[i].skin[j] == skin)
				return i;
		}
	}

	return -1;
}

static uint64_t selection_sig() {
	uint64_t sig = 0x9E3779B97F4A7C15ULL;
	for (int c = 0; c < RR_SK_CATS; ++c) {
		int* slot = config_skin_category_slot(&g_cfg, c);
		int sel = (g_cfg.sk_on && slot) ? *slot : 0;
		uint64_t desired = (sel > 0 && sel <= g_sk_cat[c].n) ? g_sk_cat[c].ptr[sel - 1] : 0;
		sig = (sig ^ desired ^ (uint64_t)c) * 0x100000001B3ULL;
	}

	return sig;
}

static int apply_character() {
	for (int c = 0; c < RR_SK_CATS; ++c) {
		int* slot = config_skin_category_slot(&g_cfg, c);
		int sel = (g_cfg.sk_on && slot) ? *slot : 0;
		uint64_t desired = 0;
		uint8_t ok = 0;
		if (sel > 0 && sel <= g_sk_cat[c].n) {
			desired = g_sk_cat[c].ptr[sel - 1];
			ok = g_sk_cat[c].ok[sel - 1];
		}

		apply_field(k_sk_cats[c].field_m, c, (ok & 1) ? desired : 0, &g_sk_orig[c][0], &g_sk_written[c][0]);
		apply_field(k_sk_cats[c].field_f, c, (ok & 2) ? desired : 0, &g_sk_orig[c][1], &g_sk_written[c][1]);
	}

	uint64_t sig = selection_sig();
	if (g_sk_just_bound) {
		g_sk_just_bound = 0;
		g_sk_last_sig = any_selection() ? 0 : sig;
	}

	if (sig == g_sk_last_sig)
		return 0;

	g_sk_last_sig = sig;
	return 1;
}

static int any_written() {
	for (int c = 0; c < RR_SK_CATS; ++c) {
		if (g_sk_written[c][0] || g_sk_written[c][1])
			return 1;
	}

	return 0;
}

static void sync_version(DWORD now, int changed, int dialog_open) {
	int32_t v = 0;
	if (dialog_open) {
		if (changed)
			g_sk_pending_burst = 1;

		changed = 0;
	} else if (g_sk_pending_burst) {
		g_sk_pending_burst = 0;
		changed = 1;
	}

	if (changed) {
		g_sk_burst_phase = 1;
		g_sk_burst_at = now;
	}

	if (!g_sk_burst_phase) {
		v = rr_i32(g_sk_b.ver + RR_OFF_PRIM_VALUE_INT);
		if (v != g_sk_base_version) {
			g_sk_base_version = v;
			if (any_written()) {
				if (dialog_open) {
					g_sk_pending_burst = 1;
				} else {
					g_sk_burst_phase = 1;
					g_sk_burst_at = now;
				}
			}
		}

		if (!g_sk_burst_phase)
			return;
	}

	if (g_sk_burst_phase == 1 && now - g_sk_burst_at >= SK_BURST_MS) {
		g_sk_burst_phase = 2;
		g_sk_burst_at = now;
	} else if (g_sk_burst_phase == 2 && now - g_sk_burst_at >= SK_BURST_MS) {
		g_sk_burst_phase = 0;
		return;
	}

	if (g_sk_burst_phase == 1) {
		if (!ver_alt(g_sk_base_version, &v)) {
			g_sk_burst_phase = 0;
			return;
		}
	} else {
		v = g_sk_base_version;
	}

	rr_write(g_sk_b.ver + RR_OFF_PRIM_VALUE_INT, &v, sizeof(v));
}

static int apply_weapon() {
	uint64_t v = rr_u64(g_sk_b.wskin + RR_OFF_PRIM_VALUE_REF);
	if (v && !u_is(v, "WeaponSkinDescription"))
		return 0;

	if (!g_sk_w_written || v != g_sk_w_written) {
		g_sk_w_orig = v;
		g_sk_cur_base = base_of_skin(v);
	}

	g_cfg.sk_cur_base = g_sk_cur_base;
	uint64_t desired = 0;
	if (g_cfg.sk_weapon_on && g_sk_cur_base >= 0) {
		int* slot = config_skin_weapon_slot(&g_cfg, g_sk_cur_base);
		if (slot && *slot > 0 && *slot <= g_sk_wbase[g_sk_cur_base].nskins)
			desired = g_sk_wbase[g_sk_cur_base].skin[*slot - 1];
	}

	if (desired) {
		if (v == desired)
			return 0;

		if (!rr_write(g_sk_b.wskin + RR_OFF_PRIM_VALUE_REF, &desired, sizeof(desired)))
			return 0;

		g_sk_w_written = desired;
		return 1;
	}

	if (g_sk_w_written) {
		int changed = 0;
		if (v == g_sk_w_written)
			changed = rr_write(g_sk_b.wskin + RR_OFF_PRIM_VALUE_REF, &g_sk_w_orig, sizeof(g_sk_w_orig)) ? 1 : 0;

		g_sk_w_written = 0;
		return changed;
	}

	return 0;
}

void sk_tick(DWORD now) {
	if (!g_sk_burst_phase && now - g_sk_last_tick < SK_TICK_MS)
		return;

	g_sk_last_tick = now;
	if (!g_rr_pid)
		return;

	if (!ensure_refs(now) || !ensure_views(now)) {
		g_sk_lists_ok = 0;
		return;
	}

	if (!ensure_lists(now))
		return;

	if (!bind_character()) {
		g_cfg.sk_cur_base = -1;
		return;
	}

	int changed = apply_character();
	apply_mask_visibility(g_sk_written[SK_CAT_MASK][0] || g_sk_written[SK_CAT_MASK][1]);
	if (ensure_weapon_lists(now)) {
		if (apply_weapon())
			changed = 1;
	} else {
		g_cfg.sk_cur_base = -1;
	}

	sync_version(now, changed, ul_customization_busy());
}

void sk_reset() {
	if (!PL(g_sk_b.chr) || !u_is(g_sk_b.cust, "CustomizationData")) {
		forget_character();
		return;
	}

	int dirty = 0;
	for (int c = 0; c < RR_SK_CATS; ++c) {
		dirty |= apply_field(k_sk_cats[c].field_m, c, 0, &g_sk_orig[c][0], &g_sk_written[c][0]);
		dirty |= apply_field(k_sk_cats[c].field_f, c, 0, &g_sk_orig[c][1], &g_sk_written[c][1]);
	}

	if (dirty)
		bump_version();

	if (g_sk_w_written && prim_ref_ok(g_sk_b.wskin)) {
		uint64_t v = rr_u64(g_sk_b.wskin + RR_OFF_PRIM_VALUE_REF);
		if (v == g_sk_w_written)
			rr_write(g_sk_b.wskin + RR_OFF_PRIM_VALUE_REF, &g_sk_w_orig, sizeof(g_sk_w_orig));

		g_sk_w_written = 0;
	}

	forget_character();
}

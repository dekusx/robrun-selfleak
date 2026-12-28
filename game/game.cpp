#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "config/config.hpp"
#include "game/cham-coherence.hpp"
#include "game/cham-model.hpp"
#include "game/game.hpp"
#include "game/hiding.hpp"
#include "game/plots.hpp"
#include "game/pose-gate.hpp"
#include "game/rig-map.hpp"
#include "game/shey-collect.hpp"
#include "game/shey-price.hpp"
#include "game/world-marker-select.hpp"
#include "math/math.hpp"
#include "mem/mem.hpp"
#include "sdk/obf-map.hpp"
#include "sdk/offsets.hpp"
#include "sdk/sdk-offsets.hpp"
#include "sdk/sdk.hpp"
#include "sdk/typeinfo.hpp"

static void dlog(const char* fmt, ...) {
	(void)fmt;
}

void rr_dlog(const char* fmt, ...) {
	(void)fmt;
}

#if RR_OFF_POS_Y != RR_OFF_POS_X + 4 || RR_OFF_POS_Z != RR_OFF_POS_X + 8 || \
	RR_OFF_INTERACT_POS_Y != RR_OFF_INTERACT_POS_X + 4 || \
	RR_OFF_INTERACT_POS_Z != RR_OFF_INTERACT_POS_X + 8
#error Position fields are no longer contiguous; update the position reader.
#endif

#define RR_OFF_PRIM_VALUE     0x18u
#define RR_OFF_REF_VALUE      0x18u
#define RR_OFF_DESC_NAME      0x10u
#define RR_OFF_ENTITY_SIM     0x20u
#define TR_READ_LEN           (RR_OFF_CTM_ROLL + 4u - RR_OFF_CTM_X)
#define XF_THREADS            8
#define BATCH_MAX             64
#define RR_ROOT_CHAIN_MAX     16
#define MAX_HITS              64
#define MAX_CANDS             16
#define RR_AIM_CAM_ITEMS      15
#define SCAN_THREADS          8
#define MOTION_SLOTS          96
#define RR_MAX_VEHICLES       128
#define RR_VEHICLE_POSE_DEPTH 8
#define RR_MAX_LOOT           192
#define RR_MAX_WORLD_MARKERS  512
#define RR_DICT_ROWS_CAP      0x18000u
#define RR_ROSTER_PERIOD_MS   500
#define RR_UNITY_GOM_RVA      0x2277BB8u
#define RR_MAX_REGIONS        32768
#define RR_MAX_HEAP           512
#define SCAN_BUDGET_MS        3000
#define GRAPH_QUEUE           16384
#define GRAPH_SEEN            32768
#define HIT_SCAN_BUDGET_MS    1500
#define HIT_SLICE_BYTES       0x2000000ULL
#define HIT_MAX_SLICES        2048
#define RESOLVE_HINT_SPAN     0x4000000ULL
#define DMG_TRACKS            64
#define FC_CHILD_MAX          8
#define RR_OFF_TPF_DAMPING    0x28u
#define RR_OFF_TPF_SHOULDER   0x34u
#define RR_OFF_TPF_ARM        0x40u
#define RR_OFF_TPF_DISTANCE   0x48u
#define RR_OFF_TPF_FILTER     0x4Cu
#define RR_OFF_CFG_CAM_STAND  0x30u
#define RR_TRIPOD_SIZE        0x18u
#define RR_TRIPOD_PAIR_SIZE   0x30u
#define RR_OFF_AIM_CAM_STAND  0x20u
#define RR_OFF_AIM_CAM_CROUCH 0x38u
#define RR_MAX_RIDERS         32
#define RR_RIDER_MEMORY_MS    180000

static void ensure_winmm() {
	static volatile LONG loaded = 0;
	if (InterlockedCompareExchange(&loaded, 0, 0) == 2)
		return;

	if (InterlockedCompareExchange(&loaded, 1, 0) == 0) {
		LoadLibraryW(L"winmm.dll");
		InterlockedExchange(&loaded, 2);
	}

	while (InterlockedCompareExchange(&loaded, 0, 0) != 2)
		Sleep(0);
}

static uint32_t g_saved_pid = 0;
static uint64_t g_saved_world = 0;
static uint64_t g_k_world = 0;
static uint64_t g_world = 0;
static volatile LONG g_snapshot_players = 0;
static volatile LONG g_snapshot_camera = 0;
static volatile LONG g_snapshot_noted = 0;

void game_note_snapshot(int players, int camera_valid) {
	InterlockedExchange(&g_snapshot_players, players);
	InterlockedExchange(&g_snapshot_camera, camera_valid ? 1 : 0);
	InterlockedExchange(&g_snapshot_noted, static_cast<LONG>(GetTickCount()));
}

static uint64_t g_battle = 0;
static uint64_t g_battle_model = 0;
static uint64_t g_views_updater = 0;
static volatile LONG64 g_time_model = 0;
static volatile LONG64 g_time_world = 0;
static volatile LONG g_tick_period = 0;
static volatile LONG g_ex_count = 0;
static int g_pose_clock_changed = 0;
static int g_pose_diag_enabled = 0;
static rr_pose_diag g_pose_diag{};

void game_pose_diag_enable() {
	memset(&g_pose_diag, 0, sizeof(g_pose_diag));
	g_pose_diag_enabled = 1;
}

rr_pose_diag game_pose_diag_results() {
	return g_pose_diag;
}

static uint64_t g_aim_updater = 0;
static uint64_t g_hits[MAX_HITS];
static volatile LONG g_nhits = 0;
static uint64_t g_cands[MAX_CANDS];
static int g_ncands = 0;
static CRITICAL_SECTION g_resolve_cs;
static volatile LONG g_resolve_cs_state = 0;

static void resolve_lock() {
	if (InterlockedCompareExchange(&g_resolve_cs_state, 1, 0) == 0) {
		InitializeCriticalSection(&g_resolve_cs);
		InterlockedExchange(&g_resolve_cs_state, 2);
	}

	while (InterlockedCompareExchange(&g_resolve_cs_state, 2, 2) != 2)
		Sleep(0);

	EnterCriticalSection(&g_resolve_cs);
}

static void resolve_unlock() {
	LeaveCriticalSection(&g_resolve_cs);
}

static struct {
	char name[24];
	volatile LONG attempt;
	volatile LONG hits;
	volatile LONG cands;
	volatile LONG slice;
	volatile LONG slices;
	volatile LONG busy;
	volatile LONG fields;
} g_resolve_progress;

int rr_resolve_progress(char* out, size_t n) {
	if (!out || n == 0)
		return 0;

	out[0] = 0;
	if (!g_resolve_progress.name[0])
		return 0;

	snprintf(out, n, "%s%s a%ld h%ld c%ld f%ld s%ld/%ld", g_resolve_progress.name,
		InterlockedCompareExchange(&g_resolve_progress.busy, 0, 0) ? "*" : "",
		static_cast<long>(g_resolve_progress.attempt), static_cast<long>(g_resolve_progress.hits),
		static_cast<long>(g_resolve_progress.cands), static_cast<long>(g_resolve_progress.fields),
		static_cast<long>(g_resolve_progress.slice), static_cast<long>(g_resolve_progress.slices));
	return 1;
}

static uint64_t g_party_members = 0;
static DWORD g_party_members_at = 0;
static rr_tripod_desc g_aim_tripods[RR_AIM_CAM_ITEMS * 2];
static volatile LONG g_naim_tripods = 0;
static DWORD g_aim_tripods_at = 0;
static int g_batch_state = 0;

static uint64_t g_name_lo = 0x13800000000ULL;
static uint64_t g_name_hi = 0x13A00000000ULL;
static uint64_t g_inst_lo = 0x13A00000000ULL;
static uint64_t g_inst_hi = 0x13E00000000ULL;
static uint64_t g_module = 0;
static uint64_t g_cam_obj = 0;
static uint64_t g_k_cam = 0;
static uint64_t g_k_char = 0;
static uint64_t g_k_entry = 0;
static uint64_t g_entry_inst = 0;
static int64_t g_min_ts = 0;
static int g_min_ts_ok = 0;
static float g_fov = 60.0f;
static DWORD g_last_scan = 0;
static uint64_t g_anchor = 0;
static char g_status[256] = "idle";

struct mesh_trs {
	float p[4];
	float q[4];
	float s[4];
};

struct ent_cache {
	uint64_t obj;
	uint64_t tr;
	uint64_t skel;
	uint64_t health_addr;
	uint64_t max_health_addr;
	rr_v3 hidden_pos;
	rr_v3 hidden_anchor;
	int hidden_in_object;
	uint64_t mesh_h;
	int mesh_idx[5];
	uint64_t mesh_native[5];
	int mesh_first;
	int mesh_span;
	int cham_idx[RR_CHAM_BONES];
	uint64_t cham_native[RR_CHAM_BONES];
	int cham_ready;
	DWORD mesh_view_at;
	uint64_t root_h;
	uint64_t root_native;
	uint64_t root_trs_addr;
	uint64_t root_par_addr;
	uint64_t root_ptr_addr;
	int root_idx;
	int root_chain_len;
	int root_chain[RR_ROOT_CHAIN_MAX];
	int32_t id;
	int crouch;
	int local;
	int inveh;
	int vehicle_id;
	int dead;
	int downed;
	float dist;
	char role[20];
	char clan_tag[64];
	char weapon[20];
	char veh[20];
	char name[RR_NAME_MAX];
	long long public_id;
};

struct motion_state {
	uint64_t obj;
	DWORD t;
	int ok;
	uint64_t cham_root;
	DWORD cham_time;
	rr_v3 cham_origin;
	float cham_skin[RR_CHAM_BONES][12];
	uint64_t mesh_h;
	uint64_t mesh_head;
	DWORD mesh_time;
	int mesh_valid;
	int mesh_cham_valid;
	int mesh_cham_ready;
	int mesh_nbones;
	int mesh_full_rig;
	int mesh_group[4];
	float diag_quat[2][3][4];
	int diag_quat_count;
	float diag_rotation_history[3][8][4];
	int diag_rotation_count;
	float cham_yaw;
	unsigned cham_hold_since;
	int cham_hold_pending;
	rr_v3 mesh_origin;
	float mesh_bone[RR_MAX_BONES][3];
	rr_v3 mesh_feet;
	rr_v3 mesh_top;
	rr_v3 pub_pos;
	rr_v3 pub_top;
	DWORD pub_time;
	int pub_valid;
	rr_v3 prev_pos;
	DWORD prev_time;
	int prev_valid;
	rr_v3 hold_pos;
	float hold_yaw;
	DWORD hold_at;
	int hold_valid;
	float vel_x;
	float vel_z;
	int vel_ok;
	rr_pose_gate arm_gate[2];
	rr_pose_gate torso_gate;
	rr_pose_gate head_gate;
	mesh_trs torso_trs[4];
	mesh_trs head_trs[RR_RIG_L_ARM_0_JNT - RR_RIG_M_HEAD_1_JNT];
	mesh_trs arm_trs[RR_RIG_R_ARMTWIST_JNT - RR_RIG_L_ARM_0_JNT + 1];
};

static motion_state g_motion[MOTION_SLOTS];

static motion_state* motion_slot(uint64_t obj) {
	int free_i = -1;
	for (int i = 0; i < MOTION_SLOTS; i++) {
		if (g_motion[i].ok && g_motion[i].obj == obj)
			return &g_motion[i];

		if (!g_motion[i].ok && free_i < 0)
			free_i = i;
	}

	if (free_i < 0) {
		free_i = 0;
		for (int i = 1; i < MOTION_SLOTS; i++) {
			if (g_motion[i].t < g_motion[free_i].t)
				free_i = i;
		}
	}

	memset(&g_motion[free_i], 0, sizeof(motion_state));
	g_motion[free_i].obj = obj;
	return &g_motion[free_i];
}

static ent_cache g_cache[RR_MAX_PLAYERS];
static ent_cache g_stage[RR_MAX_PLAYERS];

struct veh_cache {
	uint64_t obj;
	uint64_t klass;
	uint64_t tr;
	uint64_t marker_transform;
	uint64_t marker_native;
	uint64_t marker_h;
	uint64_t render_trs[RR_VEHICLE_POSE_DEPTH];
	int render_depth;
	uint64_t render_transform;
	uint64_t render_native;
	uint64_t render_hierarchy;
	int render_index;
	DWORD render_view_at;
	int32_t id;
	int kind;
	int occupants;
	int occupants_known;
	int marker_idx;
	char name[RR_NAME_MAX];
	char role[20];
	uint64_t driver_obj;
	float speed;
	int engine;
	int unowned;
	int rented;
};

static veh_cache g_vehicles[RR_MAX_VEHICLES];
static veh_cache g_vehicles_stage[RR_MAX_VEHICLES];
static int g_nvehicles = 0;
static volatile LONG g_any_seated = 0;
static volatile LONG g_rider_count = 0;
static volatile LONG g_mesh_views_seen = 0;
static volatile LONG64 g_recoil_model = 0;
static volatile LONG64 g_recoil_updater = 0;
static volatile LONG64 g_battle_updater = 0;
static volatile LONG64 g_city_input_updater = 0;
static uint64_t g_vehicle_world = 0;
static unsigned g_vehicle_generation = 0;

uint64_t rr_battle_updater() {
	return static_cast<uint64_t>(InterlockedCompareExchange64(&g_battle_updater, 0, 0));
}

struct loot_cache {
	int32_t id;
	int kind;
	int rarity;
	int group;
	int cat;
	int price;
	int extra;
	rr_v3 pos;
	char name[RR_NAME_MAX];
	char icon[32];
	uint64_t obj;
	uint64_t pos_addr;
	uint64_t flag_addr;
	uint64_t desc;
	uint64_t loot;
	uint64_t inv;
	DWORD shey_at;
	int shey_source;
};

static loot_cache g_loot[2][RR_MAX_LOOT];
static int g_nloot[2];
static uint64_t g_loot_world[2];
static DWORD g_loot_stamp[2];
static loot_cache g_world_markers[RR_MAX_WORLD_MARKERS];
static int g_nworld_markers = 0;
static uint64_t g_markers_world = 0;
static DWORD g_markers_stamp = 0;
static rr_plot_info g_plot_infos[RR_PLOT_MAX_INFOS];
static int g_nplot_infos = 0;
static int g_plot_decoder_points[RR_PLOT_MAX_DECODERS];
static int g_plot_ndecoders = 0;
static SRWLOCK shey_esp_lock = SRWLOCK_INIT;
static volatile LONG shey_esp_started = 0;

static int dict_rows(uint64_t entries, int n, int stride, uint8_t* buf, size_t cap) {
	if (!PL(entries) || n <= 0 || stride <= 0 || !buf || !cap)
		return 0;

	if (static_cast<size_t>(n) * static_cast<size_t>(stride) > cap)
		n = static_cast<int>(cap / static_cast<size_t>(stride));

	size_t bytes = static_cast<size_t>(n) * static_cast<size_t>(stride);
	if (!n)
		return 0;

	size_t off = 0;
	while (off < bytes) {
		size_t chunk = bytes - off > 0x10000 ? 0x10000 : bytes - off;
		if (!rr_read(entries + off, buf + off, chunk))
			return 0;

		off += chunk;
	}

	return n;
}

static uint8_t g_rows_veh[RR_DICT_ROWS_CAP];
static volatile LONG g_snap_ms = 0;
static volatile LONG g_snap_xf_ms = 0;
static volatile LONG g_snap_calls = 0;
static volatile LONG g_snap_graced = 0;
static volatile LONG g_snap_batches = 0;
static volatile LONG g_snap_players = 0;
static int g_ncache = 0;
static int g_stage_n = 0;
static CRITICAL_SECTION g_cache_cs;
static int g_cs_ready = 0;
static volatile LONG g_worker_started = 0;
static CRITICAL_SECTION g_roster_cs;
static volatile LONG g_roster_started = 0;
static volatile LONG g_roster_stamp = 0;
static volatile LONG g_roster_count = -1;

static void locks_init() {
	ensure_winmm();
	if (g_cs_ready)
		return;

	InitializeCriticalSection(&g_cache_cs);
	InitializeCriticalSection(&g_roster_cs);
	g_cs_ready = 1;
}

static rr_hide_object g_hide_objects[RR_MAX_HIDE_OBJECTS];
static rr_hide_snapshot g_hide_snapshot;
static int g_nhide_objects = 0;
static uint64_t g_hide_world = 0;
static DWORD g_hide_stamp = 0;

static void set_status(const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(g_status, sizeof(g_status), fmt, ap);
	va_end(ap);
}

void game_status(char* out, size_t n) {
	if (!out || !n)
		return;

	LONG period = InterlockedCompareExchange(&g_tick_period, 0, 0);
	LONG stamp = InterlockedCompareExchange(&g_roster_stamp, 0, 0);
	LONG roster = InterlockedCompareExchange(&g_roster_count, 0, 0);
	char age[48];
	if (stamp)
		snprintf(age, sizeof(age), " roster=%ld/%lums", roster, static_cast<unsigned long>(GetTickCount() - static_cast<DWORD>(stamp)));
	else
		snprintf(age, sizeof(age), " roster=never");

	char snap[96];
	snprintf(snap, sizeof(snap), " snap=%ld/%ldms calls=%ld batches=%ld graced=%ld players=%ld",
		InterlockedCompareExchange(&g_snap_ms, 0, 0), InterlockedCompareExchange(&g_snap_xf_ms, 0, 0),
		InterlockedCompareExchange(&g_snap_calls, 0, 0), InterlockedCompareExchange(&g_snap_batches, 0, 0),
		InterlockedCompareExchange(&g_snap_graced, 0, 0), InterlockedCompareExchange(&g_snap_players, 0, 0));

	if (period > 0)
		snprintf(out, n, "%s%s tick=%ldms%s", g_status, age, period, snap);
	else
		snprintf(out, n, "%s%s timing=unavailable%s", g_status, age, snap);
}

static int rr_cstr(uint64_t addr, char* out, int cap) {
	if (!out || cap <= 1)
		return 0;

	int i = 0;
	for (; i < cap - 1; ++i) {
		char ch = 0;
		if (!rr_read(addr + static_cast<uint64_t>(i), &ch, 1))
			break;

		out[i] = ch;
		if (!ch)
			return i;
	}

	out[i] = 0;
	return i;
}

static uint64_t resolve_class(const char* name);

int game_dump_class(const char* name, FILE* f) {
	if (!f || !name)
		return 0;

	uint64_t cls = resolve_class(name);
	if (!PL(cls)) {
		fprintf(f, "== %s: NOT FOUND\n", name);
		return 0;
	}

	char cname[160] = {};
	rr_cstr(rr_u64(cls + U_CLASS_NAME), cname, sizeof(cname));
	uint64_t fields = rr_u64(cls + 0x80);
	uint64_t statics = rr_u64(cls + U_CLASS_STATIC);
	unsigned c120 = rr_u32(cls + 0x120) & 0xFFFFu;
	unsigned c124 = rr_u32(cls + 0x124) & 0xFFFFu;
	fprintf(f, "== %s cls=0x%llX name='%s' statics=0x%llX fields=0x%llX methods@120=%u fields@124=%u\n",
		name, static_cast<unsigned long long>(cls), cname, static_cast<unsigned long long>(statics),
		static_cast<unsigned long long>(fields), c120, c124);
	if (!PL(fields))
		return 0;

	int max_fields = static_cast<int>(c124);
	if (max_fields <= 0 || max_fields > 1024)
		max_fields = 1024;

	int written = 0;
	for (int i = 0; i < max_fields; ++i) {
		uint64_t fi = fields + static_cast<uint64_t>(i) * 0x20;
		uint64_t np = rr_u64(fi);
		if (!PL(np))
			break;

		char fn[160] = {};
		if (rr_cstr(np, fn, sizeof(fn)) <= 0)
			break;

		unsigned char c0 = static_cast<unsigned char>(fn[0]);
		if (c0 < 0x20 || c0 > 0x7E)
			break;

		int32_t off = static_cast<int32_t>(rr_u32(fi + 0x18));
		fprintf(f, "   %-52s 0x%X\n", fn, static_cast<unsigned>(off));
		++written;
	}

	fprintf(f, "   (%d fields)\n", written);
	return written;
}

static int rr_scan_module_ptr(uint64_t value, uint32_t* rva_out) {
	uint64_t base = g_module;
	if (!PL(base) || !PL(value))
		return 0;

	uint8_t dos[0x40];
	if (!rr_read(base, dos, sizeof(dos)))
		return 0;

	int32_t e_lfanew = 0;
	memcpy(&e_lfanew, dos + 0x3C, 4);
	if (e_lfanew <= 0 || e_lfanew > 0x1000)
		return 0;

	uint32_t sig = 0;
	if (!rr_read(base + static_cast<uint64_t>(e_lfanew), &sig, 4) || sig != 0x00004550u)
		return 0;

	uint16_t nsec = 0;
	uint16_t optsz = 0;
	rr_read(base + static_cast<uint64_t>(e_lfanew) + 6, &nsec, 2);
	rr_read(base + static_cast<uint64_t>(e_lfanew) + 0x14, &optsz, 2);
	uint64_t sec = base + static_cast<uint64_t>(e_lfanew) + 24 + optsz;

	static uint8_t buf[0x10000];
	for (int i = 0; i < nsec && i < 96; ++i) {
		uint8_t sh[40];
		if (!rr_read(sec + static_cast<uint64_t>(i) * 40, sh, sizeof(sh)))
			break;

		uint32_t vsize = 0;
		uint32_t vaddr = 0;
		uint32_t chars = 0;
		memcpy(&vsize, sh + 8, 4);
		memcpy(&vaddr, sh + 12, 4);
		memcpy(&chars, sh + 36, 4);
		if (!(chars & 0x80000000u) || vsize == 0 || vsize > 0x4000000u)
			continue;

		for (uint64_t off = 0; off + 8 <= vsize; off += sizeof(buf)) {
			size_t n = static_cast<size_t>((vsize - off) < sizeof(buf) ? (vsize - off) : sizeof(buf));
			if (!rr_read(base + vaddr + off, buf, n))
				continue;

			for (size_t k = 0; k + 8 <= n; k += 8) {
				uint64_t v = 0;
				memcpy(&v, buf + k, 8);
				if (v == value) {
					*rva_out = vaddr + static_cast<uint32_t>(off) + static_cast<uint32_t>(k);
					return 1;
				}
			}
		}
	}

	return 0;
}

int game_dump_static(const char* name, FILE* f) {
	if (!f || !name)
		return 0;

	uint64_t cls = resolve_class(name);
	if (!PL(cls)) {
		fprintf(f, "STATIC %s: class not found\n", name);
		return 0;
	}

	uint64_t statics = rr_u64(cls + U_CLASS_STATIC);
	if (!PL(statics)) {
		fprintf(f, "STATIC %s: no static storage\n", name);
		return 0;
	}

	uint32_t rva = 0;
	if (rr_scan_module_ptr(statics, &rva)) {
		fprintf(f, "STATIC %s rva=0x%X statics=0x%llX\n", name, rva, static_cast<unsigned long long>(statics));
		return 1;
	}

	fprintf(f, "STATIC %s: no .data pointer found (statics=0x%llX)\n", name, static_cast<unsigned long long>(statics));
	return 0;
}

int game_instance_mode() { return 1; }
uint64_t game_world_addr() { return g_world; }
int game_prim_offset() { return 0; }
int game_dict_offset() { return 0x10; }
uint64_t game_lens_debug() { return g_aim_updater; }

static void runtime_save() {}

static void runtime_load() {
	if (g_fov < 20.0f || g_fov > 140.0f)
		g_fov = 60.0f;
}

static int class_named(uint64_t k, const char* want) {
	if (!PL(k))
		return 0;

	char nm[128];
	if (!u_class_name(k, nm, sizeof(nm)))
		return 0;

	return rr_obf_match(nm, want);
}

int rr_recoil_offset(float* x, float* y) {
	uint64_t model = static_cast<uint64_t>(InterlockedCompareExchange64(&g_recoil_model, 0, 0));
	float v[2];
	if (!PL(model) || !class_named(u_klass(model), "RecoilModel") || !rr_read(model + 0x10, v, sizeof(v)))
		return 0;

	if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || fabsf(v[0]) > 90.0f || fabsf(v[1]) > 90.0f)
		return 0;

	*x = v[0];
	*y = v[1];
	return 1;
}

static int camera_validate(uint64_t c) {
	if (!PL(c) || !class_named(u_klass(c), "BattleCameraModel"))
		return 0;

	rr_v3 fwd{};
	rr_v3 pos{};
	if (!rr_read(c + RR_OFF_CAM_FWD, &fwd, sizeof(fwd)) || !rr_read(c + RR_OFF_CAM_POS, &pos, sizeof(pos)))
		return 0;

	float len = sqrtf(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
	if (!(len > 0.9f && len < 1.1f))
		return 0;

	if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
		return 0;

	return 1;
}

static volatile LONG g_camera_far_ok = 0;

void rr_camera_allow_far(int on) {
	InterlockedExchange(&g_camera_far_ok, on ? 1 : 0);
}

int rr_camera_far_held() {
	return InterlockedCompareExchange(&g_camera_far_ok, 0, 0) != 0;
}

static int camera_near_local(uint64_t c) {
	if (!camera_validate(c))
		return 0;

	uint64_t local_tr = 0;
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	for (int i = 0; i < g_ncache; ++i) {
		if (g_cache[i].local) {
			local_tr = g_cache[i].tr;
			break;
		}
	}

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	float lp[3];
	float cp[3];
	if (!PL(local_tr) || !rr_read(local_tr + RR_OFF_CTM_X, lp, sizeof(lp)))
		return -1;

	if (!rr_read(c + RR_OFF_CAM_POS, cp, sizeof(cp)))
		return 0;

	float x = cp[0] - lp[0];
	float y = cp[1] - lp[1];
	float z = cp[2] - lp[2];
	return x * x + y * y + z * z < 30.0f * 30.0f;
}

static int ascii_at(uint64_t ptr, char* out, size_t n) {
	out[0] = 0;
	if (!PL(ptr))
		return 0;

	static const size_t tries[] = { 96, 64, 32, 16, 8 };
	char tmp[96];
	int ok = 0;
	for (size_t t = 0; t < sizeof(tries) / sizeof(tries[0]); t++) {
		if (rr_read(ptr, tmp, tries[t])) {
			ok = 1;
			break;
		}
	}

	if (!ok)
		return 0;

	size_t i = 0;
	while (i + 1 < sizeof(tmp) && i + 1 < n && tmp[i]) {
		unsigned char c = static_cast<unsigned char>(tmp[i]);
		if (c < 32 || c > 126)
			return 0;

		out[i++] = tmp[i];
	}

	out[i] = 0;
	return i > 0;
}

struct entry_roots {
	uint64_t world;
	uint64_t battle;
	uint64_t camera;
	uint64_t battle_model;
};

static uint64_t entry_component(uint64_t object) {
	uint64_t array = rr_u64(object + 0x20);
	int count = rr_i32(object + 0x30);
	if (!PL(array) || count < 1 || count > 256)
		return 0;

	for (int i = 0; i < count; ++i) {
		uint64_t native = rr_u64(array + static_cast<uint64_t>(i) * 0x10 + 8);
		if (!PL(native))
			continue;

		uint64_t handle = rr_u64(native + 0x18) & ~7ULL;
		uint64_t managed = PL(handle) ? rr_u64(handle) : 0;
		if (u_is(managed, "UnityEntry"))
			return managed;

		managed = rr_u64(native + 0x28);
		if (u_is(managed, "UnityEntry"))
			return managed;
	}

	return 0;
}

static uint64_t g_gom = 0;

static int gom_node_named(uint64_t gom, unsigned off) {
	uint64_t node = rr_u64(gom + off);
	uint64_t end = rr_u64(gom + off - 8);
	uint64_t sent = gom + off - 8;
	for (int n = 0; n < 8 && PL(node) && node != end && node != sent; ++n) {
		uint64_t object = rr_u64(node + 0x10);
		if (PL(object))
			return 1;

		uint64_t next = rr_u64(node + 8);
		if (!PL(next) || next == node)
			break;

		node = next;
	}

	return 0;
}

static int gom_lists_ok(uint64_t gom) {
	return gom_node_named(gom, 0x20) || gom_node_named(gom, 0x18) || gom_node_named(gom, 0x28) || gom_node_named(gom, 0x08);
}

static uint64_t find_gom_dynamic(uint64_t module) {
	uint8_t dos[0x40];
	if (!rr_read(module, dos, sizeof(dos)))
		return 0;

	int32_t e = 0;
	memcpy(&e, dos + 0x3C, 4);
	if (e <= 0 || e > 0x1000)
		return 0;

	uint16_t nsec = 0;
	uint16_t opt = 0;
	rr_read(module + static_cast<uint64_t>(e) + 6, &nsec, 2);
	rr_read(module + static_cast<uint64_t>(e) + 0x14, &opt, 2);
	uint64_t sec = module + static_cast<uint64_t>(e) + 24 + opt;
	static uint8_t buf[0x10000];
	for (int i = 0; i < nsec && i < 96; ++i) {
		uint8_t sh[40];
		if (!rr_read(sec + static_cast<uint64_t>(i) * 40, sh, sizeof(sh)))
			break;

		uint32_t vsize = 0;
		uint32_t vaddr = 0;
		uint32_t chars = 0;
		memcpy(&vsize, sh + 8, 4);
		memcpy(&vaddr, sh + 12, 4);
		memcpy(&chars, sh + 36, 4);
		if (!(chars & 0x80000000u) || vsize == 0 || vsize > 0x2000000u)
			continue;

		for (uint64_t off = 0; off + 8 <= vsize; off += sizeof(buf)) {
			size_t n = static_cast<size_t>((vsize - off) < sizeof(buf) ? (vsize - off) : sizeof(buf));
			if (!rr_read(module + vaddr + off, buf, n))
				continue;

			for (size_t k = 0; k + 8 <= n; k += 8) {
				uint64_t v = 0;
				memcpy(&v, buf + k, 8);
				if (!PL(v) || (v & 7))
					continue;

				if (gom_lists_ok(v))
					return v;
			}
		}
	}

	return 0;
}

static char g_roots_diag[192];
static char g_upd_diag[256] = "not_run";
static char g_init_diag[192] = "not_started";

static void rr_trace_status(const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(g_init_diag, sizeof(g_init_diag), fmt, ap);
	va_end(ap);
}

static int entry_roots_gom(entry_roots* roots) {
	uint64_t module = 0;
	uint32_t size = 0;
	memset(roots, 0, sizeof(*roots));
	if (!rr_module("UnityPlayer.dll", &module, &size))
		return 0;

	if (!PL(g_gom)) {
		uint64_t fixed = (size > RR_UNITY_GOM_RVA + 8) ? rr_u64(module + RR_UNITY_GOM_RVA) : 0;
		if (PL(fixed) && gom_lists_ok(fixed))
			g_gom = fixed;
		else
			g_gom = find_gom_dynamic(module);
	}

	uint64_t gom = g_gom;
	if (!PL(gom)) {
		snprintf(g_roots_diag, sizeof(g_roots_diag), "no_gom");
		return 0;
	}

	if (!InterlockedCompareExchange(&g_worker_started, 0, 0)) {
		uint64_t n20 = rr_u64(gom + 0x20);
		uint64_t o10 = PL(n20) ? rr_u64(n20 + 0x10) : 0;
		uint64_t c20 = PL(o10) ? rr_u64(o10 + 0x20) : 0;
		int c30 = PL(o10) ? rr_i32(o10 + 0x30) : -1;
		uint64_t p50 = PL(o10) ? rr_u64(o10 + 0x50) : 0;
		uint64_t p60 = PL(o10) ? rr_u64(o10 + 0x60) : 0;
		rr_trace_status("gom_enter gom=0x%llX n20=0x%llX o10=0x%llX c20=0x%llX c30=%d p50=0x%llX p60=0x%llX",
			static_cast<unsigned long long>(gom), static_cast<unsigned long long>(n20), static_cast<unsigned long long>(o10),
			static_cast<unsigned long long>(c20), c30, static_cast<unsigned long long>(p50), static_cast<unsigned long long>(p60));
	}

	const unsigned lists[] = { 0x20, 0x28, 0x08 };
	int nodes_seen = 0;
	for (unsigned l = 0; l < sizeof(lists) / sizeof(lists[0]); ++l) {
		uint64_t node = rr_u64(gom + lists[l]);
		uint64_t end = rr_u64(gom + lists[l] - 8);
		uint64_t sent = gom + lists[l] - 8;
		int limit = (lists[l] == 0x20) ? 65536 : 4096;
		for (int n = 0; PL(node) && node != end && node != sent && n < limit; ++n) {
			++nodes_seen;
			uint64_t object = rr_u64(node + 0x10);
			uint64_t entry = 0;
			if (PL(object)) {
				char name[64];
				static const unsigned name_offs[] = { 0x50, 0x60, 0x58, 0x48, 0x68, 0x70 };
				int name_hit = 0;
				for (unsigned ni = 0; ni < sizeof(name_offs) / sizeof(name_offs[0]); ++ni) {
					if (ascii_at(rr_u64(object + name_offs[ni]), name, sizeof(name)) && !strcmp(name, "UnityEntry")) {
						name_hit = 1;
						break;
					}
				}

				if (name_hit) {
					entry = entry_component(object);
				} else {
					int cnt = rr_i32(object + 0x30);
					if (cnt >= 1 && cnt <= 16)
						entry = entry_component(object);
				}
			}

			if (PL(entry)) {
				uint64_t game = rr_u64(entry + RR_OFF_ENTRY_GAME);
				uint64_t model = u_is(game, "Game") ? rr_u64(game + RR_OFF_GAME_MODEL) : 0;
				uint64_t battle_model = u_is(model, "GameModel") ? rr_u64(model + RR_OFF_GAME_BATTLE) : 0;
				if (!u_is(battle_model, "BattleModel")) {
					uint64_t bm2 = u_is(model, "GameModel") ? rr_u64(model + 0x28u) : 0;
					if (u_is(bm2, "BattleModel"))
						battle_model = bm2;
				}

				if (!u_is(battle_model, "BattleModel")) {
					snprintf(g_roots_diag, sizeof(g_roots_diag), "entry=0x%llX game=0x%llX model=0x%llX bm=0x%llX",
						static_cast<unsigned long long>(entry), static_cast<unsigned long long>(game),
						static_cast<unsigned long long>(model), static_cast<unsigned long long>(battle_model));
					return 0;
				}

				uint64_t battle = rr_u64(battle_model + RR_OFF_BATTLE_ENTITIES);
				if (!u_is(battle, "BattleEntitiesModel")) {
					uint64_t b2 = rr_u64(battle_model + 0xA0u);
					if (u_is(b2, "BattleEntitiesModel"))
						battle = b2;
				}

				uint64_t world = u_is(battle, "BattleEntitiesModel") ? rr_u64(battle + RR_OFF_BATTLE_WORLD) : 0;
				if (!u_is(world, "WorldEntitiesModel")) {
					uint64_t w2 = rr_u64(battle_model + RR_OFF_BATTLE_WORLD_B);
					if (u_is(w2, "WorldEntitiesModel"))
						world = w2;
				}

				if (!u_is(world, "WorldEntitiesModel")) {
					snprintf(g_roots_diag, sizeof(g_roots_diag), "bm=0x%llX be=0x%llX world=0x%llX",
						static_cast<unsigned long long>(battle_model), static_cast<unsigned long long>(battle), static_cast<unsigned long long>(world));
					return 0;
				}

				g_entry_inst = entry;
				g_k_entry = rr_u64(entry);
				roots->world = world;
				roots->battle = battle;
				roots->battle_model = battle_model;
				uint64_t camera = rr_u64(battle_model + RR_OFF_BATTLE_CAMERA);
				if (camera_validate(camera))
					roots->camera = camera;

				snprintf(g_roots_diag, sizeof(g_roots_diag), "ok cam=0x%llX", static_cast<unsigned long long>(roots->camera));
				return 1;
			}

			uint64_t next = rr_u64(node + 8);
			if (next == node)
				break;

			node = next;
		}
	}

	snprintf(g_roots_diag, sizeof(g_roots_diag), "no_unity_entry nodes=%d", nodes_seen);
	return 0;
}

static uint64_t resolve_named_class(const char* name, const char* field);
static uint64_t find_instance_of(uint64_t klass, unsigned want_off, const char* want_field_class, uint64_t want_ref);
static uint64_t typeinfo_class(const char* name, const char* ns);
static void find_heap_regions();

static uint64_t gom_entry() {
	uint64_t up = 0;
	uint32_t us = 0;
	if (!rr_module("UnityPlayer.dll", &up, &us))
		return 0;

	uint64_t gom = PL(g_gom) ? g_gom : ((us > RR_UNITY_GOM_RVA + 8) ? rr_u64(up + RR_UNITY_GOM_RVA) : 0);
	if (!PL(gom))
		return 0;

	uint64_t node = rr_u64(gom + 0x20);
	uint64_t end = rr_u64(gom + 0x18);
	uint64_t sent = gom + 0x18;
	if (!PL(node))
		return 0;

	for (int n = 0; n < 65536; ++n) {
		if (!PL(node) || node == end || node == sent)
			break;

		uint64_t go = rr_u64(node + 0x10);
		if (PL(go)) {
			char name[64] = {};
			if (ascii_at(rr_u64(go + 0x50), name, sizeof(name)) && !strcmp(name, "UnityEntry")) {
				uint64_t comps = rr_u64(go + 0x20);
				int count = rr_i32(go + 0x30);
				if (PL(comps) && count > 0 && count <= 256) {
					for (int c = 0; c < count; ++c) {
						uint64_t native = rr_u64(comps + static_cast<uint64_t>(c) * 0x10 + 8);
						if (!PL(native))
							continue;

						uint64_t handle = rr_u64(native + 0x18) & ~static_cast<uint64_t>(7);
						uint64_t managed = PL(handle) ? rr_u64(handle) : 0;
						if (PL(managed) && class_named(rr_u64(managed), "UnityEntry"))
							return managed;

						managed = rr_u64(native + 0x28);
						if (PL(managed) && class_named(rr_u64(managed), "UnityEntry"))
							return managed;
					}
				}

				return 0;
			}
		}

		uint64_t next = rr_u64(node + 8);
		if (!PL(next) || next == node)
			break;

		node = next;
	}

	return 0;
}

static int entry_roots_class(entry_roots* roots) {
	uint64_t inst = 0;
	if (PL(g_entry_inst) && PL(g_k_entry) && rr_u64(g_entry_inst) == g_k_entry)
		inst = g_entry_inst;

	if (!PL(inst)) {
		inst = gom_entry();
		if (PL(inst)) {
			g_k_entry = rr_u64(inst);
			g_entry_inst = inst;
			dlog("entry_gom=0x%llX class=0x%llX", static_cast<unsigned long long>(inst), static_cast<unsigned long long>(g_k_entry));
		}
	}

	if (!PL(inst)) {
		if (!PL(g_k_entry))
			g_k_entry = resolve_named_class("UnityEntry", "_game");

		dlog("entry_class=0x%llX", static_cast<unsigned long long>(g_k_entry));
		if (!PL(g_k_entry))
			return 0;

		inst = find_instance_of(g_k_entry, 0x28, "Game", 0);
		g_entry_inst = inst;
		dlog("entry_inst=0x%llX", static_cast<unsigned long long>(inst));
	}

	if (!PL(inst)) {
		dlog("entry_roots_class: no UnityEntry instance");
		return 0;
	}

	uint64_t game = rr_u64(inst + 0x28);
	if (!PL(game) || !class_named(rr_u64(game), "Game")) {
		dlog("entry_roots_class: no Game at %llX", static_cast<unsigned long long>(game));
		return 0;
	}

	uint64_t model = 0;
	static const unsigned model_offs[3] = { RR_OFF_GAME_MODEL, 0xD8u, 0xD0u };
	for (int i = 0; i < 3 && !PL(model); ++i) {
		uint64_t cand = rr_u64(game + model_offs[i]);
		if (PL(cand) && class_named(rr_u64(cand), "GameModel"))
			model = cand;
	}

	if (!PL(model)) {
		dlog("entry_roots_class: no GameModel");
		return 0;
	}

	uint64_t bm = rr_u64(model + RR_OFF_GAME_BATTLE);
	if (!PL(bm) || !class_named(rr_u64(bm), "BattleModel")) {
		uint64_t bm2 = rr_u64(model + 0x28u);
		if (PL(bm2) && class_named(rr_u64(bm2), "BattleModel"))
			bm = bm2;
	}

	if (!PL(bm) || !class_named(rr_u64(bm), "BattleModel")) {
		dlog("entry_roots_class: no BattleModel (%llX)", static_cast<unsigned long long>(bm));
		return 0;
	}

	uint64_t be = rr_u64(bm + RR_OFF_BATTLE_ENTITIES);
	if (!PL(be) || !class_named(rr_u64(be), "BattleEntitiesModel")) {
		uint64_t be2 = rr_u64(bm + 0xA0u);
		if (PL(be2) && class_named(rr_u64(be2), "BattleEntitiesModel"))
			be = be2;
	}

	if (!PL(be) || !class_named(rr_u64(be), "BattleEntitiesModel")) {
		dlog("entry_roots_class: no BattleEntitiesModel");
		return 0;
	}

	uint64_t world = rr_u64(be + RR_OFF_BATTLE_WORLD);
	if (!PL(world) || !class_named(rr_u64(world), "WorldEntitiesModel")) {
		world = rr_u64(bm + RR_OFF_BATTLE_WORLD_B);
		if (!PL(world) || !class_named(rr_u64(world), "WorldEntitiesModel"))
			return 0;
	}

	roots->world = world;
	roots->battle = be;
	roots->battle_model = bm;
	uint64_t camera = rr_u64(bm + RR_OFF_BATTLE_CAMERA);
	if (camera_validate(camera))
		roots->camera = camera;

	dlog("entry_roots_class world=0x%llX battle=0x%llX bm=0x%llX camera=0x%llX",
		static_cast<unsigned long long>(world), static_cast<unsigned long long>(be),
		static_cast<unsigned long long>(bm), static_cast<unsigned long long>(roots->camera));
	return 1;
}

static int resolve_entry_roots(entry_roots* roots) {
	if (entry_roots_gom(roots))
		return 1;

	memset(roots, 0, sizeof(*roots));
	return entry_roots_class(roots);
}

int game_entry_probe(uint64_t* world, uint64_t* battle, uint64_t* camera) {
	entry_roots roots{};
	int ok = resolve_entry_roots(&roots);
	if (world)
		*world = roots.world;

	if (battle)
		*battle = roots.battle;

	if (camera)
		*camera = roots.camera;

	return ok;
}

static uint64_t typeinfo_find(const char* want, FILE* f) {
	uint64_t up = 0;
	uint32_t us = 0;
	if (!rr_module("UnityPlayer.dll", &up, &us))
		return 0;

	uint64_t root = rr_u64(up + 0x2230768ULL);
	if (!PL(root))
		return 0;

	uint64_t entries = rr_u64(root);
	uint32_t mask = rr_u32(root + 8);
	if (f)
		fprintf(f, "typeinfo root=0x%llX entries=0x%llX mask=0x%X\n", static_cast<unsigned long long>(root), static_cast<unsigned long long>(entries), mask);

	if (!PL(entries) || mask == 0 || mask > 0x40000)
		return 0;

	uint64_t cap = static_cast<uint64_t>(mask) + 1;
	uint64_t bytes = cap * 0x18ULL;
	static uint8_t buf[0x10000];
	int checked = 0;
	for (uint64_t off = 0; off < bytes; off += sizeof(buf)) {
		size_t n = static_cast<size_t>((bytes - off) < sizeof(buf) ? (bytes - off) : sizeof(buf));
		n -= n % 0x18;
		if (n < 0x18)
			break;

		if (!rr_read(entries + off, buf, n))
			continue;

		for (size_t i = 0; i + 0x18 <= n; i += 0x18) {
			uint32_t key = 0;
			memcpy(&key, buf + i + 8, 4);
			if (key == 0xFFFFFFFFu)
				continue;

			uint64_t value = 0;
			memcpy(&value, buf + i + 0x10, 8);
			if (!PL(value))
				continue;

			uint64_t node = rr_u64(value + 8);
			if (!PL(node) || node == value)
				continue;

			for (int step = 0; step < 64 && PL(node) && node != value; ++step) {
				uint64_t payload = rr_u64(node + 0x10);
				if (PL(payload)) {
					uint64_t cls = rr_u64(payload);
					char cn[96] = {};
					if (PL(cls))
						u_class_name(cls, cn, sizeof(cn));

					if (f && checked <= 40) {
						char nm[64] = {};
						ascii_at(rr_u64(payload + 0x50), nm, sizeof(nm));
						fprintf(f, "  entry key=%u payload=0x%llX class='%s' name='%s'\n",
							key, static_cast<unsigned long long>(payload), cn, nm);
					}

					++checked;
					if (PL(cls) && class_named(cls, want)) {
						if (f)
							fprintf(f, "typeinfo hit key=%u sentinel=0x%llX object=0x%llX\n",
								key, static_cast<unsigned long long>(value), static_cast<unsigned long long>(payload));

						return payload;
					}
				}

				uint64_t next = rr_u64(node + 8);
				if (!PL(next) || next == node)
					break;

				node = next;
			}
		}
	}

	if (f)
		fprintf(f, "typeinfo no hit for '%s' (%d payloads checked)\n", want, checked);

	return 0;
}

static uint64_t typeinfo_find_named(const char* want, FILE* f) {
	uint64_t up = 0;
	uint32_t us = 0;
	if (!rr_module("UnityPlayer.dll", &up, &us))
		return 0;

	uint64_t root = rr_u64(up + 0x2230768ULL);
	if (!PL(root))
		return 0;

	uint64_t entries = rr_u64(root);
	uint32_t mask = rr_u32(root + 8);
	if (!PL(entries) || mask == 0 || mask > 0x40000)
		return 0;

	uint64_t cap = static_cast<uint64_t>(mask) + 1;
	uint64_t bytes = cap * 0x18ULL;
	static uint8_t buf[0x10000];
	for (uint64_t off = 0; off < bytes; off += sizeof(buf)) {
		size_t n = static_cast<size_t>((bytes - off) < sizeof(buf) ? (bytes - off) : sizeof(buf));
		n -= n % 0x18;
		if (n < 0x18)
			break;

		if (!rr_read(entries + off, buf, n))
			continue;

		for (size_t i = 0; i + 0x18 <= n; i += 0x18) {
			uint32_t key = 0;
			memcpy(&key, buf + i + 8, 4);
			if (key == 0xFFFFFFFFu)
				continue;

			uint64_t value = 0;
			memcpy(&value, buf + i + 0x10, 8);
			if (!PL(value))
				continue;

			uint64_t node = rr_u64(value + 8);
			for (int step = 0; step < 64 && PL(node) && node != value; ++step) {
				uint64_t payload = rr_u64(node + 0x10);
				if (PL(payload)) {
					char nm[64] = {};
					if (ascii_at(rr_u64(payload + 0x50), nm, sizeof(nm)) && strstr(nm, want)) {
						if (f)
							fprintf(f, "named hit key=%u payload=0x%llX name='%s'\n", key, static_cast<unsigned long long>(payload), nm);

						return payload;
					}
				}

				uint64_t next = rr_u64(node + 8);
				if (!PL(next) || next == node)
					break;

				node = next;
			}
		}
	}

	return 0;
}

void game_gom_list_diag(FILE* f) {
	if (!f)
		return;

	uint64_t up = 0;
	uint32_t us = 0;
	if (!rr_module("UnityPlayer.dll", &up, &us)) {
		fprintf(f, "no UnityPlayer\n");
		return;
	}

	static const unsigned rvas[2] = { 0x22309A0u, 0x22309A8u };
	for (int r = 0; r < 2; ++r) {
		uint64_t g = rr_u64(up + rvas[r]);
		fprintf(f, "manager[0x%X]=0x%llX\n", rvas[r], static_cast<unsigned long long>(g));
		if (!PL(g))
			continue;

		uint8_t hdr[0x60];
		if (!rr_read(g, hdr, sizeof(hdr))) {
			fprintf(f, " manager read failed\n");
			continue;
		}

		for (int o = 0; o < 0x60; o += 8) {
			uint64_t v = 0;
			memcpy(&v, hdr + o, 8);
			fprintf(f, " m[%02X]=0x%llX", o, static_cast<unsigned long long>(v));
			if (PL(v) && (v & 7) == 0) {
				char cn[96] = {};
				uint64_t cls = rr_u64(v);
				if (PL(cls))
					u_class_name(cls, cn, sizeof(cn));

				fprintf(f, " class='%s'", cn);
			}

			fputc('\n', f);
		}

		uint64_t data = rr_u64(g + 0x18);
		fprintf(f, " data=0x%llX\n", static_cast<unsigned long long>(data));
		if (!PL(data))
			continue;

		for (int i = 0; i < 8; ++i) {
			uint64_t obj = rr_u64(data + static_cast<uint64_t>(i) * 8);
			char cn[96] = {};
			char nm[64] = {};
			uint64_t cls = PL(obj) ? rr_u64(obj) : 0;
			if (PL(cls))
				u_class_name(cls, cn, sizeof(cn));

			if (PL(obj))
				ascii_at(rr_u64(obj + 0x50), nm, sizeof(nm));

			fprintf(f, "  elem[%d]=0x%llX class='%s' name='%s'\n", i, static_cast<unsigned long long>(obj), cn, nm);
		}
	}
}

void game_objlist_diag(FILE* f) {
	if (!f)
		return;

	uint64_t up = 0;
	uint32_t us = 0;
	if (!rr_module("UnityPlayer.dll", &up, &us)) {
		fprintf(f, "no UnityPlayer\n");
		return;
	}

	uint64_t root = rr_u64(up + 0x2230768ULL);
	if (!PL(root)) {
		fprintf(f, "no root\n");
		return;
	}

	uint64_t entries = rr_u64(root);
	uint32_t mask = rr_u32(root + 8);
	fprintf(f, "root=0x%llX entries=0x%llX mask=0x%X\n", static_cast<unsigned long long>(root), static_cast<unsigned long long>(entries), mask);
	if (!PL(entries) || mask == 0 || mask > 0x40000)
		return;

	uint64_t cap = static_cast<uint64_t>(mask) + 1;
	uint64_t bytes = cap * 0x18ULL;
	static uint8_t buf[0x10000];
	int lines = 0;
	for (uint64_t off = 0; off < bytes && lines < 20000; off += sizeof(buf)) {
		size_t n = static_cast<size_t>((bytes - off) < sizeof(buf) ? (bytes - off) : sizeof(buf));
		n -= n % 0x18;
		if (n < 0x18)
			break;

		if (!rr_read(entries + off, buf, n))
			continue;

		for (size_t i = 0; i + 0x18 <= n && lines < 20000; i += 0x18) {
			uint32_t key = 0;
			memcpy(&key, buf + i + 8, 4);
			if (key == 0xFFFFFFFFu)
				continue;

			uint64_t value = 0;
			memcpy(&value, buf + i + 0x10, 8);
			if (!PL(value))
				continue;

			uint64_t node = rr_u64(value + 8);
			for (int step = 0; step < 64 && PL(node) && node != value && lines < 20000; ++step) {
				uint64_t payload = rr_u64(node + 0x10);
				if (PL(payload)) {
					char nm[64] = {};
					char cn[96] = {};
					ascii_at(rr_u64(payload + 0x50), nm, sizeof(nm));
					uint64_t cls = rr_u64(payload);
					if (PL(cls))
						u_class_name(cls, cn, sizeof(cn));

					fprintf(f, "key=%u obj=0x%llX class='%s' name='%s'\n", key, static_cast<unsigned long long>(payload), cn, nm);
					++lines;
				}

				uint64_t next = rr_u64(node + 8);
				if (!PL(next) || next == node)
					break;

				node = next;
			}
		}
	}

	fprintf(f, "total %d\n", lines);
}

void game_chain_diag(FILE* f) {
	if (!f)
		return;

	uint64_t up = 0;
	uint32_t us = 0;
	if (!rr_module("UnityPlayer.dll", &up, &us)) {
		fprintf(f, "no UnityPlayer\n");
		return;
	}

	find_heap_regions();
	fprintf(f, "regions enumerated\n");
	uint64_t root = rr_u64(up + 0x2230768ULL);
	fprintf(f, "root=0x%llX\n", static_cast<unsigned long long>(root));
	fprintf(f, "gom_entry=0x%llX\n", static_cast<unsigned long long>(gom_entry()));
	if (!PL(root))
		return;

	uint64_t ue = typeinfo_find("UnityEntry", f);
	if (!PL(ue)) {
		uint64_t named = typeinfo_find_named("UnityEntry", f);
		if (PL(named))
			fprintf(f, "named UnityEntry object=0x%llX\n", static_cast<unsigned long long>(named));

		uint64_t klass = resolve_named_class("UnityEntry", "_game");
		fprintf(f, "resolved UnityEntry class=0x%llX\n", static_cast<unsigned long long>(klass));
		if (PL(klass)) {
			uint64_t inst = find_instance_of(klass, 0x28, "Game", 0);
			fprintf(f, "scanned UnityEntry instance=0x%llX\n", static_cast<unsigned long long>(inst));
			if (PL(inst)) {
				uint64_t game = rr_u64(inst + 0x28);
				uint64_t model = 0;
				for (int offi = 0; offi < 2 && !PL(model); ++offi) {
					unsigned off = offi ? 0xD8u : 0xD0u;
					uint64_t cand = PL(game) ? rr_u64(game + off) : 0;
					if (PL(cand) && class_named(rr_u64(cand), "GameModel"))
						model = cand;
				}

				uint64_t bm = PL(model) ? rr_u64(model + 0x10ULL) : 0;
				uint64_t be = PL(bm) ? rr_u64(bm + 0x90ULL) : 0;
				uint64_t w1 = PL(be) ? rr_u64(be + 0x60ULL) : 0;
				uint64_t w2 = PL(bm) ? rr_u64(bm + RR_OFF_BATTLE_WORLD_B) : 0;
				char cm[128] = {};
				char cb[128] = {};
				char ce[128] = {};
				char cw1[128] = {};
				char cw2[128] = {};
				if (PL(model))
					u_class_name(rr_u64(model), cm, sizeof(cm));

				if (PL(bm))
					u_class_name(rr_u64(bm), cb, sizeof(cb));

				if (PL(be))
					u_class_name(rr_u64(be), ce, sizeof(ce));

				if (PL(w1))
					u_class_name(rr_u64(w1), cw1, sizeof(cw1));

				if (PL(w2))
					u_class_name(rr_u64(w2), cw2, sizeof(cw2));

				fprintf(f, "class chain game=0x%llX model=0x%llX '%s' bm=0x%llX '%s' be=0x%llX '%s' w60=0x%llX '%s' w510=0x%llX '%s'\n",
					static_cast<unsigned long long>(game), static_cast<unsigned long long>(model), cm,
					static_cast<unsigned long long>(bm), cb, static_cast<unsigned long long>(be), ce,
					static_cast<unsigned long long>(w1), cw1, static_cast<unsigned long long>(w2), cw2);
				if (PL(w1) && class_named(rr_u64(w1), "WorldEntitiesModel"))
					fprintf(f, "CHAIN OK world=0x%llX (be+0x60)\n", static_cast<unsigned long long>(w1));
				else if (PL(w2) && class_named(rr_u64(w2), "WorldEntitiesModel"))
					fprintf(f, "CHAIN OK world=0x%llX (bm+0x518)\n", static_cast<unsigned long long>(w2));
			}
		}
	}

	if (PL(ue)) {
		uint64_t game = rr_u64(ue + RR_OFF_ENTRY_GAME);
		uint64_t model = PL(game) ? rr_u64(game + RR_OFF_GAME_MODEL) : 0;
		uint64_t bm = PL(model) ? rr_u64(model + RR_OFF_GAME_BATTLE) : 0;
		uint64_t be = PL(bm) ? rr_u64(bm + RR_OFF_BATTLE_ENTITIES) : 0;
		uint64_t w1 = PL(be) ? rr_u64(be + RR_OFF_BATTLE_WORLD) : 0;
		uint64_t w2 = PL(bm) ? rr_u64(bm + RR_OFF_BATTLE_WORLD_B) : 0;
		char cm[128] = {};
		char cb[128] = {};
		char ce[128] = {};
		char cw1[128] = {};
		char cw2[128] = {};
		if (PL(model))
			u_class_name(rr_u64(model), cm, sizeof(cm));

		if (PL(bm))
			u_class_name(rr_u64(bm), cb, sizeof(cb));

		if (PL(be))
			u_class_name(rr_u64(be), ce, sizeof(ce));

		if (PL(w1))
			u_class_name(rr_u64(w1), cw1, sizeof(cw1));

		if (PL(w2))
			u_class_name(rr_u64(w2), cw2, sizeof(cw2));

		fprintf(f, "chain ue=0x%llX game=0x%llX model=0x%llX '%s' bm=0x%llX '%s' be=0x%llX '%s' w60=0x%llX '%s' w510=0x%llX '%s'\n",
			static_cast<unsigned long long>(ue), static_cast<unsigned long long>(game),
			static_cast<unsigned long long>(model), cm, static_cast<unsigned long long>(bm), cb,
			static_cast<unsigned long long>(be), ce, static_cast<unsigned long long>(w1), cw1,
			static_cast<unsigned long long>(w2), cw2);
	}
}

void game_gom_diag(FILE* f) {
	if (!f)
		return;

	uint64_t module = 0;
	uint32_t size = 0;
	if (!rr_module("UnityPlayer.dll", &module, &size)) {
		fprintf(f, "no UnityPlayer\n");
		return;
	}

	fprintf(f, "module=0x%llX size=0x%X fixed_rva=0x%X\n", static_cast<unsigned long long>(module), size, RR_UNITY_GOM_RVA);
	uint64_t gom = rr_u64(module + RR_UNITY_GOM_RVA);
	fprintf(f, "gom_ptr=0x%llX\n", static_cast<unsigned long long>(gom));
	if (!PL(gom))
		return;

	uint8_t g[0x100];
	if (rr_read(gom, g, sizeof(g))) {
		for (int i = 0; i < static_cast<int>(sizeof(g) / 8); ++i) {
			uint64_t v = 0;
			memcpy(&v, g + i * 8, 8);
			fprintf(f, "  gom[%+03X] 0x%016llX\n", i * 8, static_cast<unsigned long long>(v));
		}
	}
}

struct scan_ctx {
	uint64_t lo;
	uint64_t hi;
	volatile LONG count;
};

static volatile LONG g_scan_idx = 0;

struct rr_heap {
	uint64_t base;
	uint64_t size;
};

struct battle_scan {
	uint64_t world;
	uint64_t battle;
	int nregions;
	rr_heap regions[RR_MAX_REGIONS];
};

static volatile LONG g_battle_scan_busy = 0;

void game_scene_debug(uint64_t* battle, uint64_t* updater, int* scanning) {
	if (battle)
		*battle = g_battle;

	if (updater)
		*updater = g_views_updater;

	if (scanning)
		*scanning = static_cast<int>(InterlockedCompareExchange(&g_battle_scan_busy, 0, 0));
}

static char g_dbg[160] = "?";
static rr_heap g_regions[RR_MAX_REGIONS];
static int g_nregions = 0;
static rr_heap g_heap[RR_MAX_HEAP];
static int g_nheap = 0;
static rr_heap g_inst_regions[16];
static int g_ninst_regions = 0;
static int g_scan_order[RR_MAX_REGIONS];
static int g_scan_order_n = 0;
static int g_scan_order_src = -1;
static volatile LONG g_scan_deadline = 0;
static volatile LONG g_region_cursor = 0;
static uint64_t g_k_battle = 0;

static void build_region_order() {
	if (g_scan_order_src == g_nregions && g_scan_order_n == g_nregions)
		return;

	g_scan_order_src = g_nregions;
	g_scan_order_n = g_nregions;
	for (int i = 0; i < g_nregions; ++i)
		g_scan_order[i] = i;

	for (int i = 1; i < g_nregions; ++i) {
		int idx = g_scan_order[i];
		uint64_t size = g_regions[idx].size;
		int j = i - 1;
		while (j >= 0 && g_regions[g_scan_order[j]].size < size) {
			g_scan_order[j + 1] = g_scan_order[j];
			--j;
		}

		g_scan_order[j + 1] = idx;
	}
}

static int list_regions(rr_heap* out, int max, uint64_t min_bytes) {
	uint64_t a = 0x10000ULL;
	uint64_t hi = 0x7FFFFFFFFFFFULL;
	int n = 0;
	DWORD t0 = GetTickCount();
	for (int iter = 0; iter < 65536 && a < hi && n < max; ++iter) {
		if ((iter & 255) == 0 && (GetTickCount() - t0) > 1500)
			break;

		mem_region r{};
		if (!rr_query_region(a, &r)) {
			a += 0x10000;
			continue;
		}

		if (r.size == 0)
			break;

		if (r.state == 0x1000 && r.size >= min_bytes && (r.protect & 0xEE)) {
			out[n].base = r.base;
			out[n].size = r.size;
			n++;
		}

		uint64_t next = r.base + r.size;
		if (next <= a)
			break;

		a = next;
	}

	return n;
}

static void find_heap_regions() {
	g_nregions = list_regions(g_regions, RR_MAX_REGIONS, 1ULL << 12);
	g_nheap = 0;
	for (int k = 0; k < g_nregions && g_nheap < RR_MAX_HEAP; k++)
		g_heap[g_nheap++] = g_regions[k];
}

struct hit_ctx {
	uint64_t lo;
	uint64_t hi;
	const uint8_t* pat;
	int plen;
};

static volatile LONG g_hit_stop = 0;
static volatile LONG g_hit_cursor = 0;
static volatile DWORD g_hit_deadline_tick = 0;

static DWORD WINAPI hit_thread(LPVOID p) {
	hit_ctx* c = static_cast<hit_ctx*>(p);
	uint8_t buf[0x10000 + 128];
	for (uint64_t a = c->lo; a < c->hi; a += 0x10000) {
		if (InterlockedCompareExchange(&g_hit_stop, 0, 0))
			return 0;

		if (g_hit_deadline_tick && GetTickCount() > g_hit_deadline_tick) {
			InterlockedExchange(&g_hit_stop, 1);
			return 0;
		}

		size_t n = static_cast<size_t>((c->hi - a) < 0x10000 ? (c->hi - a) : 0x10000);
		if (!rr_read(a, buf, n))
			continue;

		for (size_t i = 0; i + static_cast<size_t>(c->plen) <= n; i++) {
			if (memcmp(buf + i, c->pat, static_cast<size_t>(c->plen)) != 0)
				continue;

			if (i > 0 && buf[i - 1] != 0)
				continue;

			LONG k = InterlockedIncrement(&g_nhits) - 1;
			if (k < MAX_HITS)
				g_hits[k] = a + i;
		}
	}

	return 0;
}

struct hit_slice {
	uint64_t base;
	uint64_t size;
};

static hit_slice g_hit_slices[HIT_MAX_SLICES];
static int g_hit_slice_count = 0;
static volatile LONG64 g_hit_hint_lo = 0;
static volatile LONG64 g_hit_hint_hi = 0;
static volatile LONG g_hit_hint_strikes = 0;
static volatile LONG64 g_meta_lo = 0;
static volatile LONG64 g_meta_hi = 0;
static volatile LONG64 g_class_lo = 0;
static volatile LONG64 g_class_hi = 0;

static void hit_build_slices() {
	g_hit_slice_count = 0;
	for (int r = 0; r < g_nregions && g_hit_slice_count < HIT_MAX_SLICES; r++) {
		if (g_regions[r].size < (1ULL << 20))
			continue;

		uint64_t base = g_regions[r].base;
		uint64_t size = g_regions[r].size;
		for (uint64_t off = 0; off < size && g_hit_slice_count < HIT_MAX_SLICES; off += HIT_SLICE_BYTES) {
			uint64_t len = size - off;
			if (len > HIT_SLICE_BYTES)
				len = HIT_SLICE_BYTES;

			g_hit_slices[g_hit_slice_count].base = base + off;
			g_hit_slices[g_hit_slice_count].size = len;
			g_hit_slice_count++;
		}
	}
}

static int hit_scan_slice(int s, const uint8_t* pat, int len, DWORD deadline) {
	if (GetTickCount() > deadline) {
		InterlockedExchange(&g_hit_stop, 1);
		return 0;
	}

	g_hit_deadline_tick = deadline;
	uint64_t base = g_hit_slices[s].base;
	uint64_t size = g_hit_slices[s].size;
	hit_ctx c[SCAN_THREADS];
	HANDLE th[SCAN_THREADS];
	uint64_t span = size / SCAN_THREADS;
	if (span < 0x10000)
		span = 0x10000;

	for (int i = 0; i < SCAN_THREADS; i++) {
		c[i].lo = base + span * static_cast<uint64_t>(i);
		c[i].hi = (i == SCAN_THREADS - 1) ? base + size : base + span * static_cast<uint64_t>(i + 1);
		c[i].pat = pat;
		c[i].plen = len;
		th[i] = CreateThread(nullptr, 0, hit_thread, &c[i], 0, nullptr);
	}

	WaitForMultipleObjects(SCAN_THREADS, th, TRUE, INFINITE);
	for (int i = 0; i < SCAN_THREADS; i++)
		CloseHandle(th[i]);

	return 1;
}

static void collect_hits_clear_hint() {
	InterlockedExchange64(&g_hit_hint_lo, 0);
	InterlockedExchange64(&g_hit_hint_hi, 0);
	InterlockedExchange(&g_hit_hint_strikes, 0);
}

static void collect_hits_reset() {
	InterlockedExchange(&g_hit_cursor, 0);
	collect_hits_clear_hint();
}

static void resolve_prime_hint() {
	LONG64 lo = InterlockedCompareExchange64(&g_meta_lo, 0, 0);
	LONG64 hi = InterlockedCompareExchange64(&g_meta_hi, 0, 0);
	if (!lo || hi <= lo)
		return;

	InterlockedExchange64(&g_hit_hint_lo, lo);
	InterlockedExchange64(&g_hit_hint_hi, hi);
	InterlockedExchange(&g_hit_hint_strikes, 0);
}

static void resolve_note_class(uint64_t klass) {
	if (!PL(klass))
		return;

	uint64_t nm = rr_u64(klass + 0x10);
	if (PL(nm)) {
		InterlockedExchange64(&g_meta_lo, static_cast<LONG64>(nm > RESOLVE_HINT_SPAN ? nm - RESOLVE_HINT_SPAN : 0));
		InterlockedExchange64(&g_meta_hi, static_cast<LONG64>(nm + RESOLVE_HINT_SPAN));
	}

	InterlockedExchange64(&g_class_lo, static_cast<LONG64>(klass > RESOLVE_HINT_SPAN ? klass - RESOLVE_HINT_SPAN : 0));
	InterlockedExchange64(&g_class_hi, static_cast<LONG64>(klass + RESOLVE_HINT_SPAN));
}

static void collect_hits_pat(const char* scan_name) {
	uint8_t pat[96];
	size_t len = strlen(scan_name);
	if (len + 1 >= sizeof(pat))
		return;

	memcpy(pat, scan_name, len + 1);
	len += 1;
	g_nhits = 0;
	InterlockedExchange(&g_hit_stop, 0);
	hit_build_slices();
	if (g_hit_slice_count <= 0)
		return;

	DWORD deadline = GetTickCount() + HIT_SCAN_BUDGET_MS;
	uint64_t hlo = static_cast<uint64_t>(InterlockedCompareExchange64(&g_hit_hint_lo, 0, 0));
	uint64_t hhi = static_cast<uint64_t>(InterlockedCompareExchange64(&g_hit_hint_hi, 0, 0));
	if (hlo && hhi > hlo) {
		int interrupted = 0;
		for (int s = 0; s < g_hit_slice_count; s++) {
			uint64_t b = g_hit_slices[s].base;
			uint64_t e = b + g_hit_slices[s].size;
			if (e <= hlo || b >= hhi)
				continue;

			if (!hit_scan_slice(s, pat, static_cast<int>(len), deadline)) {
				interrupted = 1;
				break;
			}

			if (g_nhits)
				break;
		}

		if (g_nhits) {
			InterlockedExchange(&g_hit_hint_strikes, 0);
		} else if (!interrupted) {
			InterlockedExchange64(&g_hit_hint_lo, 0);
			InterlockedExchange64(&g_hit_hint_hi, 0);
		} else if (InterlockedIncrement(&g_hit_hint_strikes) >= 3) {
			InterlockedExchange64(&g_hit_hint_lo, 0);
			InterlockedExchange64(&g_hit_hint_hi, 0);
			InterlockedExchange(&g_hit_hint_strikes, 0);
			InterlockedExchange(&g_hit_stop, 0);
		}
	}

	if (!g_nhits) {
		int start = static_cast<int>(static_cast<DWORD>(InterlockedCompareExchange(&g_hit_cursor, 0, 0)) % static_cast<DWORD>(g_hit_slice_count));
		for (int k = 0; k < g_hit_slice_count; k++) {
			int s = (start + k) % g_hit_slice_count;
			if (!hit_scan_slice(s, pat, static_cast<int>(len), deadline))
				break;

			InterlockedExchange(&g_hit_cursor, static_cast<LONG>((s + 1) % g_hit_slice_count));
			if (g_nhits >= MAX_HITS)
				break;
		}
	}

	if (g_nhits) {
		uint64_t lo = g_hits[0] > 0x4000000ULL ? g_hits[0] - 0x4000000ULL : 0;
		InterlockedExchange64(&g_hit_hint_lo, static_cast<LONG64>(lo));
		InterlockedExchange64(&g_hit_hint_hi, static_cast<LONG64>(g_hits[0] + 0x4000000ULL));
		InterlockedExchange(&g_hit_hint_strikes, 0);
	}

	InterlockedExchange(&g_resolve_progress.slice, InterlockedCompareExchange(&g_hit_cursor, 0, 0));
	InterlockedExchange(&g_resolve_progress.slices, g_hit_slice_count);
}

static void collect_hits(const char* name) {
	const char* obf = rr_obf_runtime_name(name);
	if (obf && strcmp(obf, name) != 0) {
		collect_hits_pat(obf);
		if (g_nhits)
			return;
	}

	collect_hits_pat(name);
}

static int is_hit(uint64_t v) {
	LONG n = g_nhits < MAX_HITS ? g_nhits : MAX_HITS;
	for (LONG i = 0; i < n; i++) {
		if (g_hits[i] == v)
			return 1;
	}

	return 0;
}

static void add_cand(uint64_t k) {
	for (int i = 0; i < g_ncands; i++) {
		if (g_cands[i] == k)
			return;
	}

	if (g_ncands < MAX_CANDS)
		g_cands[g_ncands++] = k;
}

static int collect_candidates_pass(const char* name, int hinted) {
	g_ncands = 0;
	static uint8_t buf[0x10000];
	uint64_t clo = static_cast<uint64_t>(InterlockedCompareExchange64(&g_class_lo, 0, 0));
	uint64_t chi = static_cast<uint64_t>(InterlockedCompareExchange64(&g_class_hi, 0, 0));
	if (hinted && !(clo && chi > clo))
		return 0;

	DWORD deadline = GetTickCount() + 2500u;
	for (int r = 0; r < g_nregions && g_ncands < MAX_CANDS; r++) {
		if (!hinted && GetTickCount() >= deadline)
			break;

		uint64_t lo = g_regions[r].base;
		uint64_t hi = lo + g_regions[r].size;
		if (g_regions[r].size < 0x1000)
			continue;

		if (hinted) {
			if (hi <= clo || lo >= chi)
				continue;

			if (lo < clo)
				lo = clo & ~7ULL;

			if (hi > chi)
				hi = chi;
		}

		for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
			if (!hinted && GetTickCount() >= deadline)
				break;

			size_t sz = static_cast<size_t>((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
			if (!rr_read(a, buf, sz))
				continue;

			for (size_t i = 0; i + 8 <= sz; i += 8) {
				uint64_t v = 0;
				memcpy(&v, buf + i, 8);
				if (!is_hit(v))
					continue;

				uint64_t k = a + i - 0x10;
				if (class_named(k, name))
					add_cand(k);
			}
		}
	}

	return 1;
}

static void collect_candidates(const char* name) {
	collect_candidates_pass(name, 0);
}

static const char* g_resolve_ns = nullptr;

static int class_in_namespace(uint64_t k, const char* ns) {
	char buf[160] = {};
	if (!ns)
		return 1;

	if (!PL(k))
		return 0;

	uint64_t p = rr_u64(k + 0x18);
	if (ns[0] == '\0') {
		uint8_t b = 1;
		if (!PL(p))
			return 1;

		return rr_read(p, &b, 1) && b == 0;
	}

	if (!PL(p) || rr_cstr(p, buf, sizeof(buf)) <= 0)
		return 0;

	return strcmp(buf, ns) == 0;
}

static int g_typeinfo_state = 0;
static uint64_t g_typeinfo_base = 0;

static int typeinfo_ready() {
	uint64_t base = 0;
	uint32_t size = 0;
	if (g_typeinfo_state)
		return g_typeinfo_state > 0;

	if (!rr_module("GameAssembly.dll", &base, &size) || !PL(base))
		return 0;

	uint32_t lfanew = rr_u32(base + 0x3Cu);
	if (!g_mem_ok || lfanew < 0x40 || lfanew > 0x400) {
		g_typeinfo_state = -1;
		return 0;
	}

	uint32_t timestamp = rr_u32(base + lfanew + 8u);
	uint32_t image_size = rr_u32(base + lfanew + 0x50u);
	if (!g_mem_ok)
		return 0;

	if (timestamp != RR_TYPEINFO_PE_TIMESTAMP || image_size != RR_TYPEINFO_PE_IMAGE_SIZE || size != image_size) {
		dlog("typeinfo table rejected: pe timestamp %08X size %08X (table %08X/%08X, module %08X)",
			timestamp, image_size, RR_TYPEINFO_PE_TIMESTAMP, RR_TYPEINFO_PE_IMAGE_SIZE, size);
		g_typeinfo_state = -1;
		return 0;
	}

	g_typeinfo_base = base;
	g_typeinfo_state = 1;
	dlog("typeinfo table accepted: GameAssembly %llX pe %08X/%08X entries %u",
		static_cast<unsigned long long>(base), timestamp, image_size, static_cast<unsigned>(RR_TYPEINFO_COUNT));
	return 1;
}

static uint64_t typeinfo_class(const char* name, const char* ns) {
	if (!name || !typeinfo_ready())
		return 0;

	for (size_t i = 0; i < RR_TYPEINFO_COUNT; ++i) {
		const sdk_typeinfo* t = &g_sdk_typeinfo_table[i];
		if (strcmp(t->name, name))
			continue;

		if (ns && strcmp(t->ns, ns))
			continue;

		if (static_cast<uint64_t>(t->rva) + 8u > RR_TYPEINFO_PE_IMAGE_SIZE)
			continue;

		uint64_t k = rr_u64(g_typeinfo_base + t->rva);
		char rnm[128] = {};
		if (!PL(k) || !u_class_name(k, rnm, sizeof(rnm)) || !rr_obf_match(rnm, name))
			continue;

		int obf = strcmp(rnm, name) != 0;
		if (!ns) {
			if (!class_in_namespace(k, t->ns) && !(obf && class_in_namespace(k, "")))
				continue;
		} else {
			if (!class_in_namespace(k, ns) && !(obf && class_in_namespace(k, "")))
				continue;
		}

		return k;
	}

	return 0;
}

int rr_typeinfo_state() {
	return g_typeinfo_state;
}

static int name_matches_any(const char* name, const char* want) {
	const char* p = want;
	while (p && *p) {
		const char* bar = strchr(p, '|');
		size_t len = bar ? static_cast<size_t>(bar - p) : strlen(p);
		char one[96];
		if (len > 0 && len < sizeof(one)) {
			memcpy(one, p, len);
			one[len] = 0;
			if (strstr(name, one))
				return 1;
		}

		p = bar ? bar + 1 : nullptr;
	}

	return 0;
}

static int class_field_scan(uint64_t klass, const char* want, int* offset_out) {
	if (!PL(klass))
		return 0;

	uint64_t fields = rr_u64(klass + 0x80);
	if (!PL(fields))
		return 0;

	int count = static_cast<int>(rr_u32(klass + 0x124) & 0xFFFFu);
	if (count <= 0 || count > 4096)
		count = 4096;

	int scanned = 0;
	int check_parent = rr_u64(fields + 0x10) == klass;
	for (int i = 0; i < count; ++i) {
		uint64_t fi = fields + static_cast<uint64_t>(i) * 0x20;
		uint64_t np = rr_u64(fi);
		if (!PL(np))
			break;

		if (check_parent && rr_u64(fi + 0x10) != klass)
			break;

		char name[128] = {};
		if (!rr_read(np, name, sizeof(name) - 1) && rr_cstr(np, name, sizeof(name)) <= 0)
			continue;

		name[sizeof(name) - 1] = 0;
		++scanned;
		InterlockedExchange(&g_resolve_progress.fields, scanned);
		if (name_matches_any(name, want)) {
			if (offset_out)
				*offset_out = static_cast<int>(rr_u32(fi + 0x18));

			return 1;
		}
	}

	return 0;
}

int rr_class_field_offset(uint64_t klass, const char* name) {
	int off = -1;
	if (!class_field_scan(klass, name, &off))
		return -1;

	return off;
}

static int class_has_field(uint64_t klass, const char* want) {
	return class_field_scan(klass, want, nullptr);
}

static int find_names(const char* name, uint64_t* out, int max) {
	size_t len = strlen(name);
	uint8_t pat[128];
	if (len + 2 > sizeof(pat) || max <= 0)
		return 0;

	pat[0] = 0;
	memcpy(pat + 1, name, len);
	pat[len + 1] = 0;
	size_t plen = len + 2;

	static uint8_t buf[0x10000];
	static uint8_t win[0x10000 + 128];
	size_t winlen = 0;
	int found = 0;
	for (uint64_t a = g_name_lo; a < g_name_hi; a += sizeof(buf)) {
		size_t n = static_cast<size_t>((g_name_hi - a) < sizeof(buf) ? (g_name_hi - a) : sizeof(buf));
		if (!rr_read(a, buf, n)) {
			winlen = 0;
			continue;
		}

		memcpy(win + winlen, buf, n);
		size_t total = winlen + n;
		uint64_t base = a - static_cast<uint64_t>(winlen);
		for (size_t i = 0; i + plen <= total && found < max; i++) {
			if (memcmp(win + i, pat, plen) == 0)
				out[found++] = base + i + 1;
		}

		size_t k = (total < plen - 1) ? total : plen - 1;
		memmove(win, win + total - k, k);
		winlen = k;
	}

	return found;
}

static uint64_t find_class_unlocked(const char* name) {
	uint64_t fast = typeinfo_class(name, nullptr);
	if (PL(fast))
		return fast;

	uint64_t names[8];
	int n = find_names(name, names, 8);
	if (!n)
		return 0;

	static uint8_t buf[0x10000];
	for (int c = 0; c < n; c++) {
		uint64_t nameptr = names[c];
		for (uint64_t a = g_name_lo; a < g_name_hi; a += sizeof(buf)) {
			size_t sz = static_cast<size_t>((g_name_hi - a) < sizeof(buf) ? (g_name_hi - a) : sizeof(buf));
			if (!rr_read(a, buf, sz))
				continue;

			for (size_t i = 0; i + 8 <= sz; i += 8) {
				uint64_t v = 0;
				memcpy(&v, buf + i, 8);
				if (v != nameptr)
					continue;

				uint64_t k = a + i - 0x10;
				if (PL(k) && class_named(k, name))
					return k;
			}
		}
	}

	return 0;
}

static uint64_t find_class(const char* name) {
	resolve_lock();
	uint64_t k = find_class_unlocked(name);
	resolve_unlock();
	return k;
}

static uint64_t resolve_named_class_unlocked(const char* name, const char* field) {
	uint64_t fast = typeinfo_class(name, g_resolve_ns);
	if (PL(fast) && class_has_field(fast, field)) {
		dlog("resolve_named %s typeinfo hit %llX", name, static_cast<unsigned long long>(fast));
		resolve_note_class(fast);
		return fast;
	}

	collect_hits_reset();
	resolve_prime_hint();
	snprintf(g_resolve_progress.name, sizeof(g_resolve_progress.name), "%s", name);
	InterlockedExchange(&g_resolve_progress.busy, 1);
	for (int attempt = 0; attempt < 8; ++attempt) {
		InterlockedExchange(&g_resolve_progress.attempt, attempt);
		collect_hits(name);
		InterlockedExchange(&g_resolve_progress.hits, g_nhits < MAX_HITS ? g_nhits : MAX_HITS);
		dlog("resolve_named %s attempt=%d hits=%ld", name, attempt, static_cast<long>(g_nhits < MAX_HITS ? g_nhits : MAX_HITS));
		if (!g_nhits)
			continue;

		for (int hinted = 1; hinted >= 0; --hinted) {
			if (!collect_candidates_pass(name, hinted))
				continue;

			InterlockedExchange(&g_resolve_progress.cands, g_ncands);
			for (int i = 0; i < g_ncands; ++i) {
				if (class_named(g_cands[i], name) &&
					(class_in_namespace(g_cands[i], g_resolve_ns) ||
					(rr_obf_runtime_name(name) && class_in_namespace(g_cands[i], ""))) &&
					class_has_field(g_cands[i], field)) {
					resolve_note_class(g_cands[i]);
					InterlockedExchange(&g_resolve_progress.busy, 0);
					return g_cands[i];
				}
			}
		}

		collect_hits_clear_hint();
	}

	InterlockedExchange(&g_resolve_progress.busy, 0);
	return 0;
}

static uint64_t resolve_named_class(const char* name, const char* field) {
	resolve_lock();
	uint64_t k = resolve_named_class_unlocked(name, field);
	resolve_unlock();
	return k;
}

static uint64_t find_instance_of_unlocked(uint64_t klass, unsigned want_off, const char* want_field_class, uint64_t want_ref) {
	if (!PL(klass))
		return 0;

	if (!g_nregions)
		find_heap_regions();

	build_region_order();
	static uint8_t buf[0x10000];
	for (int oi = 0; oi < g_scan_order_n; ++oi) {
		const rr_heap* r = &g_regions[g_scan_order[oi]];
		if (r->size < 0x1000)
			continue;

		for (uint64_t off = 0; off + 8 <= r->size; off += sizeof(buf)) {
			size_t n = static_cast<size_t>((r->size - off) < sizeof(buf) ? (r->size - off) : sizeof(buf));
			if (!rr_read(r->base + off, buf, n))
				continue;

			for (size_t i = 0; i + 8 <= n; i += 8) {
				uint64_t v = 0;
				memcpy(&v, buf + i, 8);
				if (v != klass)
					continue;

				uint64_t obj = r->base + off + i;
				uint64_t ref = rr_u64(obj + want_off);
				if (!PL(ref))
					continue;

				if (want_ref) {
					if (ref == want_ref)
						return obj;

					continue;
				}

				uint64_t ref_cls = rr_u64(ref);
				if (PL(ref_cls) && class_named(ref_cls, want_field_class))
					return obj;
			}
		}
	}

	return 0;
}

static uint64_t find_instance_of(uint64_t klass, unsigned want_off, const char* want_field_class, uint64_t want_ref) {
	resolve_lock();
	uint64_t inst = find_instance_of_unlocked(klass, want_off, want_field_class, want_ref);
	resolve_unlock();
	return inst;
}

static int probe_class(uint64_t klass) {
	char nm[128] = {};
	u_class_name(klass, nm, sizeof(nm));
	int name_ok = rr_obf_match(nm, "BattleCharacterModel");
	int count = static_cast<int>(rr_u32(klass + 0x124) & 0xFFFFu);
	if (!(name_ok && count > 50)) {
		dlog("probe_class reject 0x%llX name='%s' count=%d", static_cast<unsigned long long>(klass), nm, count);
		return 0;
	}

	return 1;
}

static int probe_camera_class(uint64_t klass) {
	return class_named(klass, "BattleCameraModel") ? 1 : 0;
}

static uint64_t resolve_camera_class(const char* name) {
	resolve_lock();
	uint64_t fast = typeinfo_class(name, nullptr);
	if (PL(fast) && probe_camera_class(fast)) {
		resolve_note_class(fast);
		resolve_unlock();
		return fast;
	}

	resolve_prime_hint();
	collect_hits(name);
	if (g_nhits) {
		for (int hinted = 1; hinted >= 0; --hinted) {
			if (!collect_candidates_pass(name, hinted))
				continue;

			for (int i = 0; i < g_ncands; i++) {
				if (probe_camera_class(g_cands[i])) {
					resolve_note_class(g_cands[i]);
					resolve_unlock();
					return g_cands[i];
				}
			}
		}
	}

	resolve_unlock();
	return 0;
}

static uint64_t resolve_class(const char* name) {
	resolve_lock();
	uint64_t fast = typeinfo_class(name, nullptr);
	if (PL(fast) && probe_class(fast)) {
		resolve_note_class(fast);
		resolve_unlock();
		return fast;
	}

	resolve_prime_hint();
	collect_hits(name);
	snprintf(g_dbg, sizeof(g_dbg), "hits=%ld", static_cast<long>(g_nhits < MAX_HITS ? g_nhits : MAX_HITS));
	if (g_nhits) {
		for (int hinted = 1; hinted >= 0; --hinted) {
			if (!collect_candidates_pass(name, hinted))
				continue;

			snprintf(g_dbg, sizeof(g_dbg), "hits=%ld cands=%d", static_cast<long>(g_nhits < MAX_HITS ? g_nhits : MAX_HITS), g_ncands);
			for (int i = 0; i < g_ncands; i++) {
				if (probe_class(g_cands[i])) {
					snprintf(g_dbg, sizeof(g_dbg), "hits=%ld cands=%d accepted=%llX",
						static_cast<long>(g_nhits < MAX_HITS ? g_nhits : MAX_HITS), g_ncands, static_cast<unsigned long long>(g_cands[i]));
					resolve_note_class(g_cands[i]);
					resolve_unlock();
					return g_cands[i];
				}
			}
		}

		collect_hits_clear_hint();
	}

	resolve_unlock();
	return 0;
}

static int hidden_object_find(uint64_t character, rr_hide_object* out) {
	uint64_t world = g_world;
	if (!PL(world) || rr_u64(world) != g_k_world)
		return 0;

	uint64_t state = rr_u64(character + RR_OFF_CHAR_STATE);
	if (!u_is(state, "BattleCharacterStateModel"))
		return 0;

	uint64_t hidden = rr_u64(state + RR_OFF_STATE_HIDDEN);
	if (!u_is(hidden, "CharacterHideObjectStateModel"))
		return 0;

	uint64_t data = rr_u64(hidden + RR_OFF_HIDDEN_ID_DATA);
	if (!u_is(data, "BattleEntityIdData") && !u_is(data, "IntData"))
		return 0;

	int32_t id = -1;
	if (!rr_read(data + RR_OFF_PRIM_VALUE, &id, sizeof(id)) || id < 0)
		return 0;

	uint64_t dict = rr_u64(world + RR_OFF_WEM_HIDE_OBJECTS);
	uint64_t entries = 0;
	int n = 0;
	int stride = 0;
	if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18)
		return 0;

	uint8_t rows[RR_DICT_ROWS_CAP];
	if (dict_rows(entries, n, 0x18, rows, sizeof(rows)) != n)
		return 0;

	for (int i = 0; i < n; ++i) {
		const uint8_t* entry = rows + static_cast<size_t>(i) * 0x18;
		int32_t key = 0;
		int32_t hash = 0;
		uint64_t obj = 0;
		memcpy(&key, entry + 8, sizeof(key));
		memcpy(&hash, entry, 4);
		if (hash < 0)
			continue;

		memcpy(&obj, entry + 0x10, sizeof(obj));
		if (key != id || !u_is(obj, "HideObjectModel"))
			continue;

		return rr_hide_object_read(obj, id, out) && world == g_world && rr_u64(world) == g_k_world;
	}

	return 0;
}

struct sim_pair {
	uint64_t server;
	uint64_t sim;
};

static sim_pair g_sim_pair[512];
static int g_nsim_pair = 0;

static void build_sim_map() {
	g_nsim_pair = 0;
	if (!PL(g_battle) || !g_k_char)
		return;

	uint64_t dict = rr_u64(g_battle + RR_OFF_BATTLE_MODELS);
	int n = 0;
	int stride = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, &stride) || n <= 0 || n > 4096 || stride < 0x18)
		return;

	static uint8_t buf[0x10000];
	size_t bytes = static_cast<size_t>(n) * static_cast<size_t>(stride);
	if (bytes > sizeof(buf))
		bytes = sizeof(buf);

	int per = static_cast<int>(bytes / static_cast<size_t>(stride));
	if (per <= 0 || !rr_read(entries, buf, bytes))
		return;

	for (int i = 0; i < per && g_nsim_pair < static_cast<int>(sizeof(g_sim_pair) / sizeof(g_sim_pair[0])); ++i) {
		uint64_t ent = 0;
		memcpy(&ent, buf + static_cast<size_t>(i) * static_cast<size_t>(stride) + 0x10, 8);
		if (!PL(ent))
			continue;

		uint64_t ek = rr_u64(ent);
		if (!ek || !class_named(ek, "BattleCharacterEntityModel"))
			continue;

		uint64_t server = rr_u64(ent + 0x18);
		uint64_t sim = rr_u64(ent + 0x20);
		if (!PL(server) || !PL(sim) || rr_u64(sim) != g_k_char)
			continue;

		g_sim_pair[g_nsim_pair].server = server;
		g_sim_pair[g_nsim_pair].sim = sim;
		++g_nsim_pair;
	}
}

static uint64_t sim_for_server(uint64_t server) {
	if (!PL(server))
		return 0;

	for (int i = 0; i < g_nsim_pair; ++i) {
		if (g_sim_pair[i].server == server)
			return g_sim_pair[i].sim;
	}

	return 0;
}

static int resolve_min_ts() {
	if (g_min_ts_ok)
		return 1;

	uint64_t k = typeinfo_class("ReplicationUtil", nullptr);
	uint64_t statics = PL(k) ? u_static_fields(k) : 0;
	int64_t v = 0;
	if (!PL(statics) || !rr_read(statics + RR_OFF_REPLUTIL_MIN_TS, &v, sizeof(v))) {
		dlog("ReplicationUtil.MinTs unresolved, fallback %lld", static_cast<long long>(RR_REPLUTIL_MIN_TS_2026_01_01));
		return 0;
	}

	if (v < 1500000000000LL || v > 2500000000000LL) {
		dlog("ReplicationUtil.MinTs implausible %lld", static_cast<long long>(v));
		return 0;
	}

	g_min_ts = v;
	g_min_ts_ok = 1;
	dlog("ReplicationUtil.MinTs=%lld", static_cast<long long>(v));
	return 1;
}

static int knockout_end_set(uint64_t common) {
	uint64_t ts_obj = rr_u64(common + RR_OFF_COMMON_KNOCKOUT_END_TS);
	int64_t ts = 0;
	if ((!u_is(ts_obj, "TimestampData") && !u_is(ts_obj, "LongData")) ||
		!rr_read(ts_obj + RR_OFF_PRIM_VALUE, &ts, sizeof(ts)))
		return 0;

	if (ts < 1500000000000LL || ts > 2500000000000LL)
		return 0;

	return ts != (g_min_ts_ok ? g_min_ts : RR_REPLUTIL_MIN_TS_2026_01_01);
}

static void fill_entry(ent_cache* c, uint64_t p) {
	memset(c, 0, sizeof(*c));
	c->obj = p;
	c->crouch = -1;
	c->vehicle_id = -1;
	c->local = PL(rr_u64(p + RR_OFF_CHAR_PBM));

	uint8_t head[0x60];
	if (!rr_read(p, head, sizeof(head))) {
		c->obj = 0;
		return;
	}

	uint64_t klass = 0;
	memcpy(&klass, head, 8);
	if (klass != g_k_char) {
		c->obj = 0;
		return;
	}

	memcpy(&c->id, head + RR_OFF_CHAR_ID, 4);
	memcpy(&c->tr, head + RR_OFF_CHAR_TRANSFORM, 8);
	c->skel = rr_u64(p + RR_OFF_CHAR_SKELETON);

	uint64_t sim = sim_for_server(p);
	if (PL(sim)) {
		uint64_t tr = rr_u64(sim + RR_OFF_CHAR_TRANSFORM);
		uint64_t sk = rr_u64(sim + RR_OFF_CHAR_SKELETON);
		if (PL(tr))
			c->tr = tr;

		if (PL(sk))
			c->skel = sk;
	}

	if (!c->local || g_cfg.show_self) {
		rr_hide_object hidden{};
		if (hidden_object_find(p, &hidden)) {
			c->hidden_in_object = 1;
			c->hidden_pos = hidden.pos;
			c->hidden_anchor = hidden.anchor;
		}
	}

	if (!PL(c->tr) && !c->hidden_in_object) {
		c->obj = 0;
		return;
	}

	uint64_t data = rr_u64(p + RR_OFF_CHAR_DATA);
	if (PL(data)) {
		uint64_t common = rr_u64(data + RR_OFF_DATA_COMMON);
		uint64_t pub = rr_u64(data + RR_OFF_DATA_PUBLIC);
		uint64_t private_data = rr_u64(data + RR_OFF_DATA_PRIVATE);
		if (u_is(private_data, "BattleCharacterPrivateData")) {
			uint64_t health = rr_u64(private_data + RR_OFF_PRIVATE_HEALTH);
			if (u_is(health, "IntData"))
				c->health_addr = health + RR_OFF_PRIM_VALUE;
		}

		if (PL(common)) {
			uint64_t ref = rr_u64(common + RR_OFF_COMMON_ROLE);
			uint64_t desc = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
			uint64_t str = PL(desc) ? rr_u64(desc + RR_OFF_DESC_NAME) : 0;
			if (PL(str))
				u_string(str, c->role, sizeof(c->role));

			c->role[sizeof(c->role) - 1] = 0;
			if (!c->role[0]) {
				c->obj = 0;
				return;
			}

			ref = rr_u64(common + RR_OFF_COMMON_ITEM_IN_HANDS);
			desc = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
			str = PL(desc) ? rr_u64(desc + RR_OFF_DESC_NAME) : 0;
			if (PL(str))
				u_string(str, c->weapon, sizeof(c->weapon));

			uint64_t dead_obj = rr_u64(common + RR_OFF_COMMON_IS_DEAD);
			uint8_t dead = 0;
			if (u_is(dead_obj, "BoolData") && rr_read(dead_obj + RR_OFF_PRIM_VALUE, &dead, 1))
				c->dead = dead != 0;

			ref = rr_u64(common + RR_OFF_COMMON_KNOCKOUT_PHASE);
			desc = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
			c->downed = 0;
			if (PL(desc) && u_is(desc, "KnockoutPhaseDescription")) {
				uint64_t id_str = rr_u64(desc + RR_OFF_DESC_NAME);
				char phase[32] = {};
				if (PL(id_str) && u_string(id_str, phase, sizeof(phase)) && !strcmp(phase, "knocked_out") && knockout_end_set(common))
					c->downed = 1;
			}
		}

		if (PL(pub)) {
			uint64_t nd = rr_u64(pub + RR_OFF_PUBLIC_NICKNAME);
			uint64_t ns = PL(nd) ? rr_u64(nd + RR_OFF_PRIM_VALUE) : 0;
			if (PL(ns))
				u_string(ns, c->name, sizeof(c->name));
		}
	}

	uint64_t config = rr_u64(p + RR_OFF_CHAR_CONFIG);
	if (PL(config) && class_named(u_klass(config), "BattleCharacterConfig"))
		c->max_health_addr = config + RR_OFF_CHAR_CONFIG_MAX_HEALTH;

	uint64_t wm = rr_u64(p + RR_OFF_CHAR_WEAPON);
	if (!c->weapon[0] && PL(wm)) {
		uint64_t eq = rr_u64(wm + RR_OFF_WEAPON_ITEM);
		uint64_t ref = PL(eq) ? rr_u64(eq + RR_OFF_WEAPON_ITEM) : 0;
		uint64_t desc = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
		uint64_t str = PL(desc) ? rr_u64(desc + RR_OFF_DESC_NAME) : 0;
		if (PL(str))
			u_string(str, c->weapon, sizeof(c->weapon));

		c->weapon[sizeof(c->weapon) - 1] = 0;
	}

	uint64_t iv = rr_u64(p + RR_OFF_CHAR_INVEH);
	if (PL(iv)) {
		uint64_t eid = rr_u64(iv + RR_OFF_INVEH_ID);
		int v = -1;
		if (PL(eid) && !rr_read(eid + 0x18, &v, sizeof(v)))
			v = -1;

		c->inveh = (v >= 0) ? 1 : 0;
		c->vehicle_id = v;
		if (c->inveh) {
			uint64_t vt = rr_u64(iv + RR_OFF_INVEH_TYPE);
			uint64_t d = PL(vt) ? rr_u64(vt + 0x18) : 0;
			uint64_t s = PL(d) ? rr_u64(d + 0x10) : 0;
			if (PL(s))
				u_string(s, c->veh, sizeof(c->veh));
		}
	}

	uint64_t cr = rr_u64(p + RR_OFF_CHAR_CROUCH);
	if (PL(cr)) {
		uint64_t bd = rr_u64(cr + RR_OFF_CROUCH_BOOL);
		if (PL(bd)) {
			uint8_t b = 0;
			if (rr_read(bd + RR_OFF_PRIM_VALUE, &b, 1))
				c->crouch = b;
		}
	}
}

static int views_updater_why(uint64_t updater, uint64_t battle) {
	if (!PL(updater))
		return -1;

	if (!PL(battle) || rr_u64(updater + RR_OFF_VIEWS_BATTLE) != battle)
		return -2;

	if (!class_named(rr_u64(updater), "BattleEntitiesUpdater"))
		return -3;

	uint64_t model = rr_u64(updater + RR_OFF_VIEWS_MODEL);
	if (!PL(model) || !class_named(rr_u64(model), "BattleModel"))
		return -4;

	if (rr_u64(model + RR_OFF_BATTLE_ENTITIES) != battle)
		return -5;

	uint64_t aim = rr_u64(model + RR_OFF_BATTLE_AIM);
	return (PL(aim) && class_named(rr_u64(aim), "AimTargetModel")) ? 1 : -6;
}

static int views_updater_valid(uint64_t updater, uint64_t battle) {
	return views_updater_why(updater, battle) == 1;
}

struct scene_search_ctx {
	uint64_t needle;
	uint64_t world;
	uint64_t result;
	int updater;
	volatile LONG found;
};

struct scene_range {
	scene_search_ctx* shared;
	uint64_t lo;
	uint64_t hi;
};

static DWORD WINAPI scene_search_thread(LPVOID arg) {
	scene_range* range = static_cast<scene_range*>(arg);
	scene_search_ctx* q = range->shared;
	uint8_t buf[0x10000];
	for (uint64_t a = range->lo; a < range->hi; a += sizeof(buf)) {
		if (InterlockedCompareExchange(&q->found, 0, 0) || q->world != g_world)
			break;

		size_t n = static_cast<size_t>((range->hi - a) < sizeof(buf) ? range->hi - a : sizeof(buf));
		if (!rr_read(a, buf, n))
			continue;

		for (size_t i = 0; i + 8 <= n; i += 8) {
			uint64_t value = 0;
			memcpy(&value, buf + i, 8);
			uint64_t off = q->updater == 2 ? RR_OFF_AIM_BATTLE : (q->updater ? RR_OFF_VIEWS_BATTLE : RR_OFF_BATTLE_WORLD);
			if (value != q->needle || a + i < off)
				continue;

			uint64_t obj = a + i - off;
			int valid = q->updater == 2
				? (class_named(rr_u64(obj), "BattleAimTargetUpdater") && class_named(rr_u64(rr_u64(obj + RR_OFF_AIM_BRAIN)), "CinemachineBrain"))
				: q->updater
				? (views_updater_valid(obj, q->needle) && PL(rr_u64(obj + RR_OFF_VIEWS_CHARACTERS)))
				: (class_named(rr_u64(obj), "BattleEntitiesModel") && PL(rr_u64(obj + RR_OFF_BATTLE_SLOTS)));
			if (valid && q->world == g_world && InterlockedCompareExchange(&q->found, 1, 0) == 0) {
				q->result = obj;
				return 0;
			}
		}
	}

	return 0;
}

static uint64_t scene_search(const battle_scan* scan, uint64_t needle, int updater) {
	if (!PL(needle))
		return 0;

	for (int pass = 0; pass < 2; ++pass) {
		for (int r = 0; r < scan->nregions; ++r) {
			uint64_t lo = scan->regions[r].base;
			uint64_t hi = lo + scan->regions[r].size;
			uint64_t nearlo = needle > 0x40000000ULL ? needle - 0x40000000ULL : 0;
			uint64_t nearhi = needle + 0x40000000ULL;
			if (pass == 0) {
				if (lo < nearlo)
					lo = nearlo;

				if (hi > nearhi)
					hi = nearhi;
			} else if (lo >= nearlo && hi <= nearhi) {
				continue;
			}

			if (hi <= lo || hi - lo < 8)
				continue;

			scene_search_ctx q{};
			q.needle = needle;
			q.world = scan->world;
			q.updater = updater;
			if (hi - lo < 0x100000) {
				scene_range one{ &q, lo, hi };
				scene_search_thread(&one);
				if (q.result)
					return q.result;

				if (scan->world != g_world)
					return 0;

				continue;
			}

			scene_range ranges[SCAN_THREADS];
			HANDLE threads[SCAN_THREADS]{};
			uint64_t words = (hi - lo) / 8;
			for (int i = 0; i < SCAN_THREADS; ++i) {
				ranges[i].shared = &q;
				ranges[i].lo = lo + (words * static_cast<uint64_t>(i) / SCAN_THREADS) * 8;
				ranges[i].hi = lo + (words * static_cast<uint64_t>(i + 1) / SCAN_THREADS) * 8;
				threads[i] = CreateThread(nullptr, 0, scene_search_thread, &ranges[i], 0, nullptr);
				if (!threads[i])
					scene_search_thread(&ranges[i]);
			}

			for (int i = 0; i < SCAN_THREADS; ++i) {
				if (threads[i]) {
					WaitForSingleObject(threads[i], INFINITE);
					CloseHandle(threads[i]);
				}
			}

			if (q.result)
				return q.result;

			if (scan->world != g_world)
				return 0;
		}
	}

	return 0;
}

static uint64_t g_graph_queue[GRAPH_QUEUE];
static uint64_t g_graph_seen[GRAPH_SEEN];

static int graph_seen_add(uint64_t v) {
	uint64_t h = (v >> 4) * 0x9E3779B97F4A7C15ULL;
	size_t i = static_cast<size_t>(h >> 24) & (GRAPH_SEEN - 1);
	for (size_t probe = 0; probe < 32; ++probe) {
		if (g_graph_seen[i] == v)
			return 0;

		if (!g_graph_seen[i]) {
			g_graph_seen[i] = v;
			return 1;
		}

		i = (i + 1) & (GRAPH_SEEN - 1);
	}

	return 0;
}

struct updater_scan_ctx {
	uint64_t battle;
	uint64_t* views_out;
	uint64_t* aim_out;
	int found;
	int c_zet;
	int c_zxq;
	int c_kuc;
	int c_kci;
	int vv;
	int av;
	int rv;
};

static void inspect_updater_obj(updater_scan_ctx* ctx, uint64_t obj, const char* known_name) {
	char name[96];
	if (!PL(obj))
		return;

	if (known_name && known_name[0]) {
		snprintf(name, sizeof(name), "%s", known_name);
	} else {
		uint64_t klass = u_klass(obj);
		if (!PL(klass) || !u_class_name(klass, name, sizeof(name)))
			return;
	}

	if (rr_obf_match(name, "BattleEntitiesUpdater")) {
		++ctx->c_zxq;
		ctx->vv = views_updater_why(obj, ctx->battle);
		if (ctx->vv == 1 && !PL(rr_u64(obj + RR_OFF_VIEWS_CHARACTERS)))
			ctx->vv = -7;

		if (!*ctx->views_out && ctx->vv == 1) {
			*ctx->views_out = obj;
			++ctx->found;
		}

		return;
	}

	if (rr_obf_match(name, "BattleUpdater")) {
		++ctx->c_zet;
		if (PL(g_battle_model) && rr_u64(obj + 0x40) == g_battle_model) {
			InterlockedExchange64(&g_battle_updater, static_cast<LONG64>(obj));
			if (!*ctx->views_out) {
				uint64_t vcand = rr_u64(obj + 0x88);
				ctx->vv = views_updater_why(vcand, ctx->battle);
				if (ctx->vv == 1 && !PL(rr_u64(vcand + RR_OFF_VIEWS_CHARACTERS)))
					ctx->vv = -7;

				if (ctx->vv == 1) {
					*ctx->views_out = vcand;
					++ctx->found;
				}
			}

			if (!*ctx->aim_out) {
				uint64_t acand = rr_u64(obj + 0x2D8);
				if (!PL(acand))
					ctx->av = -1;
				else if (rr_u64(acand + RR_OFF_AIM_BATTLE) != ctx->battle)
					ctx->av = -2;
				else if (!class_named(rr_u64(acand), "BattleAimTargetUpdater"))
					ctx->av = -3;
				else if (!class_named(rr_u64(rr_u64(acand + RR_OFF_AIM_BRAIN)), "CinemachineBrain"))
					ctx->av = -4;
				else {
					ctx->av = 1;
					*ctx->aim_out = acand;
					++ctx->found;
				}
			}
		}

		return;
	}

	if (rr_obf_match(name, "PlayerCityInputStateUpdater")) {
		InterlockedExchange64(&g_city_input_updater, static_cast<LONG64>(obj));
		return;
	}

	if (!*ctx->aim_out && rr_obf_match(name, "BattleAimTargetUpdater")) {
		++ctx->c_kuc;
		if (rr_u64(obj + RR_OFF_AIM_BATTLE) != ctx->battle)
			ctx->av = -2;
		else if (!class_named(rr_u64(rr_u64(obj + RR_OFF_AIM_BRAIN)), "CinemachineBrain"))
			ctx->av = -4;
		else {
			ctx->av = 1;
			*ctx->aim_out = obj;
			++ctx->found;
		}

		return;
	}

	if (rr_obf_match(name, "SpriteRecoilModelUpdater")) {
		++ctx->c_kci;
		uint64_t recoil = rr_u64(obj + RR_OFF_SRMU_RECOIL_MODEL);
		if (PL(recoil) && class_named(u_klass(recoil), "RecoilModel")) {
			ctx->rv = 1;
			InterlockedExchange64(&g_recoil_model, static_cast<LONG64>(recoil));
			InterlockedExchange64(&g_recoil_updater, static_cast<LONG64>(obj));
		} else {
			ctx->rv = -1;
		}
	}
}

static void probe_zex_and_children(updater_scan_ctx* ctx, uint64_t zex) {
	static const unsigned zex_offs[] = { 0x20u, 0x28u, 0x30u, 0x18u, 0x10u };
	if (!PL(zex))
		return;

	inspect_updater_obj(ctx, zex, nullptr);
	for (unsigned k = 0; k < sizeof(zex_offs) / sizeof(zex_offs[0]); ++k) {
		uint64_t p = rr_u64(zex + zex_offs[k]);
		if (PL(p))
			inspect_updater_obj(ctx, p, nullptr);
	}
}

static int is_light_branch_name(const char* name) {
	if (!name || !name[0])
		return 0;

	if (!strncmp(name, "List`1", 6) || !strncmp(name, "Dictionary`2", 12) ||
		!strncmp(name, "Unity", 5) || !strncmp(name, "System.", 7) ||
		!strncmp(name, "TMPro.", 6) || !strncmp(name, "Cinemachine", 11) ||
		!strncmp(name, "Sentry", 6) || strstr(name, "[]"))
		return 0;

	if (strstr(name, "Model") || strstr(name, "Data") ||
		strstr(name, "Description") || strstr(name, "View"))
		return 0;

	return 1;
}

static void probe_list_or_roc(updater_scan_ctx* ctx, uint64_t obj) {
	uint64_t list = obj;
	if (!PL(list))
		return;

	if (!u_is(list, "List`1")) {
		uint64_t inner = rr_u64(list + 0x10);
		if (!PL(inner) || !u_is(inner, "List`1"))
			return;

		list = inner;
	}

	int ln = rr_i32(list + U_LIST_SIZE);
	uint64_t litems = rr_u64(list + U_LIST_ITEMS);
	if (!PL(litems) || ln <= 0)
		return;

	if (ln > 64)
		ln = 64;

	for (int li = 0; li < ln; ++li) {
		uint64_t le = rr_u64(litems + U_ARR_DATA + static_cast<uint64_t>(li) * 8);
		if (!PL(le))
			continue;

		probe_zex_and_children(ctx, le);
		probe_zex_and_children(ctx, rr_u64(le + 0x58));
		probe_zex_and_children(ctx, rr_u64(le + 0x60));
	}
}

static void probe_node_chain(updater_scan_ctx* ctx, uint64_t node) {
	uint8_t nbuf[0x90];
	uint8_t sbuf[0x90];
	if (!PL(node))
		return;

	probe_zex_and_children(ctx, node);
	if (!rr_read(node, nbuf, sizeof(nbuf))) {
		if (!rr_read(node, nbuf, 0x70))
			return;

		memset(nbuf + 0x70, 0, sizeof(nbuf) - 0x70);
	}

	for (unsigned off = 0x10u; off + 8 <= sizeof(nbuf); off += 8) {
		uint64_t sub = 0;
		char sn[96] = {};
		memcpy(&sub, nbuf + off, 8);
		if (!PL(sub))
			continue;

		probe_zex_and_children(ctx, sub);
		if (!u_class_name(u_klass(sub), sn, sizeof(sn)))
			continue;

		if (!strncmp(sn, "List`1", 6) || !strncmp(sn, "ReadOnly", 8)) {
			probe_list_or_roc(ctx, sub);
			continue;
		}

		if (!is_light_branch_name(sn))
			continue;

		if (!rr_read(sub, sbuf, sizeof(sbuf))) {
			if (!rr_read(sub, sbuf, 0x70))
				continue;

			memset(sbuf + 0x70, 0, sizeof(sbuf) - 0x70);
		}

		for (unsigned soff = 0x10u; soff + 8 <= sizeof(sbuf); soff += 8) {
			uint64_t p2 = 0;
			memcpy(&p2, sbuf + soff, 8);
			if (PL(p2))
				probe_zex_and_children(ctx, p2);
		}
	}
}

static int find_updaters_from_game(uint64_t battle, uint64_t* views_out, uint64_t* aim_out) {
	static uint8_t buf[0x500];
	uint64_t inst = g_entry_inst;
	int head = 0;
	int tail = 0;
	int c_lst = 0;
	int c_arr = 0;
	char top_nm[96] = {};
	char agh58[24] = {};
	updater_scan_ctx ctx{};
	DWORD started = GetTickCount();
	ctx.battle = battle;
	ctx.views_out = views_out;
	ctx.aim_out = aim_out;
	*views_out = 0;
	*aim_out = 0;
	if (!PL(inst)) {
		inst = gom_entry();
		if (PL(inst)) {
			g_entry_inst = inst;
			g_k_entry = rr_u64(inst);
		}
	}

	if (!PL(inst) || !PL(battle)) {
		snprintf(g_upd_diag, sizeof(g_upd_diag), "skip inst=0x%llX b=0x%llX", static_cast<unsigned long long>(inst), static_cast<unsigned long long>(battle));
		return 0;
	}

	uint64_t game = rr_u64(inst + RR_OFF_ENTRY_GAME);
	if (!PL(game) || !class_named(rr_u64(game), "Game")) {
		snprintf(g_upd_diag, sizeof(g_upd_diag), "nogame inst=0x%llX g=0x%llX", static_cast<unsigned long long>(inst), static_cast<unsigned long long>(game));
		return 0;
	}

	uint64_t list = rr_u64(game + 0x20);
	int used = 0;
	char names[256] = {};
	probe_node_chain(&ctx, rr_u64(game + 0xD0));
	probe_node_chain(&ctx, rr_u64(game + 0xD8));
	if (PL(list)) {
		char lcn[32] = {};
		u_class_name(u_klass(list), lcn, sizeof(lcn));
		if (u_is(list, "List`1")) {
			uint64_t items = rr_u64(list + U_LIST_ITEMS);
			int n = rr_i32(list + U_LIST_SIZE);
			snprintf(top_nm, sizeof(top_nm), "L%d:", n);
			used = static_cast<int>(strlen(top_nm));
			if (n > 256)
				n = 256;

			for (int i = 0; PL(items) && i < n; ++i) {
				uint64_t it = rr_u64(items + U_ARR_DATA + static_cast<uint64_t>(i) * 8);
				char cn[64] = {};
				if (!PL(it))
					continue;

				if (u_class_name(u_klass(it), cn, sizeof(cn))) {
					if (used < static_cast<int>(sizeof(top_nm)) - 32 && i >= 9 && i < 20)
						used += snprintf(top_nm + used, sizeof(top_nm) - static_cast<size_t>(used), "%s%.4s", (used > 4) ? "," : "", cn);

					if (!strcmp(cn, "agh") && !agh58[0]) {
						uint64_t s58 = rr_u64(it + 0x58);
						if (PL(s58))
							u_class_name(u_klass(s58), agh58, sizeof(agh58));
					}

					if (strlen(names) + strlen(cn) + 2 < sizeof(names))
						snprintf(names + strlen(names), sizeof(names) - strlen(names), "%s%s", names[0] ? "," : "", cn);
				}

				probe_node_chain(&ctx, it);
				if (*views_out && *aim_out)
					break;
			}

			if (agh58[0] && used < static_cast<int>(sizeof(top_nm)) - 16)
				snprintf(top_nm + used, sizeof(top_nm) - static_cast<size_t>(used), "/a:%s", agh58);

			dlog("game updaters (%d): %s", n, names);
		} else {
			snprintf(top_nm, sizeof(top_nm), "%s", lcn[0] ? lcn : "noL");
		}
	}

	if (PL(*views_out) && !InterlockedCompareExchange64(&g_recoil_model, 0, 0)) {
		static const unsigned view_dicts[] = { 0x180u, 0x188u };
		for (unsigned vd = 0; vd < sizeof(view_dicts) / sizeof(view_dicts[0]); ++vd) {
			uint64_t dict = rr_u64(*views_out + view_dicts[vd]);
			int dn = 0;
			int dstride = 0;
			uint64_t dentries = 0;
			if (!PL(dict) || !u_dict(dict, &dn, &dentries, &dstride) || dn <= 0 || dn > 512)
				continue;

			if (dstride < 0x18 || dstride > 0x40)
				continue;

			int val_off = dstride - 8;
			for (int i = 0; i < dn; ++i) {
				uint64_t entry = dentries + static_cast<uint64_t>(i) * static_cast<uint64_t>(dstride);
				if (rr_i32(entry) < 0)
					continue;

				uint64_t nho = rr_u64(entry + static_cast<uint64_t>(val_off));
				if (!PL(nho))
					continue;

				uint64_t col = rr_u64(nho + 0x68);
				if (!PL(col))
					continue;

				if (!u_is(col, "List`1"))
					col = rr_u64(col + 0x10);

				if (!PL(col) || !u_is(col, "List`1"))
					continue;

				int ln = rr_i32(col + U_LIST_SIZE);
				uint64_t litems = rr_u64(col + U_LIST_ITEMS);
				if (!PL(litems) || ln <= 0 || ln > 64)
					continue;

				for (int li = 0; li < ln; ++li) {
					uint64_t u = rr_u64(litems + U_ARR_DATA + static_cast<uint64_t>(li) * 8);
					inspect_updater_obj(&ctx, u, nullptr);
					if (InterlockedCompareExchange64(&g_recoil_model, 0, 0))
						break;
				}

				if (InterlockedCompareExchange64(&g_recoil_model, 0, 0))
					break;
			}

			if (InterlockedCompareExchange64(&g_recoil_model, 0, 0))
				break;
		}
	}

	if (!*views_out || !*aim_out || !InterlockedCompareExchange64(&g_recoil_model, 0, 0)) {
		uint64_t bu = static_cast<uint64_t>(InterlockedCompareExchange64(&g_battle_updater, 0, 0));
		memset(g_graph_seen, 0, sizeof(g_graph_seen));
		if (PL(bu) && graph_seen_add(bu))
			g_graph_queue[tail++] = bu;

		if (PL(*views_out) && graph_seen_add(*views_out))
			g_graph_queue[tail++] = *views_out;

		if (PL(*aim_out) && graph_seen_add(*aim_out))
			g_graph_queue[tail++] = *aim_out;

		if (tail == 0) {
			uint64_t gl = rr_u64(game + 0x20);
			if (PL(gl) && u_is(gl, "List`1")) {
				int n = rr_i32(gl + U_LIST_SIZE);
				uint64_t items = rr_u64(gl + U_LIST_ITEMS);
				if (PL(items) && n > 0) {
					if (n > 256)
						n = 256;

					for (int i = 0; i < n && tail < GRAPH_QUEUE; ++i) {
						uint64_t it = rr_u64(items + U_ARR_DATA + static_cast<uint64_t>(i) * 8);
						if (PL(it) && graph_seen_add(it))
							g_graph_queue[tail++] = it;
					}
				}
			}

			uint64_t d0 = rr_u64(game + 0xD0);
			uint64_t d8 = rr_u64(game + 0xD8);
			if (PL(d0) && graph_seen_add(d0) && tail < GRAPH_QUEUE)
				g_graph_queue[tail++] = d0;

			if (PL(d8) && graph_seen_add(d8) && tail < GRAPH_QUEUE)
				g_graph_queue[tail++] = d8;
		}

		while (head < tail && head < 1024 && (GetTickCount() - started) < 120) {
			uint64_t obj = g_graph_queue[head++];
			uint64_t klass = 0;
			char name[96];
			if (!rr_read(obj, buf, 0x40))
				continue;

			memcpy(&klass, buf, 8);
			if (!PL(klass) || !u_class_name(klass, name, sizeof(name)))
				continue;

			inspect_updater_obj(&ctx, obj, name);
			if (rr_obf_match(name, "BattleAimTargetUpdater") ||
				rr_obf_match(name, "SpriteRecoilModelUpdater"))
				continue;

			if (rr_obf_match(name, "BattleEntitiesUpdater") &&
				InterlockedCompareExchange64(&g_recoil_model, 0, 0))
				continue;

			if (*views_out && *aim_out && InterlockedCompareExchange64(&g_recoil_model, 0, 0))
				break;

			if (strstr(name, "[]")) {
				uint64_t len = rr_u64(obj + U_ARR_LEN);
				if (static_cast<int>(len) > c_arr)
					c_arr = static_cast<int>(len);

				if (len > 256)
					continue;

				for (uint64_t base = 0; base < len && tail < GRAPH_QUEUE;) {
					uint64_t chunk = len - base;
					if (chunk > (sizeof(buf) / 8))
						chunk = sizeof(buf) / 8;

					if (!rr_read(obj + U_ARR_DATA + base * 8, buf, static_cast<size_t>(chunk * 8)))
						break;

					for (uint64_t k = 0; k < chunk && tail < GRAPH_QUEUE; ++k) {
						uint64_t p = 0;
						memcpy(&p, buf + k * 8, 8);
						if (PL(p) && graph_seen_add(p))
							g_graph_queue[tail++] = p;
					}

					base += chunk;
				}

				continue;
			}

			if (!strncmp(name, "List`1", 6) || !strncmp(name, "Dictionary`2", 12)) {
				++c_lst;
				if (!strncmp(name, "List`1", 6)) {
					int lsz = rr_i32(obj + U_LIST_SIZE);
					uint64_t items = rr_u64(obj + U_LIST_ITEMS);
					if (lsz >= 0 && lsz <= 256 && PL(items) && graph_seen_add(items) && tail < GRAPH_QUEUE)
						g_graph_queue[tail++] = items;
				} else {
					int n = 0;
					int stride = 0;
					uint64_t entries = 0;
					if (u_dict(obj, &n, &entries, &stride) && n > 0 && n <= 256 && stride >= 0x18 && stride <= 0x40) {
						int voff = stride - 8;
						for (int i = 0; i < n && tail < GRAPH_QUEUE; ++i) {
							uint64_t p = rr_u64(entries + static_cast<uint64_t>(i) * static_cast<uint64_t>(stride) + static_cast<uint64_t>(voff));
							if (PL(p) && graph_seen_add(p))
								g_graph_queue[tail++] = p;
						}
					}
				}

				continue;
			}

			if (strstr(name, "Model") || strstr(name, "Data") ||
				strstr(name, "Description") || strstr(name, "View") ||
				!strncmp(name, "Unity", 5) || !strncmp(name, "System.", 7) || !strncmp(name, "TMPro.", 6) ||
				!strncmp(name, "Cinemachine", 11) || !strncmp(name, "Sentry", 6) ||
				rr_obf_match(name, "GameModel") || rr_obf_match(name, "BattleModel") ||
				rr_obf_match(name, "BattleEntitiesModel") || rr_obf_match(name, "WorldEntitiesModel") ||
				rr_obf_match(name, "BattleCharacterModel") || rr_obf_match(name, "BattleCharacterEntityModel") ||
				rr_obf_match(name, "BattleScreenContent") || rr_obf_match(name, "References") ||
				rr_obf_match(name, "ComputedReferences") || rr_obf_match(name, "PhysicsSceneModel") ||
				rr_obf_match(name, "PhysicsData") || rr_obf_match(name, "TimeModel") ||
				rr_obf_match(name, "BattleInputModel") || rr_obf_match(name, "PlayerRotationInputModel") ||
				rr_obf_match(name, "PlayerMovementInputModel") || rr_obf_match(name, "PlayerClientModel") ||
				rr_obf_match(name, "PlayerEntityModel") || rr_obf_match(name, "RecoilModel") ||
				rr_obf_match(name, "AimTargetModel") || rr_obf_match(name, "SettlementModel"))
				continue;

			size_t span = sizeof(buf);
			while (span >= 0x40 && !rr_read(obj, buf, span))
				span >>= 1;

			if (span < 0x40)
				continue;

			for (size_t off = 0x10; off + 8 <= span && tail < GRAPH_QUEUE; off += 8) {
				uint64_t p = 0;
				memcpy(&p, buf + off, 8);
				if (PL(p) && graph_seen_add(p))
					g_graph_queue[tail++] = p;
			}
		}
	}

	snprintf(g_upd_diag, sizeof(g_upd_diag),
		"h=%d/%d lst=%d arr=%d top=%s zet=%d zxq=%d kuc=%d kci=%d vv=%d av=%d rv=%d ms=%lu",
		head, tail, c_lst, c_arr, top_nm[0] ? top_nm : "-", ctx.c_zet, ctx.c_zxq, ctx.c_kuc, ctx.c_kci,
		ctx.vv, ctx.av, ctx.rv, static_cast<unsigned long>(GetTickCount() - started));
	dlog("updaters from game: visited=%d views=%llX aim=%llX in %lu ms", head,
		static_cast<unsigned long long>(*views_out), static_cast<unsigned long long>(*aim_out),
		static_cast<unsigned long>(GetTickCount() - started));
	return ctx.found;
}

static DWORD WINAPI battle_scan_worker(LPVOID p) {
	battle_scan* scan = static_cast<battle_scan*>(p);
	uint64_t battle = scan->battle;
	if (!PL(battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != scan->world)
		battle = scene_search(scan, scan->world, 0);

	if (battle && scan->world == g_world) {
		InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_battle), static_cast<LONG64>(battle));
		uint64_t updater = scene_search(scan, battle, 1);
		if (updater && scan->world == g_world && battle == g_battle)
			InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_views_updater), static_cast<LONG64>(updater));

		uint64_t aim = scene_search(scan, battle, 2);
		if (aim && scan->world == g_world && battle == g_battle)
			InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_aim_updater), static_cast<LONG64>(aim));
	}

	free(scan);
	InterlockedExchange(&g_battle_scan_busy, 0);
	return 0;
}

static void cache_roster_identity(ent_cache* stage, int count) {
	uint64_t battle = g_battle;
	if (!PL(battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != g_world)
		return;

	uint64_t slots = rr_u64(battle + RR_OFF_BATTLE_SLOTS);
	uint64_t dict = PL(slots) ? rr_u64(slots + 0x18) : 0;
	int n = 0;
	int stride = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18)
		return;

	uint8_t rows[RR_DICT_ROWS_CAP];
	n = dict_rows(entries, n, 0x18, rows, sizeof(rows));
	for (int i = 0; i < n; ++i) {
		const uint8_t* e = rows + static_cast<size_t>(i) * 0x18;
		int32_t key = 0;
		uint64_t slot = 0;
		memcpy(&key, e + 8, 4);
		memcpy(&slot, e + 0x10, 8);
		if (!PL(slot))
			continue;

		int j = 0;
		for (; j < count && stage[j].id != key; ++j) {}
		if (j == count)
			continue;

		uint64_t data = rr_u64(slot + 0x10);
		uint64_t idref = PL(data) ? rr_u64(data + 0x20) : 0;
		int32_t id = -1;
		if (!PL(idref) || !rr_read(idref + 0x18, &id, sizeof(id)) || id != key)
			continue;

		if (!stage[j].name[0]) {
			uint64_t nick = rr_u64(slot + RR_OFF_SLOTMODEL_NICKNAME);
			if (PL(nick))
				u_string(nick, stage[j].name, sizeof(stage[j].name));
		}

		uint64_t pid = rr_u64(data + RR_OFF_SLOT_PUBLIC_ID);
		long long value = 0;
		if (PL(pid) && rr_read(pid + RR_OFF_PRIM_VALUE, &value, sizeof(value)) && value > 0)
			stage[j].public_id = value;

		uint64_t ref = rr_u64(data + RR_OFF_SLOT_CLAN_TAG);
		uint64_t str = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
		if (PL(str))
			u_string(str, stage[j].clan_tag, sizeof(stage[j].clan_tag));
	}
}

static rr_roster_entry g_roster_all[RR_ROSTER_MAX];
static int g_roster_all_n = 0;
static DWORD g_roster_all_at = 0;

static void cache_roster_all() {
	static rr_roster_entry fresh[RR_ROSTER_MAX];
	uint64_t battle = g_battle;
	if (!PL(battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != g_world)
		return;

	uint64_t slots = rr_u64(battle + RR_OFF_BATTLE_SLOTS);
	uint64_t dict = PL(slots) ? rr_u64(slots + 0x18) : 0;
	int n = 0;
	int stride = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18)
		return;

	uint8_t rows[RR_DICT_ROWS_CAP];
	n = dict_rows(entries, n, 0x18, rows, sizeof(rows));
	int count = 0;
	for (int i = 0; i < n && count < RR_ROSTER_MAX; ++i) {
		const uint8_t* e = rows + static_cast<size_t>(i) * 0x18;
		int32_t hash = 0;
		int32_t key = 0;
		uint64_t slot = 0;
		memcpy(&hash, e, 4);
		memcpy(&key, e + 8, 4);
		memcpy(&slot, e + 0x10, 8);
		if (hash < 0 || key <= 0 || !PL(slot))
			continue;

		uint64_t data = rr_u64(slot + 0x10);
		uint64_t idref = PL(data) ? rr_u64(data + 0x20) : 0;
		int32_t id = -1;
		if (!PL(idref) || !rr_read(idref + 0x18, &id, sizeof(id)) || id != key)
			continue;

		rr_roster_entry* r = &fresh[count];
		memset(r, 0, sizeof(*r));
		r->id = id;
		uint64_t nick = rr_u64(slot + RR_OFF_SLOTMODEL_NICKNAME);
		if (PL(nick))
			u_string(nick, r->name, sizeof(r->name));

		if (!r->name[0])
			continue;

		uint64_t ref = rr_u64(data + RR_OFF_SLOT_CLAN_TAG);
		uint64_t str = PL(ref) ? rr_u64(ref + RR_OFF_REF_VALUE) : 0;
		if (PL(str))
			u_string(str, r->clan, sizeof(r->clan));

		count++;
	}

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	if (count > 0)
		memcpy(g_roster_all, fresh, static_cast<size_t>(count) * sizeof(fresh[0]));

	g_roster_all_n = count;
	g_roster_all_at = GetTickCount();
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);
}

struct rt_node {
	uint64_t parent;
	float size[2];
	float anchor_min[2];
	float anchor_max[2];
	float anchored[2];
	float pivot[2];
};

static rr_map_snap g_map{};
static DWORD g_map_at = 0;

static int unit_range(const float* v) {
	return std::isfinite(v[0]) && std::isfinite(v[1]) && v[0] >= 0.0f && v[0] <= 1.0f && v[1] >= 0.0f && v[1] <= 1.0f;
}

static int read_rt_node(uint64_t native, rt_node* n) {
	uint8_t buf[0xF0];
	if (!PL(native) || !rr_read(native, buf, sizeof(buf)))
		return 0;

	memcpy(&n->parent, buf + RR_NATIVE_RT_PARENT, 8);
	memcpy(n->size, buf + RR_NATIVE_RT_SIZE, 8);
	memcpy(n->anchor_min, buf + RR_NATIVE_RT_ANCHOR_MIN, 8);
	memcpy(n->anchor_max, buf + RR_NATIVE_RT_ANCHOR_MAX, 8);
	memcpy(n->anchored, buf + RR_NATIVE_RT_ANCHORED_POS, 8);
	memcpy(n->pivot, buf + RR_NATIVE_RT_PIVOT, 8);
	if (!std::isfinite(n->size[0]) || !std::isfinite(n->size[1]) || n->size[0] < 1.0f || n->size[1] < 1.0f ||
		n->size[0] >= 10000.0f || n->size[1] >= 10000.0f)
		return 0;

	if (!unit_range(n->anchor_min) || !unit_range(n->anchor_max) || !unit_range(n->pivot))
		return 0;

	if (n->anchor_max[0] + 0.001f < n->anchor_min[0] || n->anchor_max[1] + 0.001f < n->anchor_min[1])
		return 0;

	return std::isfinite(n->anchored[0]) && std::isfinite(n->anchored[1]);
}

void game_map_update(int vw, int vh) {
	rr_map_snap m{};
	rt_node chain[16];
	int depth = 0;
	int state = 0;
	float v[4]{};
	float scale = 0.0f;
	float off_x = 0.0f;
	float off_y = 0.0f;
	float px = 0.0f;
	float py = 0.0f;
	float pw = 0.0f;
	float ph = 0.0f;
	uint64_t bm = g_battle_model;
	uint64_t dialog = 0;
	uint64_t cfg = 0;
	uint64_t var = 0;
	uint64_t container = 0;
	uint64_t native = 0;
	uint64_t cur = 0;
	DWORD now = GetTickCount();
	if ((now - g_map_at) < 50)
		return;

	g_map_at = now;
	if (vw < 320 || vh < 240 || !PL(bm))
		goto publish;

	dialog = rr_u64(bm + RR_OFF_BATTLE_MAP_DIALOG);
	cfg = rr_u64(bm + RR_OFF_BATTLE_MAP_CONFIG);
	if (!PL(dialog) || !PL(cfg))
		goto publish;

	state = rr_i32(dialog + RR_OFF_SCREEN_STATE);
	if (!g_mem_ok || state < 0 || state > 1)
		goto publish;

	m.fullscreen = state == 1;
	var = rr_u64(cfg + (m.fullscreen ? RR_OFF_MAPCFG_FULLSCREEN : RR_OFF_MAPCFG_MINIMAP));
	if (!PL(var) || !rr_read(var + RR_OFF_MAPVAR_POSITION, v, sizeof(v)))
		goto publish;

	if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]) || !std::isfinite(v[3]) || v[3] < 1.0f || v[3] > 10000.0f)
		goto publish;

	container = rr_u64(var + RR_OFF_MAPVAR_CONTAINER);
	native = PL(container) ? rr_u64(container + RR_OFF_UNITY_CACHED_PTR) : 0;
	cur = native;
	while (depth < 16 && read_rt_node(cur, &chain[depth])) {
		uint64_t parent = chain[depth].parent;
		++depth;
		if (!PL(parent) || parent == cur)
			break;

		cur = parent;
	}

	if (depth < 3)
		goto publish;

	pw = chain[depth - 1].size[0];
	ph = chain[depth - 1].size[1];
	if (pw < 320.0f || ph < 240.0f)
		goto publish;

	scale = fminf(static_cast<float>(vh) / ph, static_cast<float>(vw) / pw);
	if (!std::isfinite(scale) || scale < 0.1f || scale > 8.0f)
		goto publish;

	off_x = (static_cast<float>(vw) - pw * scale) * 0.5f;
	off_y = (static_cast<float>(vh) - ph * scale) * 0.5f;
	for (int k = depth - 2; k >= 0; --k) {
		const rt_node* n = &chain[k];
		float nx = n->anchored[0] + ((n->anchor_max[0] - n->anchor_min[0]) * n->pivot[0] + n->anchor_min[0]) * pw + px - n->pivot[0] * n->size[0];
		float ny = n->anchored[1] + ((n->anchor_max[1] - n->anchor_min[1]) * n->pivot[1] + n->anchor_min[1]) * ph + py - n->pivot[1] * n->size[1];
		px = nx;
		py = ny;
		pw = n->size[0];
		ph = n->size[1];
	}

	m.rect_x = scale * px + off_x;
	m.rect_y = (chain[depth - 1].size[1] - py - ph) * scale + off_y;
	m.rect_w = pw * scale;
	m.rect_h = ph * scale;
	m.clip_x = fmaxf(m.rect_x, 0.0f);
	m.clip_y = fmaxf(m.rect_y, 0.0f);
	m.clip_w = fminf(m.rect_x + m.rect_w, static_cast<float>(vw)) - m.clip_x;
	m.clip_h = fminf(m.rect_y + m.rect_h, static_cast<float>(vh)) - m.clip_y;
	if (!std::isfinite(m.rect_x) || !std::isfinite(m.rect_y) || m.rect_w < 1.0f || m.rect_h < 1.0f || m.clip_w < 1.0f || m.clip_h < 1.0f ||
		m.rect_w >= static_cast<float>(vw) * 8.0f || m.rect_h >= static_cast<float>(vh) * 8.0f)
		goto publish;

	m.pos_x = v[0];
	m.pos_z = v[1];
	m.rotation_deg = v[2];
	m.camera_size = v[3];
	m.valid = 1;
publish:
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	g_map = m;
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);
}

int game_map_get(rr_map_snap* out) {
	if (!out)
		return 0;

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	*out = g_map;
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	return out->valid;
}

int game_map_project(const rr_map_snap* m, float wx, float wz, float* sx, float* sy) {
	if (!m || !m->valid || m->camera_size < 1.0f || m->rect_h < 1.0f)
		return 0;

	float rad = m->rotation_deg * (3.14159265f / 180.0f);
	float c = cosf(rad);
	float s = sinf(rad);
	float k = m->rect_h / (2.0f * m->camera_size);
	float dx = wx - m->pos_x;
	float dz = wz - m->pos_z;
	float up = (dx * s + dz * c) * k;
	float x = (dx * c - dz * s) * k + (m->rect_w * 0.5f + m->rect_x);
	float y = (m->rect_h * 0.5f + m->rect_y) - up;
	if (!std::isfinite(x) || !std::isfinite(y))
		return 0;

	*sx = x;
	*sy = y;
	return x >= m->clip_x && x < m->clip_x + m->clip_w && y >= m->clip_y && y < m->clip_y + m->clip_h;
}

int game_roster_all(rr_roster_entry* out, int max) {
	if (!out || max <= 0)
		return 0;

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	int n = g_roster_all_n < max ? g_roster_all_n : max;
	if ((GetTickCount() - g_roster_all_at) > 5000)
		n = 0;

	if (n > 0)
		memcpy(out, g_roster_all, static_cast<size_t>(n) * sizeof(*out));

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	return n;
}

static int read_mesh_array(uint64_t address, void* dst, size_t size) {
	for (size_t off = 0; off < size;) {
		size_t part = size - off;
		if (part > 0x10000)
			part = 0x10000;

		if (!rr_read(address + off, static_cast<uint8_t*>(dst) + off, part))
			return 0;

		off += part;
	}

	return 1;
}

static void cache_root_chain(ent_cache* e, uint64_t native) {
	uint64_t h = rr_u64(native + 0x28);
	int idx = rr_i32(native + 0x30);
	uint8_t header[0x28];
	if (!PL(h) || !rr_read(h + 0x10, header, sizeof(header)))
		return;

	int count = 0;
	uint64_t matrices = 0;
	uint64_t parents_addr = 0;
	uint64_t pointers = 0;
	memcpy(&count, header, 4);
	memcpy(&matrices, header + 8, 8);
	memcpy(&parents_addr, header + 0x10, 8);
	memcpy(&pointers, header + 0x20, 8);
	if (count < 1 || count > 2048 || idx < 0 || idx >= count || !PL(matrices) || !PL(parents_addr) || !PL(pointers))
		return;

	if (rr_u64(pointers + static_cast<uint64_t>(idx) * 8) != native)
		return;

	int parents[2048];
	if (!read_mesh_array(parents_addr, parents, static_cast<size_t>(count) * sizeof(parents[0])))
		return;

	int len = 0;
	int cur = idx;
	while (cur >= 0 && cur < count && len < RR_ROOT_CHAIN_MAX) {
		e->root_chain[len++] = cur;
		cur = parents[cur];
	}

	if (cur != -1)
		return;

	e->root_h = h;
	e->root_native = native;
	e->root_idx = idx;
	e->root_trs_addr = matrices;
	e->root_par_addr = parents_addr;
	e->root_ptr_addr = pointers;
	e->root_chain_len = len;
}

static void cache_mesh_span(ent_cache* e, const int* parents, int count) {
	int first = count;
	int last = -1;
	for (int i = 0; i < 5 + RR_CHAM_BONES + 1; ++i) {
		int index = i < 5 ? e->mesh_idx[i] : i < 5 + RR_CHAM_BONES ? e->cham_idx[i - 5] : (e->root_h == e->mesh_h ? e->root_idx : -1);
		int depth = 0;
		while (index >= 0 && index < count && depth++ < 128) {
			if (index < first)
				first = index;

			if (index > last)
				last = index;

			index = parents[index];
		}

		if (index != -1)
			return;
	}

	e->mesh_first = first;
	e->mesh_span = last - first + 1;
}

static int native_joint_belongs(uint64_t native, uint64_t hierarchy, int index) {
	uint8_t fields[12];
	uint64_t owner = 0;
	int slot = 0;
	if (!PL(native) || !rr_read(native + 0x28, fields, sizeof(fields)))
		return 0;

	memcpy(&owner, fields, 8);
	memcpy(&slot, fields + 8, 4);
	return owner == hierarchy && slot == index;
}

static void diag_validate_bone_names(const int* map, const uint64_t* slots) {
	if (!g_pose_diag_enabled)
		return;

	for (int b = 0; b < RR_CHAM_BONES; ++b) {
		if (map[b] < 0)
			continue;

		uint64_t native = slots[map[b]];
		uint64_t object = PL(native) ? rr_u64(native + 0x20) : 0;
		char name[128];
		if (!PL(object) || !ascii_at(rr_u64(object + 0x50), name, sizeof(name)))
			continue;

		++g_pose_diag.named_joints;
		if (strcmp(name, rr_cham_bones[b].name)) {
			++g_pose_diag.mismatched_joints;
			++g_pose_diag.mismatch_by_bone[b];
		}
	}
}

static void cache_cham_rig(ent_cache* e, const ent_cache* previous) {
	uint64_t h = e->mesh_h;
	uint64_t matrices = rr_u64(h + 0x18);
	uint64_t parent_addr = rr_u64(h + 0x20);
	uint64_t pointer_addr = rr_u64(h + 0x30);
	int count = rr_i32(h + 0x10);
	if (count < 1 || count > 2048 || !PL(matrices) || !PL(parent_addr) || !PL(pointer_addr))
		return;

	int parents[2048];
	int map[RR_CHAM_BONES];
	uint64_t slots[2048];
	if (!read_mesh_array(pointer_addr, slots, static_cast<size_t>(count) * sizeof(slots[0])) ||
		!read_mesh_array(parent_addr, parents, static_cast<size_t>(count) * sizeof(parents[0])))
		return;

	int spine2 = e->mesh_idx[3];
	if (spine2 < 0 || spine2 >= count)
		return;

	map[0] = parents[spine2];
	map[1] = spine2;
	map[2] = e->mesh_idx[2];
	map[3] = e->mesh_idx[1];
	map[4] = e->mesh_idx[0];
	for (int b = 0; b < 5; ++b) {
		if (map[b] < 0 || map[b] >= count || !PL(slots[map[b]]) || (b > 0 && parents[map[b]] != map[b - 1]))
			return;
	}

	if (previous && previous->cham_ready && previous->mesh_native[0] == e->mesh_native[0]) {
		int valid = 1;
		int complete = 1;
		for (int b = 0; b < 5; ++b) {
			if (previous->cham_idx[b] != map[b])
				valid = 0;
		}

		for (int b = 0; b < RR_CHAM_BONES; ++b) {
			int idx = previous->cham_idx[b];
			if (idx < 0 && !rr_cham_bones[b].required) {
				complete = 0;
				continue;
			}

			if (idx < 0 || idx >= count || !PL(previous->cham_native[b]) || slots[idx] != previous->cham_native[b] ||
				!native_joint_belongs(slots[idx], h, idx)) {
				valid = 0;
				break;
			}
		}

		if (valid && complete && rr_rig_mapping_valid(previous->cham_idx, parents, count)) {
			memcpy(e->cham_idx, previous->cham_idx, sizeof(e->cham_idx));
			memcpy(e->cham_native, previous->cham_native, sizeof(e->cham_native));
			cache_mesh_span(e, parents, count);
			e->cham_ready = 1;
			return;
		}
	}

	for (int b = 5; b < RR_CHAM_BONES; ++b)
		map[b] = -1;

	for (int i = 0; i < count; ++i) {
		if (!PL(slots[i]) || !rr_rig_descendant(parents, count, i, map[0]) || !native_joint_belongs(slots[i], h, i))
			continue;

		uint64_t object = rr_u64(slots[i] + 0x20);
		char name[128];
		if (!PL(object) || !ascii_at(rr_u64(object + 0x50), name, sizeof(name)))
			continue;

		for (int b = 0; b < RR_CHAM_BONES; ++b) {
			if (strcmp(name, rr_cham_bones[b].name))
				continue;

			if (map[b] == -2)
				break;

			if (map[b] >= 0 && map[b] != i) {
				if (g_pose_diag_enabled) {
					++g_pose_diag.mapping_ambiguous;
					++g_pose_diag.ambiguous_by_bone[b];
				}

				if (rr_cham_bones[b].required)
					return;

				map[b] = -2;
				break;
			}

			map[b] = i;
			if (g_pose_diag_enabled)
				++g_pose_diag.mapping_joints;

			break;
		}
	}

	for (int b = 0; b < RR_CHAM_BONES; ++b) {
		if (map[b] < 0)
			map[b] = -1;
	}

	rr_rig_prune_optional(map, parents, count);
	if (!rr_rig_mapping_valid(map, parents, count))
		return;

	diag_validate_bone_names(map, slots);
	for (int b = 0; b < RR_CHAM_BONES; ++b) {
		e->cham_idx[b] = map[b];
		e->cham_native[b] = map[b] >= 0 ? slots[map[b]] : 0;
	}

	cache_mesh_span(e, parents, count);
	e->cham_ready = 1;
}

static void cache_mesh_views(ent_cache* stage, int count) {
	static ent_cache previous[RR_MAX_PLAYERS];
	int previous_count = 0;
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	previous_count = g_ncache;
	if (previous_count > 0)
		memcpy(previous, g_cache, static_cast<size_t>(previous_count) * sizeof(previous[0]));

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	uint64_t updater = g_views_updater;
	uint64_t battle = g_battle;
	uint64_t dict = 0;
	uint64_t entries = 0;
	int n = 0;
	int stride = 0;
	if (!views_updater_valid(updater, battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != g_world)
		goto retain;

	dict = rr_u64(updater + RR_OFF_VIEWS_CHARACTERS);
	if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18)
		goto retain;

	{
		uint8_t rows[RR_DICT_ROWS_CAP];
		n = dict_rows(entries, n, 0x18, rows, sizeof(rows));
		for (int i = 0; i < n; ++i) {
			const uint8_t* e = rows + static_cast<size_t>(i) * 0x18;
			int32_t key = 0;
			uint64_t view = 0;
			memcpy(&key, e + 8, 4);
			memcpy(&view, e + 0x10, 8);
			if (!PL(view))
				continue;

			int j = 0;
			for (; j < count && stage[j].id != key; ++j) {}
			if (j == count || !class_named(rr_u64(view), "BattleCharacterEntityView"))
				continue;

			uint64_t movement = rr_u64(view + RR_OFF_VIEW_MOVEMENT);
			uint64_t root_tr = PL(movement) ? rr_u64(movement + RR_OFF_MOVEMENT_TRANSFORM) : 0;
			uint64_t root_native = PL(root_tr) ? rr_u64(root_tr + RR_OFF_UNITY_CACHED_PTR) : 0;
			if (PL(root_native))
				cache_root_chain(&stage[j], root_native);

			uint64_t anim = rr_u64(view + RR_OFF_VIEW_ANIMATION);
			uint64_t head = PL(anim) ? rr_u64(anim + 0x28) : 0;
			uint64_t torso = PL(anim) ? rr_u64(anim + 0x30) : 0;
			if (!PL(head) || !PL(torso))
				continue;

			uint64_t transforms[5] = { rr_u64(head + 0x28), rr_u64(head + 0x20),
				rr_u64(torso + 0x30), rr_u64(torso + 0x28), rr_u64(torso + 0x20) };
			uint64_t hierarchy = 0;
			uint64_t natives[5]{};
			int indices[5]{};
			int ok = 1;
			for (int k = 0; k < 5; ++k) {
				uint64_t native = PL(transforms[k]) ? rr_u64(transforms[k] + 0x10) : 0;
				uint64_t h = PL(native) ? rr_u64(native + 0x28) : 0;
				int idx = PL(native) ? rr_i32(native + 0x30) : -1;
				int capacity = PL(h) ? rr_i32(h + 0x10) : 0;
				uint64_t pointers = PL(h) ? rr_u64(h + 0x30) : 0;
				if (!PL(h) || (k && h != hierarchy) || capacity < 1 || capacity > 2048 || idx < 0 || idx >= capacity ||
					!PL(pointers) || rr_u64(pointers + static_cast<uint64_t>(idx) * 8) != native) {
					ok = 0;
					break;
				}

				hierarchy = h;
				indices[k] = idx;
				natives[k] = native;
			}

			if (ok) {
				stage[j].mesh_h = hierarchy;
				memcpy(stage[j].mesh_idx, indices, sizeof(indices));
				memcpy(stage[j].mesh_native, natives, sizeof(natives));
				stage[j].mesh_view_at = GetTickCount();
				InterlockedExchange(&g_mesh_views_seen, 1);
				if ((g_cfg.show_skeleton || g_cfg.cham_on || g_cfg.aa_on || g_cfg.sa_on) && (!stage[j].local || g_cfg.show_self)) {
					const ent_cache* old = nullptr;
					for (int q = 0; q < previous_count; ++q) {
						if (previous[q].obj == stage[j].obj && previous[q].mesh_h == hierarchy && previous[q].cham_ready) {
							old = &previous[q];
							break;
						}
					}

					cache_cham_rig(&stage[j], old);
				}
			}
		}
	}

retain:
	for (int j = 0; j < count; ++j) {
		if (stage[j].mesh_h && stage[j].cham_ready)
			continue;

		for (int q = 0; q < previous_count; ++q) {
			const ent_cache* old = &previous[q];
			if (old->obj != stage[j].obj || old->id != stage[j].id ||
				!old->mesh_view_at || GetTickCount() - old->mesh_view_at > 1500 || !PL(old->mesh_h))
				continue;

			if (stage[j].mesh_h && (stage[j].mesh_h != old->mesh_h || stage[j].mesh_native[0] != old->mesh_native[0]))
				break;

			int capacity = rr_i32(old->mesh_h + 0x10);
			uint64_t slots = rr_u64(old->mesh_h + 0x30);
			if (capacity < 1 || capacity > 2048 || !PL(slots))
				break;

			int valid = 1;
			for (int k = 0; k < 5; ++k) {
				int idx = old->mesh_idx[k];
				if (idx < 0 || idx >= capacity || !PL(old->mesh_native[k]) || rr_u64(slots + static_cast<uint64_t>(idx) * 8) != old->mesh_native[k]) {
					valid = 0;
					break;
				}
			}

			if (!valid)
				break;

			if (!stage[j].mesh_h) {
				stage[j].mesh_h = old->mesh_h;
				memcpy(stage[j].mesh_idx, old->mesh_idx, sizeof(old->mesh_idx));
				memcpy(stage[j].mesh_native, old->mesh_native, sizeof(old->mesh_native));
				stage[j].mesh_view_at = old->mesh_view_at;
			}

			if (old->cham_ready) {
				ent_cache validated = *old;
				validated.cham_ready = 0;
				cache_cham_rig(&validated, old);
				if (validated.cham_ready) {
					memcpy(stage[j].cham_idx, validated.cham_idx, sizeof(validated.cham_idx));
					memcpy(stage[j].cham_native, validated.cham_native, sizeof(validated.cham_native));
					stage[j].mesh_first = validated.mesh_first;
					stage[j].mesh_span = validated.mesh_span;
					stage[j].cham_ready = 1;
				}
			}

			break;
		}
	}
}

static int dict_looks_valid(uint64_t dict) {
	if (!PL(dict))
		return 0;

	uint64_t k = u_klass(dict);
	if (!PL(k))
		return 0;

	char nm[64];
	if (!u_class_name(k, nm, sizeof(nm)))
		return 0;

	return strstr(nm, "Dictionary") != nullptr;
}

static int probe_world_class(uint64_t klass) {
	char nm[128] = {};
	u_class_name(klass, nm, sizeof(nm));
	int name_ok = rr_obf_match(nm, "WorldEntitiesModel");
	int count = static_cast<int>(rr_u32(klass + 0x124) & 0xFFFFu);
	if (!(name_ok && count > 100)) {
		dlog("probe_world reject 0x%llX name='%s' fields=0x%llX count=%d",
			static_cast<unsigned long long>(klass), nm, static_cast<unsigned long long>(rr_u64(klass + 0x80)), count);
		return 0;
	}

	return 1;
}

static uint64_t resolve_world_class() {
	resolve_lock();
	uint64_t fast = typeinfo_class("WorldEntitiesModel", nullptr);
	if (PL(fast) && probe_world_class(fast)) {
		dlog("resolve_world typeinfo hit %llX", static_cast<unsigned long long>(fast));
		resolve_unlock();
		return fast;
	}

	collect_hits("WorldEntitiesModel");
	dlog("resolve_world hits=%ld", static_cast<long>(g_nhits < MAX_HITS ? g_nhits : MAX_HITS));
	if (!g_nhits) {
		resolve_unlock();
		return 0;
	}

	collect_candidates("WorldEntitiesModel");
	dlog("resolve_world cands=%d", g_ncands);
	for (int i = 0; i < g_ncands; i++) {
		if (probe_world_class(g_cands[i])) {
			uint64_t out = g_cands[i];
			resolve_unlock();
			return out;
		}
	}

	dlog("resolve_world no candidate accepted");
	resolve_unlock();
	return 0;
}

static DWORD g_world_scan_deadline = 0;
static volatile LONG g_world_region_cursor = 0;
static uint64_t g_world_slice_off = 0;

struct world_scan_ctx {
	volatile LONG stop;
	volatile LONG found;
	uint64_t result;
	volatile LONG best_live;
	uint64_t best;
	DWORD deadline;
};

struct world_range {
	world_scan_ctx* shared;
	uint64_t lo;
	uint64_t hi;
};

static DWORD WINAPI world_scan_thread(LPVOID arg) {
	world_range* r = static_cast<world_range*>(arg);
	world_scan_ctx* s = r->shared;
	uint8_t buf[0x10000];
	for (uint64_t a = r->lo; a < r->hi; a += sizeof(buf)) {
		if (InterlockedCompareExchange(&s->stop, 0, 0))
			break;

		if (s->deadline && GetTickCount() > s->deadline)
			break;

		size_t sz = static_cast<size_t>((r->hi - a) < sizeof(buf) ? (r->hi - a) : sizeof(buf));
		if (!rr_read(a, buf, sz))
			continue;

		for (size_t i = 0; i + 8 <= sz; i += 8) {
			uint64_t v = 0;
			memcpy(&v, buf + i, 8);
			if (v != g_k_world)
				continue;

			uint64_t w = a + i;
			uint64_t dict = rr_u64(w + RR_OFF_WEM_BATTLE_CHARS);
			if (!dict_looks_valid(dict))
				continue;

			int n = 0;
			int stride = 0;
			int live = 0;
			int has_local = 0;
			uint64_t entries = 0;
			if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18)
				continue;

			for (int k = 0; k < n; ++k) {
				uint64_t obj = rr_u64(entries + static_cast<uint64_t>(k) * stride + 0x10);
				if (!PL(obj) || rr_u64(obj) != g_k_char)
					continue;

				++live;
				if (PL(rr_u64(obj + RR_OFF_CHAR_PBM)))
					has_local = 1;
			}

			if (has_local) {
				if (InterlockedCompareExchange(&s->found, 1, 0) == 0)
					s->result = w;

				InterlockedExchange(&s->stop, 1);
				return 0;
			}

			if (live > s->best_live) {
				s->best_live = live;
				s->best = w;
			}
		}
	}

	return 0;
}

static uint64_t world_scan_range(uint64_t lo, uint64_t hi) {
	if (!g_k_world || hi <= lo)
		return 0;

	world_scan_ctx shared{};
	shared.deadline = g_world_scan_deadline ? g_world_scan_deadline : GetTickCount() + 2500;
	for (int r = 0; r < g_nregions && !shared.found; r++) {
		if (g_regions[r].size < 0x1000)
			continue;

		uint64_t rlo = g_regions[r].base;
		uint64_t rhi = rlo + g_regions[r].size;
		if (rhi <= lo || rlo >= hi)
			continue;

		uint64_t a0 = (rlo > lo ? rlo : lo) & ~static_cast<uint64_t>(7);
		uint64_t a1 = rhi < hi ? rhi : hi;
		if (a1 <= a0)
			continue;

		if (a1 - a0 < 0x200000) {
			world_range one{ &shared, a0, a1 };
			world_scan_thread(&one);
			continue;
		}

		uint64_t span = (a1 - a0) / SCAN_THREADS;
		if (span < 0x10000)
			span = 0x10000;

		world_range parts[SCAN_THREADS];
		HANDLE th[SCAN_THREADS];
		for (int i = 0; i < SCAN_THREADS; i++) {
			parts[i].shared = &shared;
			parts[i].lo = a0 + span * static_cast<uint64_t>(i);
			parts[i].hi = (i == SCAN_THREADS - 1) ? a1 : a0 + span * static_cast<uint64_t>(i + 1);
			th[i] = CreateThread(nullptr, 0, world_scan_thread, &parts[i], 0, nullptr);
		}

		WaitForMultipleObjects(SCAN_THREADS, th, TRUE, INFINITE);
		for (int i = 0; i < SCAN_THREADS; i++)
			CloseHandle(th[i]);
	}

	if (shared.found)
		return shared.result;

	return 0;
}

static uint64_t find_world_instance() {
	if (!g_k_world)
		return 0;

	g_world_scan_deadline = GetTickCount() + 3000;
	uint64_t hint = PL(g_world) ? g_world : (g_saved_pid == g_rr_pid ? g_saved_world : 0);
	if (PL(hint)) {
		const uint64_t window = 0x08000000ULL;
		uint64_t lo = hint > window ? hint - window : 0;
		uint64_t found = world_scan_range(lo, hint + window);
		if (found)
			return found;

		const uint64_t arena = 0x10000000ULL;
		uint64_t base = hint & ~(arena - 1);
		for (int ring = 1; ring <= 4; ++ring) {
			if (GetTickCount() > g_world_scan_deadline)
				return 0;

			for (int dir = -1; dir <= 1; dir += 2) {
				uint64_t a = base + static_cast<uint64_t>(dir) * static_cast<uint64_t>(ring) * arena;
				if (a < 0x10000)
					continue;

				found = world_scan_range(a, a + arena);
				if (found)
					return found;
			}
		}
	}

	if (GetTickCount() > g_world_scan_deadline || g_nregions <= 0)
		return 0;

	int start = static_cast<int>(static_cast<DWORD>(InterlockedCompareExchange(&g_world_region_cursor, 0, 0)) % static_cast<DWORD>(g_nregions));
	uint64_t off = g_world_slice_off;
	for (int n = 0; n < g_nregions; n++) {
		int idx = (start + n) % g_nregions;
		uint64_t base = g_regions[idx].base;
		uint64_t size = g_regions[idx].size;
		if (size < 0x1000)
			continue;

		if (idx != start)
			off = 0;

		while (off < size) {
			uint64_t b = off + 0x4000000ULL;
			if (b > size)
				b = size;

			uint64_t found = world_scan_range(base + off, base + b);
			if (found) {
				InterlockedExchange(&g_world_region_cursor, 0);
				g_world_slice_off = 0;
				return found;
			}

			if (GetTickCount() > g_world_scan_deadline) {
				InterlockedExchange(&g_world_region_cursor, idx);
				g_world_slice_off = off;
				return 0;
			}

			off = b;
			g_world_slice_off = off;
		}

		off = 0;
		g_world_slice_off = 0;
		InterlockedExchange(&g_world_region_cursor, static_cast<LONG>((idx + 1) % g_nregions));
	}

	InterlockedExchange(&g_world_region_cursor, 0);
	g_world_slice_off = 0;
	return 0;
}

static uint64_t find_camera_scan() {
	if (!g_k_cam)
		return 0;

	float lp[3];
	int have_lp = 0;
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	for (int i = 0; i < g_ncache; i++) {
		if (!g_cache[i].local)
			continue;

		if (rr_read(g_cache[i].tr + RR_OFF_CTM_X, lp, sizeof(lp)))
			have_lp = 1;

		break;
	}

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	if (!have_lp)
		return 0;

	uint64_t best = 0;
	float best_d = 1e30f;
	static uint8_t buf[0x10000];
	for (int pass = 0; pass < 2; ++pass) {
		uint64_t radius = 512ULL << 20;
		uint64_t near_lo = g_world > radius ? g_world - radius : 0;
		uint64_t near_hi = g_world + radius;
		for (int r = 0; r < g_nregions; r++) {
			uint64_t lo = g_regions[r].base;
			uint64_t hi = lo + g_regions[r].size;
			if (g_regions[r].size < 0x1000)
				continue;

			if (pass == 0 && PL(g_world)) {
				if (lo < near_lo)
					lo = near_lo;

				if (hi > near_hi)
					hi = near_hi;

				if (lo >= hi)
					continue;
			} else if (pass == 0) {
				continue;
			}

			for (uint64_t a = lo; a < hi; a += sizeof(buf)) {
				size_t sz = static_cast<size_t>((hi - a) < sizeof(buf) ? (hi - a) : sizeof(buf));
				if (!rr_read(a, buf, sz))
					continue;

				for (size_t i = 0; i + 8 <= sz; i += 8) {
					uint64_t v = 0;
					memcpy(&v, buf + i, 8);
					if (v != g_k_cam)
						continue;

					uint64_t c = a + i;
					if (!camera_validate(c))
						continue;

					float cp[3];
					if (!rr_read(c + RR_OFF_CAM_POS, cp, sizeof(cp)))
						continue;

					float dx = cp[0] - lp[0];
					float dy = cp[1] - lp[1];
					float dz = cp[2] - lp[2];
					float d = sqrtf(dx * dx + dy * dy + dz * dz);
					if (d < best_d) {
						best_d = d;
						best = c;
					}
				}
			}
		}

		if (best && best_d < 30.0f)
			break;
	}

	if (best_d >= 30.0f)
		best = 0;

	if (best)
		snprintf(g_dbg, sizeof(g_dbg), "cam=%llX d=%.1f", static_cast<unsigned long long>(best), best_d);

	return best;
}

static int cache_from_entities() {
	if (!PL(g_battle) || !g_k_char || !PL(g_world))
		return -1;

	uint64_t battle_klass = rr_u64(g_battle);
	if (!battle_klass || !class_named(battle_klass, "BattleEntitiesModel"))
		return -1;

	uint64_t world_ref = rr_u64(g_battle + RR_OFF_BATTLE_WORLD);
	if (PL(world_ref) && world_ref != g_world)
		return -1;

	uint64_t dict = rr_u64(g_battle + RR_OFF_BATTLE_MODELS);
	if (!PL(dict))
		return -1;

	int n = 0;
	int stride = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, &stride) || n <= 0 || n > 4096 || stride < 0x18)
		return -1;

	static uint8_t buf[0x10000];
	size_t bytes = static_cast<size_t>(n) * static_cast<size_t>(stride);
	if (bytes > sizeof(buf))
		bytes = sizeof(buf);

	int per = static_cast<int>(bytes / static_cast<size_t>(stride));
	if (per <= 0 || !rr_read(entries, buf, bytes))
		return -1;

	int count = 0;
	for (int i = 0; i < per && count < RR_MAX_PLAYERS; i++) {
		uint64_t obj = 0;
		memcpy(&obj, buf + static_cast<size_t>(i) * static_cast<size_t>(stride) + 0x10, 8);
		if (!PL(obj))
			continue;

		uint64_t model = 0;
		uint64_t klass = rr_u64(obj);
		if (klass == g_k_char) {
			model = obj;
		} else if (klass && class_named(klass, "BattleCharacterEntityModel")) {
			uint64_t sim = rr_u64(obj + RR_OFF_ENTITY_SIM);
			if (PL(sim) && rr_u64(sim) == g_k_char)
				model = sim;
		}

		if (!model)
			continue;

		ent_cache tmp{};
		fill_entry(&tmp, model);
		if (!tmp.obj)
			continue;

		int dup = 0;
		for (int k = 0; k < count; ++k) {
			if (g_stage[k].obj == tmp.obj) {
				dup = 1;
				break;
			}
		}

		if (dup)
			continue;

		g_stage[count++] = tmp;
	}

	if (count == 0)
		return -1;

	cache_roster_identity(g_stage, count);
	cache_mesh_views(g_stage, count);

	LONG seated = 0;
	for (int si = 0; si < count; ++si) {
		if (g_stage[si].inveh) {
			seated = 1;
			break;
		}
	}

	InterlockedExchange(&g_any_seated, seated);
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	memcpy(g_cache, g_stage, sizeof(ent_cache) * static_cast<size_t>(count));
	g_ncache = count;
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	if (count)
		g_anchor = g_cache[0].obj;

	return count;
}

static int cache_from_world() {
	if (!PL(g_world) || !g_k_world)
		return -1;

	uint64_t klass = 0;
	uint64_t dict = 0;
	if (!rr_read(g_world, &klass, sizeof(klass)))
		return -2;

	if (klass != g_k_world)
		return -1;

	if (!rr_read(g_world + RR_OFF_WEM_BATTLE_CHARS, &dict, sizeof(dict)))
		return -2;

	if (!PL(dict))
		return -1;

	uint64_t dict_class = 0;
	if (!rr_read(dict, &dict_class, sizeof(dict_class)))
		return -2;

	if (!PL(dict_class))
		return -1;

	char dict_name[64];
	if (!u_class_name(dict_class, dict_name, sizeof(dict_name)))
		return -2;

	if (!strstr(dict_name, "Dictionary"))
		return -1;

	int used = 0;
	if (!rr_read(dict + U_DICT_COUNT, &used, sizeof(used)) || used < 0 || used > 4096)
		return -2;

	if (used == 0) {
		if (g_cs_ready)
			EnterCriticalSection(&g_cache_cs);

		g_ncache = 0;
		if (g_cs_ready)
			LeaveCriticalSection(&g_cache_cs);

		return 0;
	}

	int n = 0;
	int stride = 0;
	uint64_t entries = 0;
	if (!u_dict(dict, &n, &entries, &stride))
		return -2;

	if (n <= 0 || n > 4096 || stride < 0x18)
		return -2;

	static uint8_t buf[0x10000];
	size_t bytes = static_cast<size_t>(n) * static_cast<size_t>(stride);
	if (bytes > sizeof(buf))
		bytes = sizeof(buf);

	int per = static_cast<int>(bytes / static_cast<size_t>(stride));
	if (per <= 0 || !rr_read(entries, buf, bytes))
		return -2;

	int count = 0;
	for (int i = 0; i < per && count < RR_MAX_PLAYERS; i++) {
		uint64_t obj = 0;
		memcpy(&obj, buf + static_cast<size_t>(i) * static_cast<size_t>(stride) + 0x10, 8);
		if (!PL(obj))
			continue;

		ent_cache tmp{};
		fill_entry(&tmp, obj);
		if (!tmp.obj)
			continue;

		g_stage[count++] = tmp;
	}

	cache_roster_identity(g_stage, count);
	cache_mesh_views(g_stage, count);

	LONG seated = 0;
	for (int si = 0; si < count; ++si) {
		if (g_stage[si].inveh) {
			seated = 1;
			break;
		}
	}

	InterlockedExchange(&g_any_seated, seated);
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	memcpy(g_cache, g_stage, sizeof(ent_cache) * static_cast<size_t>(count));
	g_ncache = count;
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	if (count)
		g_anchor = g_cache[0].obj;

	return count;
}

static DWORD WINAPI char_scan_thread(LPVOID param) {
	scan_ctx* s = static_cast<scan_ctx*>(param);
	uint8_t buf[0x10000];
	for (uint64_t a = s->lo; a < s->hi; a += sizeof(buf)) {
		LONG deadline = InterlockedCompareExchange(&g_scan_deadline, 0, 0);
		if (deadline && GetTickCount() >= static_cast<DWORD>(deadline))
			return 0;

		size_t n = static_cast<size_t>((s->hi - a) < sizeof(buf) ? (s->hi - a) : sizeof(buf));
		if (!rr_read(a, buf, n))
			continue;

		for (size_t i = 0; i + 8 <= n; i += 8) {
			uint64_t v = 0;
			memcpy(&v, buf + i, 8);
			if (v != g_k_char)
				continue;

			uint64_t p = a + i;
			if (!PL(rr_u64(p)))
				continue;

			LONG idx = InterlockedIncrement(&g_scan_idx) - 1;
			if (idx < RR_MAX_PLAYERS)
				fill_entry(&g_stage[idx], p);
		}
	}

	return 0;
}

static int scan_window(uint64_t lo, uint64_t hi) {
	if (lo >= hi)
		return 0;

	LONG before = g_scan_idx;
	scan_ctx s[SCAN_THREADS];
	HANDLE th[SCAN_THREADS];
	uint64_t span = (hi - lo) / SCAN_THREADS;
	if (span < 0x10000)
		span = 0x10000;

	for (int i = 0; i < SCAN_THREADS; i++) {
		s[i].lo = lo + span * static_cast<uint64_t>(i);
		s[i].hi = (i == SCAN_THREADS - 1) ? hi : lo + span * static_cast<uint64_t>(i + 1);
		s[i].count = 0;
		th[i] = CreateThread(nullptr, 0, char_scan_thread, &s[i], 0, nullptr);
	}

	WaitForMultipleObjects(SCAN_THREADS, th, TRUE, INFINITE);
	for (int i = 0; i < SCAN_THREADS; i++)
		CloseHandle(th[i]);

	return static_cast<int>(g_scan_idx - before);
}

static int instance_scan_locked(uint64_t lo, uint64_t hi) {
	if (!g_k_char)
		return 0;

	if (PL(g_world)) {
		build_sim_map();
		int wc = cache_from_world();
		static DWORD roster_all_at = 0;
		DWORD t = GetTickCount();
		if (g_cfg.pl_on && (t - roster_all_at) >= 1000) {
			roster_all_at = t;
			cache_roster_all();
		}

		if (wc <= 0) {
			static DWORD roster_log_at = 0;
			if ((t - roster_log_at) >= 2000) {
				roster_log_at = t;
				dlog("roster: world=%llX battle=%llX cache_from_world=%d sim=%d",
					static_cast<unsigned long long>(g_world), static_cast<unsigned long long>(g_battle), wc, g_nsim_pair);
			}
		}

		if (wc < 0)
			wc = cache_from_entities();

		if (wc >= 0) {
			InterlockedExchange(&g_roster_count, wc);
			InterlockedExchange(&g_roster_stamp, static_cast<LONG>(GetTickCount()));
			return wc;
		}

		if (wc == -2) {
			if (g_cs_ready)
				EnterCriticalSection(&g_cache_cs);

			int count = g_ncache;
			if (g_cs_ready)
				LeaveCriticalSection(&g_cache_cs);

			return count;
		}

		g_world = 0;
		if (g_cs_ready)
			EnterCriticalSection(&g_cache_cs);

		g_ncache = 0;
		g_nvehicles = 0;
		if (g_cs_ready)
			LeaveCriticalSection(&g_cache_cs);

		return 0;
	}

	if (g_k_world)
		return 0;

	int total = 0;
	if (g_nregions > 0) {
		int start = static_cast<int>(static_cast<DWORD>(InterlockedCompareExchange(&g_region_cursor, 0, 0)) % static_cast<DWORD>(g_nregions));
		DWORD deadline = GetTickCount() + SCAN_BUDGET_MS;
		InterlockedExchange(&g_scan_deadline, static_cast<LONG>(deadline));
		for (int k = 0; k < g_nregions; k++) {
			int i = (start + k) % g_nregions;
			total += scan_window(g_regions[i].base, g_regions[i].base + g_regions[i].size);
			if (GetTickCount() >= deadline) {
				InterlockedExchange(&g_region_cursor, static_cast<LONG>((i + 1) % g_nregions));
				break;
			}
		}

		InterlockedExchange(&g_scan_deadline, 0);
	} else {
		total = scan_window(lo, hi);
	}

	int limit = (total < RR_MAX_PLAYERS) ? total : RR_MAX_PLAYERS;
	int n = 0;
	for (int i = 0; i < limit; i++) {
		if (!g_stage[i].obj)
			continue;

		if (n != i)
			g_stage[n] = g_stage[i];

		n++;
	}

	g_stage_n = n;
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	memcpy(g_cache, g_stage, sizeof(ent_cache) * static_cast<size_t>(n));
	g_ncache = n;
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	if (n)
		g_anchor = g_cache[0].obj;

	return n;
}

static int instance_scan(uint64_t lo, uint64_t hi) {
	if (!g_k_char)
		return 0;

	if (g_cs_ready)
		EnterCriticalSection(&g_roster_cs);

	int n = instance_scan_locked(lo, hi);
	if (g_cs_ready)
		LeaveCriticalSection(&g_roster_cs);

	return n;
}

static uint64_t loot_delegate_value(uint64_t func, int direct_offset, const char* closure) {
	if (!u_is(func, "Func`1"))
		return 0;

	uint64_t target = rr_u64(func + 0x20);
	if (closure && u_is(target, closure))
		return rr_u64(target + static_cast<uint64_t>(direct_offset));

	if (!u_is(target, "<>c__DisplayClass5_0`1"))
		return 0;

	uint64_t en = rr_u64(target + 0x10);
	int index = rr_i32(target + 0x18);
	if (!u_is(en, "Enum`1"))
		return 0;

	uint64_t list = rr_u64(en + 0x10);
	if (!u_is(list, "List`1"))
		return 0;

	int count = rr_i32(list + 0x18);
	uint64_t array = rr_u64(list + 0x10);
	if (!PL(array) || count < 0 || count > 100000 || index < 0 || index >= count || rr_u64(array + 0x18) < static_cast<uint64_t>(count))
		return 0;

	return rr_u64(array + 0x20 + static_cast<uint64_t>(index) * 8);
}

uint64_t rr_delegate_value(uint64_t func, int direct_offset, const char* closure) {
	return loot_delegate_value(func, direct_offset, closure);
}

static void cargo_describe(uint64_t desc, loot_cache* m) {
	char name[24] = {};
	if (!u_is(desc, "CargoDescription"))
		return;

	int rare = rr_i32(desc + RR_OFF_CARGO_DESC_RARE);
	if (g_mem_ok && rare >= 0 && rare <= 6)
		m->rarity = rare;

	int32_t reward = rr_i32(desc + RR_OFF_CARGO_DESC_EXCHANGE);
	if (g_mem_ok && reward > 0 && reward <= 100000000)
		m->price = reward;

	if (u_string(rr_u64(desc + RR_OFF_ENUMITEM_ID), name, sizeof(name)) && name[0])
		snprintf(m->name, sizeof(m->name), "%s", name);
}

static DWORD shey_plot_published_at = 0;
static uint64_t shey_plot_published_world = 0;
static DWORD shey_cash_at = 0;
static uint64_t shey_cash_world = 0;
static int shey_cash_count = 0;
static loot_cache shey_cash_saved[512];

static int shey_marker_reserve(float* scores, int begin, int* total, int limit, float score, int have_origin) {
	if (begin < 0 || begin > RR_MAX_WORLD_MARKERS || *total < begin || *total > RR_MAX_WORLD_MARKERS)
		return -1;

	if (limit > RR_MAX_WORLD_MARKERS - begin)
		limit = RR_MAX_WORLD_MARKERS - begin;

	if (limit <= 0)
		return -1;

	return rr_world_marker_reserve(scores, begin, total, limit, score, have_origin);
}

static int shey_position(uint64_t address, rr_v3* p) {
	return rr_read(address, p, sizeof(*p)) && std::isfinite(p->x) && std::isfinite(p->y) && std::isfinite(p->z) &&
		fabsf(p->x) <= 500000.0f && fabsf(p->y) <= 500000.0f && fabsf(p->z) <= 500000.0f;
}

static int shey_cash_node(uint64_t model, int32_t id, loot_cache* out) {
	uint64_t desc = 0;
	uint64_t amount = 0;
	int32_t actual = 0;
	int32_t cash = 0;
	memset(out, 0, sizeof(*out));
	if (!u_is(model, "CashLootNodeModel") || !shey_ptr(model, 0x18, &desc) ||
		!u_is(desc, "LocationCashLootNodeDescription") || !rr_read(desc + 0x20, &actual, 4) || actual != id ||
		!shey_ptr(model, 0x10, &amount) || !u_is(amount, "IntData") ||
		!rr_read(amount + 0x18, &cash, 4) || static_cast<uint32_t>(cash) > 1000000000u ||
		!shey_position(desc + 0x24, &out->pos))
		return 0;

	out->id = id;
	out->kind = 11;
	out->obj = model;
	out->desc = desc;
	out->cat = RR_LC_MONEY;
	out->price = cash;
	snprintf(out->name, sizeof(out->name), "Money table");
	snprintf(out->icon, sizeof(out->icon), "@money");
	return 1;
}

static int shey_cash_collect(uint64_t world, DWORD now, loot_cache* staged, int* count) {
	static shey_dict_row rows[16384];
	uint64_t battle = g_battle;
	int sources_ok = 0;
	*count = 0;
	for (int source = 0; source < 2; ++source) {
		int n = 0;
		if (!source) {
			if (!u_is(battle, "BattleEntitiesModel") || rr_u64(battle + 0x60) != world ||
				!shey_dict_field(battle, 0x50, 16384, rows, &n))
				continue;
		} else if (!shey_dict_field(world, 0x268, 512, rows, &n)) {
			continue;
		}

		sources_ok |= 1 << source;
		for (int i = 0; i < n; ++i) {
			int32_t id = static_cast<int32_t>(rows[i].key);
			loot_cache item{};
			if (id <= 0)
				continue;

			uint64_t model = rows[i].value;
			if (!source) {
				if (!u_is(model, "BuyerCashLootNodeEntityModel"))
					continue;

				if (!shey_ptr(model, 0x18, &model))
					model = 0;
			}

			int j = 0;
			for (; j < *count; ++j) {
				if (staged[j].id == id)
					break;
			}

			if (j != *count)
				continue;

			if (!shey_cash_node(model, id, &item)) {
				if (shey_cash_world != world)
					continue;

				int old = 0;
				for (; old < shey_cash_count; ++old) {
					if (shey_cash_saved[old].id == id && shey_cash_saved[old].shey_source == source &&
						(!model || shey_cash_saved[old].obj == model) && (now - shey_cash_saved[old].shey_at) < 1000)
						break;
				}

				if (old == shey_cash_count)
					continue;

				item = shey_cash_saved[old];
			} else {
				item.shey_at = now;
				item.shey_source = source;
			}

			if (*count >= 512)
				return 0;

			staged[(*count)++] = item;
		}
	}

	if (!sources_ok)
		return 0;

	if (shey_cash_world == world) {
		for (int i = 0; i < shey_cash_count; ++i) {
			const loot_cache* old = &shey_cash_saved[i];
			if ((sources_ok & (1 << old->shey_source)) || (now - old->shey_at) >= 1000)
				continue;

			int j = 0;
			for (; j < *count; ++j) {
				if (staged[j].id == old->id)
					break;
			}

			if (j == *count && *count < 512)
				staged[(*count)++] = *old;
		}
	}

	return battle == g_battle && world == g_world && rr_u64(world) == g_k_world;
}

static void shey_cash_markers(uint64_t world, DWORD now, const rr_v3* origin, int have_origin, float range2, loot_cache* staged, float* distances, int* total) {
	static loot_cache fresh[512];
	int count = 0;
	int start = *total;
	if (shey_cash_collect(world, now, fresh, &count)) {
		memcpy(shey_cash_saved, fresh, static_cast<size_t>(count) * sizeof(*fresh));
		shey_cash_count = count;
		shey_cash_world = world;
		shey_cash_at = now;
	}

	if (shey_cash_world != world || (now - shey_cash_at) >= 1000)
		return;

	for (int i = 0; i < shey_cash_count; ++i) {
		const loot_cache* m = &shey_cash_saved[i];
		if ((now - m->shey_at) >= 1000)
			continue;

		float dx = m->pos.x - origin->x;
		float dy = m->pos.y - origin->y;
		float dz = m->pos.z - origin->z;
		float d2 = dx * dx + dy * dy + dz * dz;
		if (have_origin && d2 > range2)
			continue;

		int at = shey_marker_reserve(distances, start, total, RR_MAX_WORLD_MARKERS / 4, d2, have_origin);
		if (at >= 0)
			staged[at] = *m;
	}
}

struct shey_plot_bundle {
	uint64_t world;
	uint64_t dict;
	DWORD at;
	int ninfos;
	int nmarkers;
	rr_plot_info infos[RR_PLOT_MAX_INFOS];
	loot_cache markers[RR_MAX_WORLD_MARKERS / 4];
};

static shey_plot_bundle shey_plots_saved;

static int shey_plot_collect(uint64_t world, DWORD now, const rr_v3* origin, int have_origin, int want_info, int want_markers, float info_range2, float marker_range2, shey_plot_bundle* out) {
	shey_dict_row rows[256];
	shey_dict_row slots[64];
	float info_distances[RR_PLOT_MAX_INFOS];
	float marker_distances[RR_MAX_WORLD_MARKERS];
	uint64_t dict = 0;
	int n = 0;
	int nslots = 0;
	memset(out, 0, sizeof(*out));
	if (!shey_ptr(world, 0x150, &dict) || !shey_dict(dict, 256, rows, &n))
		return 0;

	out->world = world;
	out->dict = dict;
	out->at = now;
	uint64_t settlement = PL(g_battle_model) ? rr_u64(g_battle_model + RR_OFF_BATTLE_SETTLEMENT) : 0;
	if (u_is(settlement, "SettlementModel"))
		shey_dict_field(settlement, RR_OFF_SETTLEMENT_SLOTS, 64, slots, &nslots);

	for (int i = 0; i < n; ++i) {
		uint64_t plot = rows[i].value;
		uint64_t desc = 0;
		uint64_t slot_desc = 0;
		int32_t id = static_cast<int32_t>(rows[i].key);
		int32_t actual = 0;
		rr_v3 pos{};
		rr_v3 sign{};
		char nick[RR_NAME_MAX] = {};
		char tag[12] = {};
		char owner[RR_PLOT_OWNER_MAX] = {};
		if (!u_is(plot, "PlotModel") || !rr_read(plot + 0x18, &actual, 4) || actual != id ||
			!shey_ptr(plot, 0x28, &desc) || !u_is(desc, "PlotDescription") || !shey_position(desc + 0x10, &pos))
			return 0;

		if (shey_position(desc + 0x88, &sign) && (sign.x != 0.0f || sign.z != 0.0f))
			pos = sign;

		if (!shey_ptr(plot, 0x20, &slot_desc))
			return 0;

		for (int j = 0; j < nslots; ++j) {
			uint64_t common = 0;
			uint64_t text = 0;
			uint64_t value = 0;
			if (slots[j].key != slot_desc || !u_is(slots[j].value, "PlotSlotModel"))
				continue;

			if (shey_ptr(slots[j].value, RR_OFF_PLOTSLOT_COMMON, &common) &&
				u_is(common, "SettlementPlotCommonPartData")) {
				if (shey_ptr(common, RR_OFF_SPCD_OWNER_NICK, &text) && shey_ptr(text, 0x18, &value))
					u_string(value, nick, sizeof(nick));

				if (shey_ptr(common, RR_OFF_SPCD_OWNER_TAG, &text) && shey_ptr(text, 0x18, &value))
					u_string(value, tag, sizeof(tag));
			}

			break;
		}

		if (nick[0] && tag[0])
			snprintf(owner, sizeof(owner), "[%s] %s", tag, nick);
		else if (nick[0])
			snprintf(owner, sizeof(owner), "%s", nick);

		float dx = pos.x - origin->x;
		float dy = pos.y - origin->y;
		float dz = pos.z - origin->z;
		float d2 = dx * dx + dy * dy + dz * dz;
		if (want_info && have_origin && d2 <= info_range2) {
			rr_plot_info info{};
			int at = -1;
			info.id = id;
			info.x = pos.x;
			info.y = pos.y;
			info.z = pos.z;
			snprintf(info.owner, sizeof(info.owner), "%s", owner);
			if (!shey_plot_read(world, plot, now, &info))
				return 0;

			if (out->ninfos < RR_PLOT_MAX_INFOS) {
				at = out->ninfos++;
			} else {
				int farthest = 0;
				for (int j = 1; j < out->ninfos; ++j) {
					if (info_distances[j] > info_distances[farthest])
						farthest = j;
				}

				if (d2 < info_distances[farthest])
					at = farthest;
			}

			if (at >= 0) {
				out->infos[at] = info;
				info_distances[at] = d2;
			}
		}

		if (want_markers && (!have_origin || d2 <= marker_range2)) {
			int at = shey_marker_reserve(marker_distances, 0, &out->nmarkers, RR_MAX_WORLD_MARKERS / 4, d2, have_origin);
			if (at >= 0) {
				loot_cache* m = &out->markers[at];
				memset(m, 0, sizeof(*m));
				m->id = id;
				m->kind = 7;
				m->pos = pos;
				m->obj = plot;
				m->cat = -1;
				m->price = -1;
				snprintf(m->icon, sizeof(m->icon), "@house");
				snprintf(m->name, sizeof(m->name), "%s", owner[0] ? owner : "No owner");
			}
		}
	}

	return world == g_world && rr_u64(world) == g_k_world;
}

static void shey_cache_world_markers() {
	static uint8_t shey_rows_world[RR_DICT_ROWS_CAP];
	DWORD shey_now = GetTickCount();
	struct marker_source {
		unsigned dict_off;
		unsigned pos_off;
		int kind;
		int cat;
		const char* klass;
		const char* name;
		const char* icon;
	};
	const marker_source sources[] = {
		{ RR_OFF_WEM_CONTAINERS, RR_OFF_CONTAINER_POS, 3, -1, "ContainerModel", "Container", "@container" },
		{ RR_OFF_WEM_DOORS, RR_OFF_DOOR_POS, 4, -1, "DoorModel", "Door", "@door" },
		{ RR_OFF_WEM_DROPPED_LOOT, RR_OFF_DROPPED_LOOT_POS, 5, RR_LC_BAG, "LootModel", "Dropped loot", "@bag" },
		{ RR_OFF_WEM_VEHICLE_LOOT, RR_OFF_VEHICLE_LOOT_POS, 6, -1, "VehicleLootModel", "Vehicle loot", "@vehicle_loot" },
		{ RR_OFF_WEM_CARGOS, RR_OFF_CARGO_INTERACT_POS, 8, RR_LC_CARGO, "CargoModel", "Cargo", "@cargo" }
	};
	loot_cache staged[RR_MAX_WORLD_MARKERS];
	float distance2[RR_MAX_WORLD_MARKERS];
	rr_v3 origin{};
	int total = 0;
	uint64_t world = g_world;
	if (!PL(world) || rr_u64(world) != g_k_world)
		return;

	uint64_t camera = g_cam_obj;
	int have_origin = camera_validate(camera) && rr_read(camera + RR_OFF_CAM_POS, &origin, sizeof(origin)) &&
		std::isfinite(origin.x) && std::isfinite(origin.y) && std::isfinite(origin.z);
	float marker_range = static_cast<float>(g_cfg.loot_distance);
	float marker_range2 = marker_range * marker_range;
	float cargo_range = static_cast<float>(g_cfg.lc_cargo_dist);
	float cargo_range2 = cargo_range * cargo_range;
	float bag_range = static_cast<float>(g_cfg.lc_bag_dist);
	float bag_range2 = bag_range * bag_range;
	if (cargo_range2 < marker_range2)
		cargo_range2 = marker_range2;

	if (bag_range2 < marker_range2)
		bag_range2 = marker_range2;

	for (int s = 0; s < 5; ++s) {
		int enabled = s == 0 ? g_cfg.show_containers : s == 1 ? g_cfg.show_doors : s == 2 ? g_cfg.lc_bag_on : s == 3 ? g_cfg.show_vehicle_loot : g_cfg.lc_cargo_on;
		float source_range2 = s == 2 ? bag_range2 : s == 4 ? cargo_range2 : marker_range2;
		if (!enabled)
			continue;

		uint64_t dict = rr_u64(world + sources[s].dict_off);
		uint64_t entries = 0;
		int n = 0;
		int stride = 0;
		if (!u_dict(dict, &n, &entries, &stride) || n < 0 || n > 4096 || stride != 0x18)
			continue;

		int category_start = total;
		n = dict_rows(entries, n, 0x18, shey_rows_world, sizeof(shey_rows_world));
		for (int i = 0; i < n; ++i) {
			const uint8_t* row = shey_rows_world + static_cast<size_t>(i) * 0x18;
			uint64_t obj = 0;
			int32_t id = 0;
			memcpy(&id, row + 8, 4);
			memcpy(&obj, row + 0x10, 8);
			if (!u_is(obj, sources[s].klass))
				continue;

			uint64_t pos = rr_u64(obj + sources[s].pos_off);
			unsigned position_offset = 0;
			if (u_is(pos, "PositionModel"))
				position_offset = RR_OFF_POS_X;
			else if (u_is(pos, "InteractPositionModel"))
				position_offset = RR_OFF_INTERACT_POS_X;
			else
				continue;

			rr_v3 v{};
			if (!rr_read(pos + position_offset, &v, sizeof(v)) || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
				fabsf(v.x) > 500000 || fabsf(v.y) > 500000 || fabsf(v.z) > 500000)
				continue;

			float dx = v.x - origin.x;
			float dy = v.y - origin.y;
			float dz = v.z - origin.z;
			float score = dx * dx + dy * dy + dz * dz;
			if (have_origin && score > source_range2)
				continue;

			int at = shey_marker_reserve(distance2, category_start, &total, RR_MAX_WORLD_MARKERS / 4, score, have_origin);
			if (at < 0)
				continue;

			loot_cache* m = &staged[at];
			memset(m, 0, sizeof(*m));
			m->id = id;
			m->kind = sources[s].kind;
			m->pos = v;
			m->obj = obj;
			m->cat = sources[s].cat;
			m->price = -1;
			snprintf(m->name, sizeof(m->name), "%s", sources[s].name);
			snprintf(m->icon, sizeof(m->icon), "%s", sources[s].icon);
			if (sources[s].kind == 4) {
				uint64_t state = rr_u64(obj + RR_OFF_DOOR_STATE);
				uint64_t data = u_is(state, "DoorStateModel") ? rr_u64(state + RR_OFF_DOOR_STATE_DATA) : 0;
				uint64_t value = u_is(data, "ReferenceData`1") ? rr_u64(data + RR_OFF_PRIM_VALUE) : 0;
				char name[24] = {};
				if (u_is(value, "DoorStateDescription") && u_string(rr_u64(value + 0x10), name, sizeof(name)))
					snprintf(m->name, sizeof(m->name), "Door: %s", name);
			}

			if (sources[s].kind == 8)
				cargo_describe(rr_u64(obj + RR_OFF_CARGO_DESC), m);
		}
	}

	if (g_cfg.lc_cargo_on) {
		uint64_t dict = rr_u64(world + RR_OFF_WEM_BUILDING_CARGOS);
		uint64_t entries = 0;
		int n = 0;
		int stride = 0;
		if (u_dict(dict, &n, &entries, &stride) && n >= 0 && n <= 4096 && stride == 0x18) {
			int category_start = total;
			n = dict_rows(entries, n, 0x18, shey_rows_world, sizeof(shey_rows_world));
			for (int i = 0; i < n; ++i) {
				const uint8_t* row = shey_rows_world + static_cast<size_t>(i) * 0x18;
				uint64_t obj = 0;
				int32_t id = 0;
				rr_v3 v{};
				uint64_t random_cargo = 0;
				memcpy(&id, row + 8, 4);
				memcpy(&obj, row + 0x10, 8);
				int is_static = u_is(obj, "BuildingStaticCargoModel");
				if (!is_static && !u_is(obj, "BuildingRandomCargoModel"))
					continue;

				if (is_static) {
					uint64_t taken = rr_u64(obj + RR_OFF_BCARGO_TAKEN);
					uint8_t flag = 0;
					if (u_is(taken, "BoolData") && rr_read(taken + RR_OFF_PRIM_VALUE, &flag, 1) && flag)
						continue;
				} else {
					uint64_t data = rr_u64(obj + RR_OFF_BCARGO_DATA);
					if (!u_is(data, "RandomCargoData"))
						continue;

					random_cargo = rr_u64(data + RR_OFF_REF_VALUE);
					if (!PL(random_cargo))
						continue;
				}

				uint64_t desc = rr_u64(obj + RR_OFF_BCARGO_DESC);
				if (!PL(desc) || !rr_read(desc + RR_OFF_LCARGO_POS, &v, sizeof(v)))
					continue;

				if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) || fabsf(v.x) > 500000 || fabsf(v.y) > 500000 || fabsf(v.z) > 500000)
					continue;

				float dx = v.x - origin.x;
				float dy = v.y - origin.y;
				float dz = v.z - origin.z;
				float score = dx * dx + dy * dy + dz * dz;
				if (have_origin && score > cargo_range2)
					continue;

				int at = shey_marker_reserve(distance2, category_start, &total, RR_MAX_WORLD_MARKERS / 4, score, have_origin);
				if (at < 0)
					continue;

				loot_cache* m = &staged[at];
				memset(m, 0, sizeof(*m));
				m->id = id;
				m->kind = 8;
				m->pos = v;
				m->obj = obj;
				m->cat = RR_LC_CARGO;
				m->price = -1;
				snprintf(m->name, sizeof(m->name), "Cargo");
				snprintf(m->icon, sizeof(m->icon), "@cargo");
				uint64_t func = is_static ? rr_u64(desc + RR_OFF_LCARGO_DESC_FUNC) : 0;
				if (PL(func))
					cargo_describe(loot_delegate_value(func, 0, nullptr), m);
				else if (PL(random_cargo))
					cargo_describe(random_cargo, m);
			}
		}
	}

	if (g_cfg.lc_money_on)
		shey_cash_markers(world, shey_now, &origin, have_origin, marker_range2, staged, distance2, &total);

	if (g_cfg.show_hide_objects) {
		uint64_t dict = rr_u64(world + RR_OFF_WEM_HIDE_OBJECTS);
		uint64_t entries = 0;
		int n = 0;
		int stride = 0;
		int category_start = total;
		if (u_dict(dict, &n, &entries, &stride) && n >= 0 && n <= 4096 && stride == 0x18) {
			n = dict_rows(entries, n, 0x18, shey_rows_world, sizeof(shey_rows_world));
			for (int i = 0; i < n; ++i) {
				const uint8_t* row = shey_rows_world + static_cast<size_t>(i) * 0x18;
				uint64_t obj = 0;
				int32_t id = 0;
				int32_t hash = 0;
				rr_hide_object ho{};
				memcpy(&hash, row, 4);
				memcpy(&id, row + 8, 4);
				memcpy(&obj, row + 0x10, 8);
				if (hash < 0 || !rr_hide_object_read(obj, id, &ho))
					continue;

				float dx = ho.pos.x - origin.x;
				float dy = ho.pos.y - origin.y;
				float dz = ho.pos.z - origin.z;
				float score = dx * dx + dy * dy + dz * dz;
				if (have_origin && score > marker_range2)
					continue;

				int at = shey_marker_reserve(distance2, category_start, &total, RR_MAX_WORLD_MARKERS / 4, score, have_origin);
				if (at < 0)
					continue;

				loot_cache* m = &staged[at];
				memset(m, 0, sizeof(*m));
				m->id = id;
				m->kind = 10;
				m->pos = ho.pos;
				m->obj = obj;
				m->cat = -1;
				m->price = -1;
				m->group = (ho.occupant_known && ho.occupant >= 0) ? 1 : 0;
				snprintf(m->name, sizeof(m->name), "%s", "Hide spot");
				snprintf(m->icon, sizeof(m->icon), "@hide");
			}
		}
	}

	if (g_cfg.show_cameras) {
		uint64_t dict = rr_u64(world + RR_OFF_WEM_BUILDINGS);
		uint64_t entries = 0;
		int n = 0;
		int stride = 0;
		int category_start = total;
		if (u_dict(dict, &n, &entries, &stride) && n >= 0 && n <= 4096 && stride == 0x18) {
			n = dict_rows(entries, n, 0x18, shey_rows_world, sizeof(shey_rows_world));
			for (int i = 0; i < n; ++i) {
				const uint8_t* row = shey_rows_world + static_cast<size_t>(i) * 0x18;
				uint64_t building = 0;
				int32_t id = 0;
				memcpy(&id, row + 8, 4);
				memcpy(&building, row + 0x10, 8);
				if (!u_is(building, "BuildingModel"))
					continue;

				uint64_t cameras = rr_u64(building + RR_OFF_BUILDING_CAMERAS);
				if (!u_is(cameras, "CamerasModel"))
					continue;

				uint64_t list = rr_u64(cameras + RR_OFF_CAMERAS_MODELS);
				uint64_t data = 0;
				int count = u_list(list, &data);
				if (count <= 0 || count > 64)
					continue;

				for (int c = 0; c < count; ++c) {
					uint64_t camera = rr_u64(data + static_cast<uint64_t>(c) * 8);
					uint8_t flag = 0;
					rr_v3 v{};
					if (!u_is(camera, "CameraModel"))
						continue;

					uint64_t desc = rr_u64(camera + RR_OFF_CAMERA_DESC);
					if (!u_is(desc, "LocationCameraDescription") || !rr_read(desc + RR_OFF_LCAMERA_POS, &v, sizeof(v)))
						continue;

					if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) || fabsf(v.x) > 500000 || fabsf(v.y) > 500000 || fabsf(v.z) > 500000)
						continue;

					uint64_t broken = rr_u64(camera + RR_OFF_CAMERA_BROKEN);
					if (u_is(broken, "BoolData"))
						rr_read(broken + RR_OFF_PRIM_VALUE, &flag, 1);

					float dx = v.x - origin.x;
					float dy = v.y - origin.y;
					float dz = v.z - origin.z;
					float score = dx * dx + dy * dy + dz * dz;
					if (have_origin && score > marker_range2)
						continue;

					int at = shey_marker_reserve(distance2, category_start, &total, RR_MAX_WORLD_MARKERS / 4, score, have_origin);
					if (at < 0)
						continue;

					loot_cache* m = &staged[at];
					memset(m, 0, sizeof(*m));
					m->id = rr_i32(desc + RR_OFF_LCAMERA_ENTITY_ID);
					m->kind = 9;
					m->pos = v;
					m->obj = camera;
					m->cat = -1;
					m->price = -1;
					m->group = flag == 1 ? 1 : 0;
					snprintf(m->icon, sizeof(m->icon), "@camera");
					snprintf(m->name, sizeof(m->name), "%s", flag == 1 ? "Camera (broken)" : "Camera");
				}
			}
		}
	}

	if (g_cfg.show_buyers) {
		static shey_dict_row cash_rows[512];
		uint64_t dict = rr_u64(world + RR_OFF_WEM_BUYERS);
		uint64_t entries = 0;
		int n = 0;
		int stride = 0;
		int category_start = total;
		int ncash = 0;
		if (!shey_dict_field(world, RR_OFF_WEM_CASH_NODES, 512, cash_rows, &ncash))
			ncash = 0;

		if (u_dict(dict, &n, &entries, &stride) && n >= 0 && n <= 4096 && stride == 0x18) {
			n = dict_rows(entries, n, 0x18, shey_rows_world, sizeof(shey_rows_world));
			for (int i = 0; i < n; ++i) {
				const uint8_t* row = shey_rows_world + static_cast<size_t>(i) * 0x18;
				uint64_t obj = 0;
				int32_t id = 0;
				int32_t hash = 0;
				int32_t cash = -1;
				int32_t table = -1;
				rr_v3 v{};
				memcpy(&hash, row, 4);
				memcpy(&id, row + 8, 4);
				memcpy(&obj, row + 0x10, 8);
				if (hash < 0 || id <= 0 || !u_is(obj, "BuyerModel"))
					continue;

				uint64_t desc = rr_u64(obj + RR_OFF_BUYER_DESC);
				if (!u_is(desc, "LocationBuyerDescription") || rr_i32(desc + RR_OFF_LBUYER_ENTITY_ID) != id)
					continue;

				if (!rr_read(desc + RR_OFF_LBUYER_POS, &v, sizeof(v)) || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
					fabsf(v.x) > 500000 || fabsf(v.y) > 500000 || fabsf(v.z) > 500000)
					continue;

				uint64_t data = rr_u64(obj + RR_OFF_BUYER_DATA);
				if (u_is(data, "BuyerData")) {
					uint64_t amount = rr_u64(data + RR_OFF_BUYER_DATA_CASH);
					if (!u_is(amount, "IntData") || !rr_read(amount + RR_OFF_PRIM_VALUE, &cash, 4) || cash < 0 || cash > 1000000000)
						cash = -1;
				}

				int32_t node_id = rr_i32(desc + RR_OFF_LBUYER_CASH_NODE_ID);
				for (int c = 0; node_id > 0 && c < ncash; ++c) {
					if (static_cast<int32_t>(cash_rows[c].key) != node_id)
						continue;

					uint64_t node = cash_rows[c].value;
					if (!u_is(node, "CashLootNodeModel"))
						break;

					uint64_t amount = rr_u64(node + RR_OFF_CASHNODE_AMOUNT);
					if (!u_is(amount, "IntData") || !rr_read(amount + RR_OFF_PRIM_VALUE, &table, 4) || table < 0 || table > 1000000000)
						table = -1;

					break;
				}

				float dx = v.x - origin.x;
				float dy = v.y - origin.y;
				float dz = v.z - origin.z;
				float score = dx * dx + dy * dy + dz * dz;
				if (have_origin && score > marker_range2)
					continue;

				int at = shey_marker_reserve(distance2, category_start, &total, RR_MAX_WORLD_MARKERS / 4, score, have_origin);
				if (at < 0)
					continue;

				loot_cache* m = &staged[at];
				memset(m, 0, sizeof(*m));
				m->id = id;
				m->kind = 12;
				m->pos = v;
				m->obj = obj;
				m->cat = -1;
				m->price = cash;
				m->extra = table;
				snprintf(m->name, sizeof(m->name), "%s", "Sale table");
				snprintf(m->icon, sizeof(m->icon), "@money");
			}
		}
	}

	static shey_plot_bundle shey_fresh_plots;
	int want_plot_markers = g_cfg.show_plots;
	int want_marker_info = want_plot_markers && g_cfg.hv_marker;
	int want_plot_info = g_cfg.hv_on || want_marker_info;
	float info_range = static_cast<float>(g_cfg.hv_range);
	int nplots = 0;
	int ndecoders = 0;
	int plot_decoders[RR_PLOT_MAX_DECODERS];
	if (want_marker_info && marker_range > info_range)
		info_range = marker_range;

	if ((want_plot_markers || want_plot_info) && (!want_plot_info || have_origin)) {
		if (shey_plot_collect(world, shey_now, &origin, have_origin, want_plot_info, want_plot_markers,
			info_range * info_range, marker_range2, &shey_fresh_plots)) {
			shey_plots_saved = shey_fresh_plots;
		} else {
			uint64_t dict = 0;
			if (shey_ptr(world, 0x150, &dict) && dict && dict != shey_plots_saved.dict)
				memset(&shey_plots_saved, 0, sizeof(shey_plots_saved));
		}
	}

	int plots_fresh = shey_plots_saved.world == world && (shey_now - shey_plots_saved.at) < 1000;
	if (plots_fresh) {
		if (want_plot_info)
			nplots = shey_plots_saved.ninfos;

		if (want_plot_markers) {
			for (int i = 0; i < shey_plots_saved.nmarkers && total < RR_MAX_WORLD_MARKERS; ++i)
				staged[total++] = shey_plots_saved.markers[i];
		}
	}

	if (want_plot_info)
		ndecoders = rr_plot_decoders(0, plot_decoders, RR_PLOT_MAX_DECODERS);

	if (world != g_world || rr_u64(world) != g_k_world)
		return;

	if (want_plot_info) {
		if (!have_origin)
			snprintf(g_cfg.hv_status, sizeof(g_cfg.hv_status), "no camera");
		else
			snprintf(g_cfg.hv_status, sizeof(g_cfg.hv_status), "%d in range%s", nplots, plots_fresh ? "" : ", unavailable");
	}

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	memcpy(g_world_markers, staged, sizeof(staged[0]) * static_cast<size_t>(total));
	g_nworld_markers = total;
	g_markers_world = world;
	g_markers_stamp = shey_now;
	memcpy(g_plot_infos, shey_plots_saved.infos, sizeof(g_plot_infos[0]) * static_cast<size_t>(nplots));
	g_nplot_infos = nplots;
	shey_plot_published_world = world;
	shey_plot_published_at = shey_plots_saved.at;
	if (ndecoders > 0) {
		memcpy(g_plot_decoder_points, plot_decoders, sizeof(plot_decoders[0]) * static_cast<size_t>(ndecoders));
		g_plot_ndecoders = ndecoders;
	}

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);
}

static void cache_world_markers() {
	AcquireSRWLockExclusive(&shey_esp_lock);
	shey_cache_world_markers();
	ReleaseSRWLockExclusive(&shey_esp_lock);
}

int rr_plot_infos(rr_plot_info* out, int max, int* decoder_points, int* decoder_count) {
	if (!out || max <= 0)
		return 0;

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	int n = shey_plot_published_world == g_world && (GetTickCount() - shey_plot_published_at) < 1000
		? (g_nplot_infos < max ? g_nplot_infos : max) : 0;
	memcpy(out, g_plot_infos, sizeof(out[0]) * static_cast<size_t>(n));
	if (decoder_count)
		*decoder_count = g_plot_ndecoders;

	if (decoder_points) {
		for (int i = 0; i < g_plot_ndecoders && i < RR_PLOT_MAX_DECODERS; ++i)
			decoder_points[i] = g_plot_decoder_points[i];
	}

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	return n;
}

static void cache_hide_objects() {
	uint64_t world = g_world;
	static rr_hide_snapshot staged;
	if (!PL(world) || rr_u64(world) != g_k_world)
		return;

	if (!rr_hide_read(g_battle_model, world, &staged))
		memset(&staged, 0, sizeof(staged));

	if (world != g_world || rr_u64(world) != g_k_world)
		return;

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	g_hide_snapshot = staged;
	memcpy(g_hide_objects, staged.objects, sizeof(staged.objects[0]) * static_cast<size_t>(staged.nobjects));
	g_nhide_objects = staged.nobjects;
	g_hide_world = world;
	g_hide_stamp = GetTickCount();
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);
}

enum {
	LST_SEEN = 0,
	LST_CLASS,
	LST_DESC,
	LST_POS,
	LST_EMPTY,
	LST_FLAG,
	LST_LOOT,
	LST_INV,
	LST_RARITY,
	LST_NAME,
	LST_N
};

static int g_loot_stat[2][LST_N];

static int loot_category_of_type(int type) {
	switch (type) {
	case 0:
		return RR_LC_AMMO;
	case 3:
	case 6:
	case 13:
	case 14:
	case 16:
		return RR_LC_WPN;
	case 1:
	case 2:
	case 4:
	case 5:
	case 7:
	case 8:
	case 9:
	case 10:
	case 11:
		return RR_LC_EQP;
	default:
		return RR_LC_OBJ;
	}
}

static int shey_loot_read(uint64_t obj, int32_t key, int source, loot_cache* out, int* st) {
	uint64_t desc = 0;
	uint64_t state = 0;
	uint64_t reference = 0;
	uint64_t item = 0;
	uint64_t inventory = 0;
	int32_t actual = 0;
	int taken = 0;
	int node = source == 2;
	int is_static = source == 0;
	const std::string model_class = node ? "LootNodeModel" : is_static ? "StaticLootObjectModel" : "RandomLootObjectModel";
	const std::string desc_class = node ? "LocationLootNodeDescription" : is_static ? "StaticLootObjectDescription" : "RandomLootObjectDescription";
	memset(out, 0, sizeof(*out));
	out->price = -1;
	out->cat = node ? -1 : RR_LC_OBJ;
	if (!u_is(obj, model_class.c_str())) {
		++st[LST_CLASS];
		return -1;
	}

	if (!shey_ptr(obj, node ? 0x10 : is_static ? 0x18 : 0x20, &desc) ||
		!u_is(desc, desc_class.c_str()) || !rr_read(desc + 0x20, &actual, 4) || actual != key) {
		++st[LST_DESC];
		return -1;
	}

	out->pos_addr = desc + (node ? 0x38 : is_static ? 0x30 : 0x24);
	if (!shey_position(out->pos_addr, &out->pos)) {
		++st[LST_POS];
		return -1;
	}

	if (node) {
		uint64_t steps = 0;
		uint64_t data = 0;
		uint64_t name = 0;
		int32_t remaining = 0;
		char node_id[64] = {};
		if (!shey_ptr(obj, 0x30, &state) || !shey_ptr(state, 0x10, &state) || !shey_bool(state, &taken)) {
			++st[LST_FLAG];
			return -1;
		}

		if (taken) {
			++st[LST_EMPTY];
			return 0;
		}

		if (!shey_ptr(obj, 0x18, &steps) || !u_is(steps, "LootNodeStepsModel") ||
			!shey_ptr(steps, 0x10, &data) || !rr_read(data + 0x18, &remaining, 4)) {
			++st[LST_FLAG];
			return -1;
		}

		if (remaining < 1 || remaining > 1024) {
			++st[LST_EMPTY];
			return 0;
		}

		uint64_t node_desc = rr_shey_direct_func(desc, 0x28, "LootNodeDescription");
		if (node_desc && shey_ptr(node_desc, 0x10, &name))
			u_string(name, node_id, sizeof(node_id));

		if (!node_id[0] && shey_ptr(desc, 0x10, &name))
			u_string(name, node_id, sizeof(node_id));

		if (!node_id[0]) {
			++st[LST_NAME];
			return -1;
		}

		snprintf(out->name, sizeof(out->name), "%s", node_id);
		snprintf(out->icon, sizeof(out->icon), "%s", node_id);
		if (strstr(node_id, "trash") || strstr(node_id, "garbage"))
			out->group = 1;
		else if (strstr(node_id, "electro") || strstr(node_id, "panel") || strstr(node_id, "fuse"))
			out->group = 2;

		item = loot_delegate_value(rr_u64(desc + 0x30), 0x18, "<>c__DisplayClass46_0");
		if (u_is(item, "LootNodeLootDescription"))
			inventory = loot_delegate_value(rr_u64(item + 0x30), 0x10, "<>c__DisplayClass3_0");
		else
			item = 0;
	} else {
		if (!shey_ptr(obj, 0x10, &state) || !shey_bool(state, &taken)) {
			++st[LST_FLAG];
			return -1;
		}

		if (taken) {
			++st[LST_EMPTY];
			return 0;
		}

		if (is_static) {
			item = rr_shey_direct_func(desc, 0x28, "LootObjectItemDescription");
		} else {
			if (!shey_ptr(obj, 0x18, &reference) || !u_is(reference, "ReferenceData`1") || !shey_ptr(reference, 0x18, &item)) {
				++st[LST_FLAG];
				return -1;
			}
		}

		if (!u_is(item, "LootObjectItemDescription")) {
			++st[LST_LOOT];
			return -1;
		}

		inventory = rr_shey_direct_func(item, 0x20, "InventoryItemDescription");
	}

	if (u_is(inventory, "InventoryItemDescription")) {
		int32_t rarity = 0;
		uint8_t type = 0;
		char name[RR_NAME_MAX];
		uint64_t text = 0;
		if (rr_read(inventory + 0x30, &rarity, 4) && static_cast<uint32_t>(rarity) <= 6u &&
			shey_ptr(inventory, 0x10, &text) && u_string(text, name, sizeof(name))) {
			out->rarity = rarity;
			out->inv = inventory;
			out->price = rr_shey_item_price(inventory);
			if (!node) {
				snprintf(out->name, sizeof(out->name), "%s", name);
				snprintf(out->icon, sizeof(out->icon), "%s", name);
				if (rr_read(inventory + RR_OFF_ITEM_TYPE, &type, 1))
					out->cat = loot_category_of_type(type);
			}
		} else {
			++st[LST_RARITY];
			if (!node)
				return -1;
		}
	} else {
		++st[LST_INV];
		if (!node)
			return -1;
	}

	out->id = key;
	out->kind = node ? 2 : 1;
	out->obj = obj;
	out->desc = desc;
	out->loot = item;
	out->flag_addr = state + 0x18;
	return 1;
}

static void shey_cache_loot(int kind) {
	static shey_dict_row rows[4096];
	static loot_cache staged[RR_MAX_LOOT];
	uint64_t world = g_world;
	DWORD now = GetTickCount();
	int st[LST_N]{};
	int total = 0;
	int slot = kind - 1;
	if ((kind != 1 && kind != 2) || !PL(world) || rr_u64(world) != g_k_world)
		return;

	for (int source = kind == 1 ? 0 : 2; source <= (kind == 1 ? 1 : 2); ++source) {
		unsigned offset = source == 0 ? 0x98 : source == 1 ? 0xA0 : 0xB0;
		int n = 0;
		if (!shey_dict_field(world, offset, 4096, rows, &n))
			return;

		for (int i = 0; i < n; ++i) {
			loot_cache item{};
			++st[LST_SEEN];
			int j = 0;
			for (; j < total; ++j) {
				if (staged[j].id == static_cast<int32_t>(rows[i].key))
					break;
			}

			if (j != total)
				continue;

			int status = shey_loot_read(rows[i].value, static_cast<int32_t>(rows[i].key), source, &item, st);
			if (status < 0) {
				if (g_loot_world[slot] != world)
					continue;

				int old = 0;
				for (; old < g_nloot[slot]; ++old) {
					if (g_loot[slot][old].id == static_cast<int32_t>(rows[i].key) &&
						g_loot[slot][old].obj == rows[i].value && (now - g_loot[slot][old].shey_at) < 1000)
						break;
				}

				if (old == g_nloot[slot])
					continue;

				item = g_loot[slot][old];
			} else if (status > 0) {
				item.shey_at = now;
				item.shey_source = source;
			}

			if (!status)
				continue;

			if (total < RR_MAX_LOOT)
				staged[total++] = item;
		}
	}

	if (world != g_world || rr_u64(world) != g_k_world)
		return;

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	memcpy(g_loot[slot], staged, sizeof(*staged) * static_cast<size_t>(total));
	g_nloot[slot] = total;
	g_loot_world[slot] = world;
	g_loot_stamp[slot] = now;
	memcpy(g_loot_stat[slot], st, sizeof(st));
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);
}

static void cache_loot(int kind) {
	AcquireSRWLockExclusive(&shey_esp_lock);
	shey_cache_loot(kind);
	ReleaseSRWLockExclusive(&shey_esp_lock);
}

static DWORD WINAPI shey_esp_worker(LPVOID p) {
	(void)p;
	for (;;) {
		DWORD start = GetTickCount();
		if (PL(g_world) && g_cs_ready) {
			if (g_cfg.show_loot)
				cache_loot(1);

			if (g_cfg.show_loot_nodes)
				cache_loot(2);

			if (g_cfg.show_containers || g_cfg.show_doors || g_cfg.lc_bag_on || g_cfg.show_vehicle_loot ||
				g_cfg.show_plots || g_cfg.lc_cargo_on || g_cfg.show_cameras || g_cfg.show_hide_objects ||
				g_cfg.lc_money_on || g_cfg.hv_on)
				cache_world_markers();
		}

		DWORD elapsed = GetTickCount() - start;
		Sleep(elapsed < 200 ? 200 - elapsed : 1);
	}

	return 0;
}

int rr_loot_vacuum(int mode, int apply, rr_v3* local_pos_out, int* out_ok, int* out_skipped) {
	static loot_cache items[RR_MAX_LOOT];
	rr_v3 local_pos{};
	int have_local = 0;
	int ok = 0;
	int skipped = 0;
	enum { MAX_WRITES = 64 };
	if (out_ok)
		*out_ok = 0;

	if (out_skipped)
		*out_skipped = 0;

	if (local_pos_out)
		memset(local_pos_out, 0, sizeof(*local_pos_out));

	if (!g_cs_ready)
		return 0;

	for (int i = 0; i < g_ncache; ++i) {
		rr_v3 p{};
		if (!g_cache[i].local || !PL(g_cache[i].tr))
			continue;

		if (!rr_read(g_cache[i].tr + RR_OFF_CTM_X, &p, sizeof(p)))
			continue;

		if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
			continue;

		local_pos = p;
		have_local = 1;
		break;
	}

	if (local_pos_out && have_local)
		memcpy(local_pos_out, &local_pos, sizeof(local_pos));

	if (mode == 0 && !have_local)
		return 0;

	for (int kind = 0; kind < 2; ++kind) {
		const std::string want = kind == 1 ? "RandomLootObjectModel" : "LootNodeModel";
		EnterCriticalSection(&g_cache_cs);
		int n = g_nloot[kind];
		if (n > RR_MAX_LOOT)
			n = RR_MAX_LOOT;

		memcpy(items, g_loot[kind], sizeof(loot_cache) * static_cast<size_t>(n));
		LeaveCriticalSection(&g_cache_cs);

		for (int i = 0; i < n; ++i) {
			const loot_cache* e = &items[i];
			uint8_t flag = 1;
			if (!PL(e->obj) || !PL(e->flag_addr) || !u_is(e->obj, want.c_str())) {
				skipped++;
				continue;
			}

			if (!rr_read(e->flag_addr, &flag, 1) || flag != 0) {
				skipped++;
				continue;
			}

			if (!apply) {
				ok++;
				continue;
			}

			if (ok >= MAX_WRITES) {
				skipped++;
				continue;
			}

			if (mode == 1) {
				uint8_t one = 1;
				if (rr_write(e->flag_addr, &one, 1))
					ok++;
				else
					skipped++;
			} else {
				if (rr_write(e->pos_addr, &local_pos, sizeof(local_pos)))
					ok++;
				else
					skipped++;
			}
		}
	}

	if (out_ok)
		*out_ok = ok;

	if (out_skipped)
		*out_skipped = skipped;

	return ok + skipped;
}

int rr_loot_snapshot(rr_loot_ent* out, int max) {
	if (!out || max <= 0 || !g_cs_ready)
		return 0;

	int total = 0;
	for (int slot = 0; slot < 2 && total < max; ++slot) {
		EnterCriticalSection(&g_cache_cs);
		int n = g_loot_world[slot] == g_world && (GetTickCount() - g_loot_stamp[slot]) < 1000 ? g_nloot[slot] : 0;
		if (n > RR_MAX_LOOT)
			n = RR_MAX_LOOT;

		for (int i = 0; i < n && total < max; ++i) {
			const loot_cache* s = &g_loot[slot][i];
			if ((GetTickCount() - s->shey_at) >= 1000)
				continue;

			rr_loot_ent* d = &out[total++];
			memset(d, 0, sizeof(*d));
			d->obj = s->obj;
			d->desc = s->desc;
			d->loot = s->loot;
			d->inv = s->inv;
			d->pos_addr = s->pos_addr;
			d->flag_addr = s->flag_addr;
			d->id = s->id;
			d->kind = s->kind;
			d->rarity = s->rarity;
			d->pos = s->pos;
			strncpy(d->name, s->name, sizeof(d->name) - 1);
		}

		LeaveCriticalSection(&g_cache_cs);
	}

	return total;
}

int rr_loot_refresh(rr_loot_debug* dbg) {
	if (dbg) {
		memset(dbg, 0, sizeof(*dbg));
		dbg->world = g_world;
		dbg->entries_nodes = -1;
		dbg->entries_loose = -1;
	}

	if (!PL(g_world))
		return 0;

	uint64_t dict = rr_u64(g_world + 0xB0);
	if (dbg)
		dbg->dict_nodes = dict;

	if (PL(dict)) {
		int used = -1;
		if (rr_read(dict + U_DICT_COUNT, &used, 4) && dbg)
			dbg->entries_nodes = used;
	}

	dict = rr_u64(g_world + 0xA0);
	if (dbg)
		dbg->dict_loose = dict;

	if (PL(dict)) {
		int used = -1;
		if (rr_read(dict + U_DICT_COUNT, &used, 4) && dbg)
			dbg->entries_loose = used;
	}

	cache_loot(1);
	cache_loot(2);
	if (dbg) {
		for (int s = 0; s < 2; ++s) {
			int seen = g_loot_stat[s][LST_SEEN];
			int emp = g_loot_stat[s][LST_EMPTY];
			int bad = seen - g_nloot[s] - emp;
			if (bad < 0)
				bad = 0;

			if (s == 0) {
				dbg->loose_seen = seen;
				dbg->loose_empty = emp;
				dbg->loose_bad = bad;
			} else {
				dbg->nodes_seen = seen;
				dbg->nodes_empty = emp;
				dbg->nodes_bad = bad;
			}
		}

		dbg->cached = g_nloot[0] + g_nloot[1];
	}

	return g_nloot[0] + g_nloot[1];
}

static int vehicle_seat_count(uint64_t seats, int* occupied) {
	if (!PL(seats) || !class_named(rr_u64(seats), "VehicleSeatsModel"))
		return 0;

	uint64_t map = rr_u64(seats + RR_OFF_SEATS_DATA);
	if (!PL(map) || !class_named(rr_u64(map), "ReferenceMapData`2"))
		return 0;

	uint64_t list = rr_u64(map + 0x18);
	if (!PL(list) || !class_named(rr_u64(list), "List`1"))
		return 0;

	int n = -1;
	uint64_t array = rr_u64(list + 0x10);
	uint64_t length = 0;
	if (!rr_read(list + 0x18, &n, 4) || n < 1 || n > 32 || !PL(array) ||
		!rr_read(array + 0x18, &length, 8) || length < static_cast<uint64_t>(n) || length > 256)
		return 0;

	uint64_t items[32];
	if (!rr_read(array + 0x20, items, static_cast<size_t>(n) * sizeof(items[0])))
		return 0;

	int count = 0;
	for (int i = 0; i < n; ++i) {
		uint64_t seat = items[i];
		if (!PL(seat) || !class_named(rr_u64(seat), "VehicleSeatData"))
			return 0;

		uint64_t flag = rr_u64(seat + RR_OFF_SEAT_OCCUPIED);
		uint8_t value = 255;
		if (!PL(flag) || !class_named(rr_u64(flag), "BoolData") || !rr_read(flag + 0x18, &value, 1) || value > 1)
			return 0;

		if (value) {
			uint64_t iddata = rr_u64(seat + RR_OFF_SEAT_ENTITY_ID);
			int32_t id = -1;
			if (!PL(iddata) || !rr_read(iddata + 0x18, &id, 4) || id < 0)
				return 0;

			++count;
		}
	}

	*occupied = count;
	return 1;
}

static void cache_vehicle_render_root(veh_cache* vehicle, uint64_t transform) {
	if (!u_is(transform, "Transform"))
		return;

	uint64_t native = rr_u64(transform + 0x10);
	uint64_t hierarchy = PL(native) ? rr_u64(native + 0x28) : 0;
	int index = PL(native) ? rr_i32(native + 0x30) : -1;
	int capacity = PL(hierarchy) ? rr_i32(hierarchy + 0x10) : 0;
	if (capacity <= 0 || capacity > 65536 || index < 0 || index >= capacity)
		return;

	uint64_t arrays[4];
	if (!rr_read(hierarchy + 0x18, arrays, sizeof(arrays)) || !PL(arrays[0]) || !PL(arrays[1]) || !PL(arrays[3]) ||
		rr_u64(arrays[3] + static_cast<uint64_t>(index) * 8) != native)
		return;

	int depth = 0;
	while (index >= 0 && index < capacity && depth < RR_VEHICLE_POSE_DEPTH) {
		vehicle->render_trs[depth++] = arrays[0] + static_cast<uint64_t>(index) * sizeof(mesh_trs);
		if (!rr_read(arrays[1] + static_cast<uint64_t>(index) * sizeof(index), &index, sizeof(index)))
			return;
	}

	if (index == -1) {
		vehicle->render_depth = depth;
		vehicle->render_transform = transform;
		vehicle->render_native = native;
		vehicle->render_hierarchy = hierarchy;
		vehicle->render_index = rr_i32(native + 0x30);
		vehicle->render_view_at = GetTickCount();
	}
}

static void cache_vehicle_views(veh_cache* vehicles, int count) {
	uint64_t updater = g_views_updater;
	uint64_t battle = g_battle;
	if (!views_updater_valid(updater, battle) || rr_u64(battle + RR_OFF_BATTLE_WORLD) != g_world)
		return;

	for (int kind = 0; kind < 2; ++kind) {
		uint64_t dict = rr_u64(updater + (kind ? RR_OFF_VIEWS_HELICOPTERS : RR_OFF_VIEWS_CARS));
		uint64_t entries = 0;
		int n = 0;
		int stride = 0;
		if (!u_dict(dict, &n, &entries, &stride) || n > 4096 || stride != 0x18)
			continue;

		n = dict_rows(entries, n, 0x18, g_rows_veh, sizeof(g_rows_veh));
		for (int i = 0; i < n; ++i) {
			const uint8_t* entry = g_rows_veh + static_cast<size_t>(i) * 0x18;
			int32_t id = 0;
			uint64_t view = 0;
			memcpy(&id, entry + 8, 4);
			memcpy(&view, entry + 0x10, 8);
			if (!PL(view))
				continue;

			int j = 0;
			for (; j < count; ++j) {
				if (vehicles[j].kind == kind && vehicles[j].id == id)
					break;
			}

			if (j == count || !class_named(rr_u64(view), kind ? "HelicopterEntityView" : "CarEntityView"))
				continue;

			if (InterlockedCompareExchange(&g_any_seated, 0, 0))
				cache_vehicle_render_root(&vehicles[j], rr_u64(view + (kind ? 0x30 : 0x28)));
		}
	}
}

static void vehicle_owner_role(uint64_t object, int kind, char* role, size_t capacity) {
	if (!capacity)
		return;

	role[0] = 0;
	uint64_t model = rr_u64(object + (kind ? RR_OFF_HELI_OWNER_ROLE : RR_OFF_CAR_OWNER_ROLE));
	if (!u_is(model, "PrimitiveModel`1"))
		return;

	uint64_t data = rr_u64(model + 0x10);
	if (!u_is(data, "ReferenceData`1"))
		return;

	uint64_t description = rr_u64(data + RR_OFF_REF_VALUE);
	if (!u_is(description, "PlayerRoleDescription"))
		return;

	if (!u_string(rr_u64(description + RR_OFF_DESC_NAME), role, capacity))
		role[0] = 0;
}

static void cache_vehicles() {
	uint64_t world = g_world;
	uint64_t klass = 0;
	if (!PL(world) || !rr_read(world, &klass, 8) || klass != g_k_world)
		return;

	int count = 0;
	for (int kind = 0; kind < 2; ++kind) {
		int begin = count;
		int failed = 0;
		uint64_t dict = rr_u64(world + (kind ? RR_OFF_WEM_HELICOPTERS : RR_OFF_WEM_CARS));
		int used = 0;
		if (!g_mem_ok || (dict && (!PL(dict) || !rr_read(dict + U_DICT_COUNT, &used, 4) || used < 0 || used > 4096)))
			failed = 1;

		int n = 0;
		int stride = 0;
		uint64_t entries = 0;
		if (!failed && used && (!u_dict(dict, &n, &entries, &stride) || stride != 0x18 || n != used))
			failed = 1;

		if (!failed && n && dict_rows(entries, n, 0x18, g_rows_veh, sizeof(g_rows_veh)) != n)
			failed = 1;

		for (int i = 0; !failed && i < n && count < RR_MAX_VEHICLES; ++i) {
			const uint8_t* entry = g_rows_veh + static_cast<size_t>(i) * 0x18;
			uint8_t head[(RR_OFF_CAR_ID > RR_OFF_HELI_ID ? RR_OFF_CAR_ID : RR_OFF_HELI_ID) + 4];
			int32_t key = 0;
			int32_t id = 0;
			uint64_t obj = 0;
			uint64_t k = 0;
			memcpy(&key, entry + 8, 4);
			memcpy(&obj, entry + 0x10, 8);
			if (!PL(obj) || !rr_read(obj, head, sizeof(head)))
				continue;

			memcpy(&k, head, 8);
			memcpy(&id, head + (kind ? RR_OFF_HELI_ID : RR_OFF_CAR_ID), 4);
			if (id != key || !class_named(k, kind ? "HelicopterModel" : "CarModel"))
				continue;

			uint64_t tr = rr_u64(obj + (kind ? RR_OFF_HELI_TRANSFORM : RR_OFF_CAR_TRANSFORM));
			if (!PL(tr))
				continue;

			veh_cache* v = &g_vehicles_stage[count];
			memset(v, 0, sizeof(*v));
			v->obj = obj;
			v->klass = k;
			v->tr = tr;
			v->id = id;
			v->kind = kind;
			vehicle_owner_role(obj, kind, v->role, sizeof(v->role));
			int want_seats = (g_cfg.show_vehicle_markers && g_cfg.show_vehicle_occupants) || InterlockedCompareExchange(&g_rider_count, 0, 0) > 0;
			if (want_seats) {
				uint64_t seats = rr_u64(obj + (kind ? RR_OFF_HELI_SEATS : RR_OFF_CAR_SEATS));
				v->occupants_known = vehicle_seat_count(seats, &v->occupants);
			}

			uint64_t desc = rr_u64(obj + (kind ? RR_OFF_HELI_DESC : RR_OFF_CAR_DESC));
			uint64_t name = PL(desc) ? rr_u64(desc + 0x10) : 0;
			if (PL(name))
				u_string(name, v->name, sizeof(v->name));

			if (!v->name[0])
				snprintf(v->name, sizeof(v->name), "%s", kind ? "HELICOPTER" : "CAR");

			v->engine = -1;
			v->unowned = -1;
			v->rented = -1;
			v->speed = -1.0f;
			if (g_cfg.show_vehicle_markers) {
				uint64_t control = rr_u64(obj + (kind ? RR_OFF_HELI_CONTROL_OWNER : RR_OFF_CAR_CONTROL_OWNER));
				uint64_t engine = rr_u64(obj + (kind ? RR_OFF_HELI_ENGINE : RR_OFF_CAR_ENGINE));
				uint64_t velocity = rr_u64(obj + (kind ? RR_OFF_HELI_VELOCITY : RR_OFF_CAR_VELOCITY));
				uint64_t unowned = rr_u64(obj + (kind ? RR_OFF_HELI_UNOWNED : RR_OFF_CAR_UNOWNED));
				uint64_t rented = rr_u64(obj + (kind ? RR_OFF_HELI_RENTED : RR_OFF_CAR_RENTED));
				uint64_t data = 0;
				uint8_t flag = 0;
				float vel[3];
				if (u_is(control, kind ? "HelicopterControlOwnerModel" : "CarControlOwnerModel")) {
					uint64_t driver = rr_u64(control + RR_OFF_CONTROL_DRIVER);
					if (u_is(driver, "BattleCharacterModel"))
						v->driver_obj = driver;
				}

				if (u_is(engine, "VehicleEngineModel")) {
					data = rr_u64(engine + RR_OFF_ENGINE_ACTIVE);
					if (u_is(data, "BoolData") && rr_read(data + RR_OFF_PRIM_VALUE, &flag, 1) && flag <= 1)
						v->engine = flag;
				}

				if (u_is(velocity, "VelocityModel")) {
					data = rr_u64(velocity + RR_OFF_VELOCITY_DATA);
					if (PL(data) && rr_read(data + RR_OFF_PRIM_VALUE, vel, sizeof(vel)) &&
						std::isfinite(vel[0]) && std::isfinite(vel[1]) && std::isfinite(vel[2])) {
						float s = sqrtf(vel[0] * vel[0] + vel[1] * vel[1] + vel[2] * vel[2]);
						if (s >= 0.0f && s < 200.0f)
							v->speed = s;
					}
				}

				if (u_is(unowned, "PrimitiveModel`1")) {
					data = rr_u64(unowned + RR_OFF_PRIM_MODEL_DATA);
					if (u_is(data, "BoolData") && rr_read(data + RR_OFF_PRIM_VALUE, &flag, 1) && flag <= 1)
						v->unowned = flag;
				}

				if (u_is(rented, "PrimitiveModel`1")) {
					data = rr_u64(rented + RR_OFF_PRIM_MODEL_DATA);
					if (u_is(data, "BoolData") && rr_read(data + RR_OFF_PRIM_VALUE, &flag, 1) && flag <= 1)
						v->rented = flag;
				}
			}

			++count;
		}

		if (failed) {
			count = begin;
			if (g_cs_ready)
				EnterCriticalSection(&g_cache_cs);

			for (int i = 0; g_vehicle_world == world && i < g_nvehicles && count < RR_MAX_VEHICLES; ++i) {
				if (g_vehicles[i].kind == kind) {
					g_vehicles_stage[count] = g_vehicles[i];
					g_vehicles_stage[count].occupants_known = 0;
					g_vehicles_stage[count++].occupants = 0;
				}
			}

			if (g_cs_ready)
				LeaveCriticalSection(&g_cache_cs);
		}
	}

	if (world != g_world)
		return;

	for (int i = 0; i < count; ++i)
		g_vehicles_stage[i].render_depth = 0;

	cache_vehicle_views(g_vehicles_stage, count);
	if (world != g_world)
		return;

	static veh_cache previous_vehicles[RR_MAX_VEHICLES];
	int previous_count = 0;
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	if (g_vehicle_world == world) {
		previous_count = g_nvehicles;
		if (previous_count > 0)
			memcpy(previous_vehicles, g_vehicles, static_cast<size_t>(previous_count) * sizeof(previous_vehicles[0]));
	}

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	for (int i = 0; i < count; ++i) {
		veh_cache* v = &g_vehicles_stage[i];
		if (v->render_depth)
			continue;

		for (int j = 0; j < previous_count; ++j) {
			const veh_cache* old = &previous_vehicles[j];
			if (old->obj != v->obj || old->id != v->id || old->kind != v->kind ||
				!old->render_depth || !old->render_view_at || GetTickCount() - old->render_view_at > 1500)
				continue;

			uint64_t h = old->render_hierarchy;
			uint64_t native = old->render_native;
			int capacity = PL(h) ? rr_i32(h + 0x10) : 0;
			uint64_t slots = PL(h) ? rr_u64(h + 0x30) : 0;
			if (old->render_index < 0 || old->render_index >= capacity || capacity > 65536 ||
				!PL(slots) || rr_u64(old->render_transform + 0x10) != native ||
				rr_u64(native + 0x28) != h || rr_i32(native + 0x30) != old->render_index ||
				rr_u64(slots + static_cast<uint64_t>(old->render_index) * 8) != native)
				break;

			memcpy(v->render_trs, old->render_trs, sizeof(v->render_trs));
			v->render_depth = old->render_depth;
			v->render_transform = old->render_transform;
			v->render_native = native;
			v->render_hierarchy = h;
			v->render_index = old->render_index;
			v->render_view_at = old->render_view_at;
			break;
		}
	}

	if (world != g_world)
		return;

	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	memcpy(g_vehicles, g_vehicles_stage, sizeof(veh_cache) * static_cast<size_t>(count));
	g_nvehicles = count;
	g_vehicle_world = world;
	++g_vehicle_generation;
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);
}

static void resolve_party_members(DWORD now);
static void resolve_aim_tripods(DWORD now);
static void scan_worker_start_init();

void game_reattach_reset() {
	AcquireSRWLockExclusive(&shey_esp_lock);
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	g_ncache = 0;
	g_nvehicles = 0;
	g_nloot[0] = g_nloot[1] = 0;
	g_nworld_markers = 0;
	g_markers_world = 0;
	g_markers_stamp = 0;
	g_nplot_infos = 0;
	g_plot_ndecoders = 0;
	rr_plot_reset();
	memset(&shey_plots_saved, 0, sizeof(shey_plots_saved));
	shey_plot_published_world = 0;
	shey_plot_published_at = 0;
	shey_cash_world = 0;
	shey_cash_at = 0;
	shey_cash_count = 0;
	g_nhide_objects = 0;
	memset(&g_hide_snapshot, 0, sizeof(g_hide_snapshot));
	g_hide_world = 0;
	g_hide_stamp = 0;
	g_loot_world[0] = g_loot_world[1] = 0;
	g_loot_stamp[0] = g_loot_stamp[1] = 0;
	g_vehicle_world = 0;
	g_vehicle_generation++;
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	g_world = 0;
	g_cam_obj = 0;
	g_k_world = 0;
	g_k_char = 0;
	g_k_cam = 0;
	g_k_battle = 0;
	g_battle = 0;
	g_battle_model = 0;
	g_views_updater = 0;
	g_aim_updater = 0;
	InterlockedExchange(&g_naim_tripods, 0);
	g_aim_tripods_at = 0;
	g_party_members = 0;
	g_party_members_at = 0;
	InterlockedExchange64(&g_recoil_model, 0);
	InterlockedExchange64(&g_recoil_updater, 0);
	g_saved_pid = 0;
	g_saved_world = 0;
	g_nregions = 0;
	g_nheap = 0;
	g_entry_inst = 0;
	g_gom = 0;
	ReleaseSRWLockExclusive(&shey_esp_lock);
}

int rr_local_rotation_models(uint64_t* rot, uint64_t* rot_interp) {
	if (rot)
		*rot = 0;

	if (rot_interp)
		*rot_interp = 0;

	uint64_t be = g_battle;
	if (!PL(be) || !class_named(rr_u64(be), "BattleEntitiesModel"))
		return 0;

	uint64_t pe = rr_u64(be + RR_OFF_BE_PLAYER);
	if (!PL(pe) || !class_named(rr_u64(pe), "PlayerEntityModel"))
		return 0;

	uint64_t cm = rr_u64(pe + RR_OFF_PE_CLIENT_MODEL);
	if (!PL(cm) || !class_named(rr_u64(cm), "PlayerClientModel"))
		return 0;

	uint64_t a = rr_u64(cm + RR_OFF_CCM_ROTATION);
	uint64_t b = rr_u64(cm + RR_OFF_CCM_ROTATION_INTERP);
	if (PL(a) && class_named(rr_u64(a), "CharacterRotationModel") && rot)
		*rot = a;

	if (PL(b) && class_named(rr_u64(b), "CharacterRotationModel") && rot_interp)
		*rot_interp = b;

	return (rot && *rot) || (rot_interp && *rot_interp);
}

uint64_t rr_local_transform() {
	uint64_t tr = 0;
	if (!g_cs_ready)
		return 0;

	EnterCriticalSection(&g_cache_cs);
	for (int i = 0; i < g_ncache; ++i) {
		if (g_cache[i].local) {
			tr = g_cache[i].tr;
			break;
		}
	}

	LeaveCriticalSection(&g_cache_cs);
	if (!PL(tr) || !class_named(rr_u64(tr), "CharacterTransformModel"))
		return 0;

	return tr;
}

uint64_t rr_local_player() {
	uint64_t obj = 0;
	if (!g_cs_ready)
		return 0;

	EnterCriticalSection(&g_cache_cs);
	for (int i = 0; i < g_ncache; ++i) {
		if (g_cache[i].local) {
			obj = g_cache[i].obj;
			break;
		}
	}

	LeaveCriticalSection(&g_cache_cs);
	return obj;
}

int rr_local_transforms(uint64_t* sim_tr, uint64_t* server_tr) {
	if (sim_tr)
		*sim_tr = 0;

	if (server_tr)
		*server_tr = 0;

	uint64_t obj = rr_local_player();
	if (!PL(obj))
		return 0;

	uint64_t s = rr_u64(obj + RR_OFF_CHAR_TRANSFORM);
	if (!PL(s) || !class_named(rr_u64(s), "CharacterTransformModel"))
		s = 0;

	uint64_t a = 0;
	uint64_t sim = sim_for_server(obj);
	if (PL(sim)) {
		a = rr_u64(sim + RR_OFF_CHAR_TRANSFORM);
		if (!PL(a) || !class_named(rr_u64(a), "CharacterTransformModel"))
			a = 0;
	}

	if (!a)
		a = s;

	if (server_tr)
		*server_tr = s;

	if (sim_tr)
		*sim_tr = a;

	return a != 0;
}

uint64_t rr_battle_input() {
	uint64_t bm = g_battle_model;
	if (!PL(bm) || !class_named(rr_u64(bm), "BattleModel"))
		return 0;

	uint64_t bim = rr_u64(bm + RR_OFF_BATTLE_INPUT);
	if (!PL(bim) || !class_named(rr_u64(bim), "BattleInputModel"))
		return 0;

	return bim;
}

uint64_t rr_battle_model() {
	uint64_t bm = g_battle_model;
	if (!PL(bm) || !class_named(rr_u64(bm), "BattleModel"))
		return 0;

	return bm;
}

uint64_t rr_find_class(const char* name) {
	if (!name || !g_name_lo || !g_name_hi)
		return 0;

	return find_class(name);
}

uint64_t rr_resolve_class(const char* name, const char* field) {
	if (!name || !field)
		return 0;

	if (!g_nregions)
		find_heap_regions();

	uint64_t k = resolve_named_class(name, field);
	if (!PL(k) && g_name_lo && g_name_hi)
		k = find_class(name);

	return PL(k) ? k : 0;
}

uint64_t rr_resolve_class_in(const char* ns, const char* name, const char* field) {
	if (!name || !field)
		return 0;

	if (!g_nregions)
		find_heap_regions();

	resolve_lock();
	g_resolve_ns = ns;
	uint64_t k = resolve_named_class_unlocked(name, field);
	g_resolve_ns = nullptr;
	resolve_unlock();
	return PL(k) ? k : 0;
}

uint64_t rr_find_instance_of(uint64_t klass, unsigned field_off, const char* field_class, uint64_t field_ref) {
	if (!PL(klass) || (!field_class && !field_ref))
		return 0;

	return find_instance_of(klass, field_off, field_class, field_ref);
}

int rr_character_visible_models(rr_vis_ent* out, int max) {
	static uint8_t rows[4096 * 0x18];
	uint64_t battle = g_battle;
	if (!out || max <= 0 || !PL(battle) || !class_named(rr_u64(battle), "BattleEntitiesModel"))
		return 0;

	uint64_t dict = rr_u64(battle + RR_OFF_BATTLE_MODELS);
	uint64_t entries = 0;
	int n = 0;
	int stride = 0;
	if (!u_dict(dict, &n, &entries, &stride) || stride != 0x18 || n > 4096)
		return 0;

	if (!rr_read(entries, rows, static_cast<size_t>(n) * 0x18))
		return 0;

	int count = 0;
	for (int i = 0; i < n && count < max; ++i) {
		int32_t hash = 0;
		int32_t key = 0;
		uint64_t ent = 0;
		uint64_t client = 0;
		int local = 0;
		memcpy(&hash, rows + i * 0x18, 4);
		memcpy(&key, rows + i * 0x18 + 8, 4);
		memcpy(&ent, rows + i * 0x18 + 0x10, 8);
		if (hash < 0 || !PL(ent))
			continue;

		if (class_named(rr_u64(ent), "PlayerEntityModel")) {
			client = rr_u64(ent + RR_OFF_BEM_PLAYER_CLIENT);
			local = 1;
		} else if (class_named(rr_u64(ent), "BattleCharacterEntityModel")) {
			client = rr_u64(ent + RR_OFF_BEM_CHAR_CLIENT);
			local = 0;
		} else {
			continue;
		}

		if (!PL(client))
			continue;

		uint64_t vis = rr_u64(client + RR_OFF_CCM_VISIBLE);
		if (!u_is(vis, "BattleCharacterVisibleModel"))
			continue;

		out[count].visible = vis;
		out[count].id = key;
		out[count].local = local;
		++count;
	}

	return count;
}

int rr_write_sent_look(float yaw, float pitch) {
	return rr_write_sent_look_at(rr_battle_input(), yaw, pitch, 1, 0);
}

uint64_t rr_sent_look_bind(uint64_t* rot_out) {
	uint64_t bm = g_battle_model;
	if (rot_out)
		*rot_out = 0;

	if (!PL(bm) || !class_named(rr_u64(bm), "BattleModel"))
		return 0;

	uint64_t bim = rr_u64(bm + RR_OFF_BATTLE_INPUT);
	if (!PL(bim) || !class_named(rr_u64(bim), "BattleInputModel"))
		return 0;

	if (rot_out) {
		uint64_t rot = rr_u64(bm + RR_OFF_BATTLE_ROT_INPUT);
		if (PL(rot) && class_named(rr_u64(rot), "PlayerRotationInputModel"))
			*rot_out = rot;
	}

	return bim;
}

int rr_write_sent_look_at(uint64_t bim, float yaw, float pitch, int mark_changed, int sim_offset_ms) {
	if (!PL(bim) || !std::isfinite(yaw) || !std::isfinite(pitch) || fabsf(pitch) > 1.4f)
		return 0;

	float v[2] = { yaw, pitch };
	if (!rr_write(bim + RR_OFF_BIM_LOOK, v, sizeof(v)))
		return 0;

	if (mark_changed) {
		uint8_t one = 1;
		rr_write(bim + RR_OFF_BIM_LOOK_CHANGED, &one, 1);
	}

	if (sim_offset_ms > 0) {
		int32_t sim = sim_offset_ms;
		rr_write(bim + RR_OFF_BIM_SHOT_SIM, &sim, sizeof(sim));
	}

	return 1;
}

int rr_write_shot_look_offset(uint64_t bim, int32_t value) {
	if (!PL(bim) || value < 0)
		return 0;

	return rr_write(bim + RR_OFF_BIM_SHOT_LOOK_OFFSET, &value, sizeof(value));
}

int rr_read_rot_input(uint64_t rot, float* yaw, float* pitch) {
	float y = 0.0f;
	float p = 0.0f;
	if (!PL(rot) || !yaw || !pitch)
		return 0;

	if (!rr_read(rot + RR_OFF_ROT_YAW, &y, sizeof(y)) || !rr_read(rot + RR_OFF_ROT_PITCH, &p, sizeof(p)))
		return 0;

	if (!std::isfinite(y) || !std::isfinite(p) || fabsf(p) > 1.6f)
		return 0;

	*yaw = y;
	*pitch = p;
	return 1;
}

struct resolve_job {
	char m_name[64];
	char m_field[64];
	unsigned ref_off;
	uint64_t ref;
	volatile LONG64* out;
	volatile LONG* busy;
};

static DWORD WINAPI resolve_job_thread(LPVOID p) {
	resolve_job* j = static_cast<resolve_job*>(p);
	uint64_t k = rr_resolve_class(j->m_name, j->m_field);
	uint64_t inst = PL(k) ? find_instance_of(k, j->ref_off, nullptr, j->ref) : 0;
	InterlockedExchange64(j->out, static_cast<LONG64>(inst));
	InterlockedExchange(j->busy, 0);
	free(j);
	return 0;
}

static void resolve_job_start(const char* name, const char* field, unsigned ref_off, uint64_t ref, volatile LONG64* out, volatile LONG* busy) {
	if (InterlockedCompareExchange(busy, 1, 0))
		return;

	resolve_job* j = static_cast<resolve_job*>(calloc(1, sizeof(*j)));
	if (!j) {
		InterlockedExchange(busy, 0);
		return;
	}

	snprintf(j->m_name, sizeof(j->m_name), "%s", name ? name : "");
	snprintf(j->m_field, sizeof(j->m_field), "%s", field ? field : "");
	j->ref_off = ref_off;
	j->ref = ref;
	j->out = out;
	j->busy = busy;
	HANDLE h = CreateThread(nullptr, 0, resolve_job_thread, j, 0, nullptr);
	if (h) {
		CloseHandle(h);
	} else {
		free(j);
		InterlockedExchange(busy, 0);
	}
}

uint64_t rr_look_input_updater(uint64_t bim, uint64_t rot) {
	static uint64_t cached = 0;
	static volatile LONG64 found = 0;
	static volatile LONG busy = 0;
	static DWORD asked_at = 0;
	DWORD now = GetTickCount();
	if (!PL(bim)) {
		cached = 0;
		return 0;
	}

	if (PL(cached) && rr_u64(cached + RR_OFF_LIU_BATTLE_INPUT) == bim)
		return cached;

	cached = 0;
	uint64_t inst = static_cast<uint64_t>(InterlockedExchange64(&found, 0));
	if (PL(inst) && rr_u64(inst + RR_OFF_LIU_BATTLE_INPUT) == bim &&
		(!PL(rot) || rr_u64(inst + RR_OFF_LIU_ROT_INPUT) == rot) &&
		class_named(rr_u64(inst), "LookInputUpdater")) {
		cached = inst;
		return cached;
	}

	if (!InterlockedCompareExchange(&busy, 0, 0) && (!asked_at || (now - asked_at) >= 2000)) {
		asked_at = now;
		resolve_job_start("LookInputUpdater", "_lookDirection", RR_OFF_LIU_BATTLE_INPUT, bim, &found, &busy);
	}

	return 0;
}

uint64_t rr_look_sensitivity_model(uint64_t rot) {
	static uint64_t cached_updater = 0;
	static uint64_t cached_sens = 0;
	static volatile LONG64 found = 0;
	static volatile LONG busy = 0;
	static DWORD asked_at = 0;
	DWORD now = GetTickCount();
	if (!PL(rot)) {
		cached_updater = cached_sens = 0;
		return 0;
	}

	if (PL(cached_updater) && rr_u64(cached_updater + RR_OFF_KSLIU_ROT_INPUT) == rot && PL(cached_sens))
		return cached_sens;

	cached_updater = cached_sens = 0;
	uint64_t inst = static_cast<uint64_t>(InterlockedExchange64(&found, 0));
	if (PL(inst) && rr_u64(inst + RR_OFF_KSLIU_ROT_INPUT) == rot) {
		uint64_t sens = rr_u64(inst + RR_OFF_KSLIU_SENSITIVITY);
		if (PL(sens) && class_named(rr_u64(sens), "SensitivityModel")) {
			cached_updater = inst;
			cached_sens = sens;
			return cached_sens;
		}
	}

	if (!InterlockedCompareExchange(&busy, 0, 0) && (!asked_at || (now - asked_at) >= 2000)) {
		asked_at = now;
		resolve_job_start("KeyboardShooterLookInputUpdater", "_sensitivityModel", RR_OFF_KSLIU_ROT_INPUT, rot, &found, &busy);
	}

	return 0;
}

int rr_read_look_sensitivity(uint64_t sens, float* rad_per_count, int* invert_y) {
	float v = 0.0f;
	uint8_t inv = 0;
	if (!PL(sens) || !rad_per_count || !invert_y)
		return 0;

	if (!rr_read(sens + RR_OFF_SENS_WEAPON_VALUE, &v, sizeof(v)) || !rr_read(sens + RR_OFF_SENS_INVERT_Y, &inv, 1))
		return 0;

	if (!std::isfinite(v) || fabsf(v) < 1e-7f || fabsf(v) > 1.0f)
		return 0;

	*rad_per_count = v;
	*invert_y = inv != 0;
	return 1;
}

int rr_look_input_blocked(uint64_t updater) {
	float v[2];
	if (!PL(updater) || !rr_read(updater + RR_OFF_LIU_LOOK_DIRECTION, v, sizeof(v)))
		return 0;

	return std::isnan(v[0]) || std::isnan(v[1]);
}

int rr_look_input_block(uint64_t updater, int block) {
	float v[2];
	uint32_t qnan = 0x7FC00000u;
	if (!PL(updater))
		return 0;

	if (block) {
		memcpy(&v[0], &qnan, sizeof(v[0]));
		v[1] = v[0];
	} else {
		v[0] = v[1] = 0.0f;
	}

	return rr_write(updater + RR_OFF_LIU_LOOK_DIRECTION, v, sizeof(v));
}

uint64_t rr_look_rotation_updater(uint64_t rot) {
	static uint64_t cached = 0;
	static volatile LONG64 found = 0;
	static volatile LONG busy = 0;
	static DWORD asked_at = 0;
	DWORD now = GetTickCount();
	if (!PL(rot)) {
		cached = 0;
		return 0;
	}

	if (PL(cached) && rr_u64(cached + RR_OFF_PLRU_ROT_INPUT) == rot)
		return cached;

	cached = 0;
	uint64_t inst = static_cast<uint64_t>(InterlockedExchange64(&found, 0));
	if (PL(inst) && rr_u64(inst + RR_OFF_PLRU_ROT_INPUT) == rot &&
		class_named(rr_u64(inst), "PlayerLookRotationUpdater")) {
		cached = inst;
		return cached;
	}

	if (!InterlockedCompareExchange(&busy, 0, 0) && (!asked_at || (now - asked_at) >= 2000)) {
		asked_at = now;
		resolve_job_start("PlayerLookRotationUpdater", "_rotationInputModel", RR_OFF_PLRU_ROT_INPUT, rot, &found, &busy);
	}

	return 0;
}

int rr_look_rotation_redirect(uint64_t updater, uint64_t from, uint64_t to) {
	if (!PL(updater) || !PL(from) || !PL(to))
		return 0;

	uint64_t cur = rr_u64(updater + RR_OFF_PLRU_ROTATION);
	if (!g_mem_ok)
		return 0;

	if (cur == to)
		return 1;

	if (cur != from)
		return 0;

	return rr_write(updater + RR_OFF_PLRU_ROTATION, &to, sizeof(to));
}

static uint64_t rr_weapon_inertia_data(uint64_t rot) {
	static uint64_t cached_updater = 0;
	static uint64_t cached_data = 0;
	static volatile LONG64 found = 0;
	static volatile LONG busy = 0;
	static DWORD asked_at = 0;
	DWORD now = GetTickCount();
	if (!PL(rot)) {
		cached_updater = cached_data = 0;
		return 0;
	}

	if (PL(cached_updater) && rr_u64(cached_updater + RR_OFF_OWIU_ROT_INPUT) == rot &&
		rr_u64(cached_updater + RR_OFF_OWIU_INERTIA_DATA) == cached_data)
		return cached_data;

	cached_updater = cached_data = 0;
	uint64_t inst = static_cast<uint64_t>(InterlockedExchange64(&found, 0));
	if (PL(inst) && rr_u64(inst + RR_OFF_OWIU_ROT_INPUT) == rot) {
		uint64_t data = rr_u64(inst + RR_OFF_OWIU_INERTIA_DATA);
		if (PL(data) && class_named(rr_u64(data), "WeaponInertiaData")) {
			cached_updater = inst;
			cached_data = data;
			return cached_data;
		}
	}

	if (!InterlockedCompareExchange(&busy, 0, 0) && (!asked_at || (now - asked_at) >= 2000)) {
		asked_at = now;
		resolve_job_start("OpticsWeaponInertiaUpdater", "_inertiaData", RR_OFF_OWIU_ROT_INPUT, rot, &found, &busy);
	}

	return 0;
}

static uint64_t local_client_model() {
	uint64_t be = g_battle;
	if (!PL(be) || !class_named(rr_u64(be), "BattleEntitiesModel"))
		return 0;

	uint64_t pe = rr_u64(be + RR_OFF_BE_PLAYER);
	if (!PL(pe) || !class_named(rr_u64(pe), "PlayerEntityModel"))
		return 0;

	uint64_t cm = rr_u64(pe + RR_OFF_PE_CLIENT_MODEL);
	return PL(cm) && class_named(rr_u64(cm), "PlayerClientModel") ? cm : 0;
}

int rr_aim_mod_targets(rr_aim_mods* out) {
	if (!out)
		return 0;

	memset(out, 0, sizeof(*out));
	if (!PL(g_world) || !PL(g_battle))
		return 0;

	uint64_t rot = 0;
	rr_sent_look_bind(&rot);
	out->rot = rot;
	uint64_t cm = local_client_model();
	if (PL(cm)) {
		uint64_t v = rr_u64(cm + RR_OFF_PCM_RECOIL_MODEL);
		if (PL(v) && class_named(rr_u64(v), "RecoilModel"))
			out->recoil_model = v;

		v = rr_u64(cm + RR_OFF_PCM_FAKE_SPREAD);
		if (PL(v) && class_named(rr_u64(v), "PlayerFakeSpreadModel"))
			out->fake_spread = v;
	}

	uint64_t v = static_cast<uint64_t>(InterlockedCompareExchange64(&g_recoil_updater, 0, 0));
	if (PL(v) && class_named(rr_u64(v), "SpriteRecoilModelUpdater") &&
		(!out->recoil_model || rr_u64(v + RR_OFF_SRMU_RECOIL_MODEL) == out->recoil_model))
		out->recoil_updater = v;

	uint64_t local = rr_local_player();
	if (PL(local) && g_k_char && rr_u64(local) == g_k_char) {
		uint64_t priv = rr_u64(local + RR_OFF_BC_PRIVATE);
		if (PL(priv) && class_named(rr_u64(priv), "BattleCharacterPrivateModel")) {
			v = rr_u64(priv + RR_OFF_BCP_WEAPON_SPREAD_ARGS);
			if (PL(v) && class_named(rr_u64(v), "WeaponSpreadArgsModel"))
				out->spread_args = v;
		}
	}

	if (PL(rot))
		out->inertia_data = rr_weapon_inertia_data(rot);

	return (out->recoil_model || out->recoil_updater || out->fake_spread || out->spread_args || out->inertia_data) ? 1 : 0;
}

int rr_write_rot_input(uint64_t rot, float yaw, float pitch) {
	if (!PL(rot) || !std::isfinite(yaw) || !std::isfinite(pitch) || fabsf(pitch) > 1.4f)
		return 0;

	if (!class_named(rr_u64(rot), "PlayerRotationInputModel"))
		return 0;

	if (!rr_write(rot + RR_OFF_ROT_YAW, &yaw, sizeof(yaw)) || !rr_write(rot + RR_OFF_ROT_PITCH, &pitch, sizeof(pitch)))
		return 0;

	rr_q4 q{};
	fc_unity_quat(yaw, pitch, &q);
	float q4[4] = { q.x, q.y, q.z, q.w };
	return rr_write(rot + RR_OFF_ROT_QUAT, q4, sizeof(q4));
}

int rr_local_stance_probe(rr_stance_probe* out) {
	uint8_t v = 0;
	if (!out)
		return 0;

	memset(out, 0, sizeof(*out));
	out->target_aiming_value = -1;
	out->aimed_value = -1;
	out->armed_value = -1;
	out->turning_start = -1;
	uint64_t local = rr_local_player();
	if (!PL(local) || !g_k_char || rr_u64(local) != g_k_char)
		return 0;

	uint64_t priv = rr_u64(local + RR_OFF_BC_PRIVATE);
	if (!PL(priv) || !class_named(rr_u64(priv), "BattleCharacterPrivateModel"))
		return 0;

	uint64_t stance = rr_u64(local + RR_OFF_BC_BATTLE_STANCE);
	if (PL(stance) && class_named(rr_u64(stance), "BattleStanceModel")) {
		out->stance = stance;
		rr_read(stance + RR_OFF_BSM_END_TS, &out->end_ts, sizeof(out->end_ts));
		uint64_t cfg = rr_u64(stance + RR_OFF_BSM_CONFIG);
		if (PL(cfg) && class_named(rr_u64(cfg), "BattleCharacterSkeletonDeformationConfig")) {
			rr_read(cfg + RR_OFF_SKELCFG_STANCE_DURATION, &out->duration, sizeof(out->duration));
			rr_read(cfg + RR_OFF_SKELCFG_TURN_ANGLE, &out->turn_angle, sizeof(out->turn_angle));
			rr_read(cfg + RR_OFF_SKELCFG_TURN_THRESHOLD, &out->turn_threshold, sizeof(out->turn_threshold));
			rr_read(cfg + RR_OFF_SKELCFG_TURN_DURATION, &out->turn_duration, sizeof(out->turn_duration));
		}

		uint64_t data = rr_u64(stance + RR_OFF_BSM_DATA);
		if (PL(data) && class_named(rr_u64(data), "ReferenceData`1")) {
			out->stance_data = data;
			out->stance_value = rr_u64(data + RR_OFF_REFDATA_VALUE);
		}
	}

	uint64_t model = rr_u64(local + RR_OFF_BC_ARMED);
	uint64_t data = (PL(model) && class_named(rr_u64(model), "ArmedModel")) ? rr_u64(model + RR_OFF_ARMED_DATA) : 0;
	if (PL(data) && class_named(rr_u64(data), "BoolData") && rr_read(data + RR_OFF_PRIM_VALUE, &v, 1) && v <= 1) {
		out->armed_data = data;
		out->armed_value = v;
	}

	model = rr_u64(local + RR_OFF_BC_TURNING);
	data = (PL(model) && class_named(rr_u64(model), "TurningModel")) ? rr_u64(model + RR_OFF_TURNING_START) : 0;
	if (PL(data) && (class_named(rr_u64(data), "LongData") || class_named(rr_u64(data), "TimestampData")))
		rr_read(data + RR_OFF_PRIM_VALUE, &out->turning_start, sizeof(out->turning_start));

	uint64_t be = g_battle;
	if (PL(be) && class_named(rr_u64(be), "BattleEntitiesModel")) {
		uint64_t pe = rr_u64(be + RR_OFF_BE_PLAYER);
		uint64_t cm = PL(pe) && class_named(rr_u64(pe), "PlayerEntityModel") ? rr_u64(pe + RR_OFF_PE_CLIENT_MODEL) : 0;
		uint64_t am = PL(cm) && class_named(rr_u64(cm), "PlayerClientModel") ? rr_u64(cm + RR_OFF_CCM_AIMING) : 0;
		if (PL(am) && class_named(rr_u64(am), "CharacterAimingModel"))
			out->aim_model = am;
	}

	model = rr_u64(priv + RR_OFF_BCP_TARGET_AIMING);
	data = (PL(model) && class_named(rr_u64(model), "PrimitiveModel`1")) ? rr_u64(model + RR_OFF_PRIM_MODEL_DATA) : 0;
	if (PL(data) && class_named(rr_u64(data), "BoolData") && rr_read(data + RR_OFF_PRIM_VALUE, &v, 1) && v <= 1) {
		out->target_aiming = data;
		out->target_aiming_value = v;
	}

	model = rr_u64(priv + RR_OFF_BCP_AIMING);
	data = (PL(model) && class_named(rr_u64(model), "AimingModel")) ? rr_u64(model + RR_OFF_AIMING_DATA) : 0;
	if (PL(data) && class_named(rr_u64(data), "BoolData") && rr_read(data + RR_OFF_PRIM_VALUE, &v, 1) && v <= 1) {
		out->aiming = data;
		out->aimed_value = v;
	}

	return 1;
}

int rr_shot_event() {
	static uint64_t cached_local = 0;
	static uint64_t cached_event = 0;
	static DWORD validated_at = 0;
	uint64_t local = rr_local_player();
	DWORD now = GetTickCount();
	uint8_t invoked = 0;
	if (!PL(local)) {
		cached_event = 0;
		return -1;
	}

	if (!PL(cached_event) || cached_local != local || now - validated_at >= 100) {
		cached_event = 0;
		if (!g_k_char || rr_u64(local) != g_k_char)
			return -1;

		uint64_t priv = rr_u64(local + RR_OFF_BC_PRIVATE);
		if (!PL(priv) || !class_named(rr_u64(priv), "BattleCharacterPrivateModel"))
			return -1;

		uint64_t ev = rr_u64(priv + RR_OFF_BCP_SHOT_EVENT);
		if (!PL(ev) || !class_named(rr_u64(ev), "EventModel"))
			return -1;

		cached_local = local;
		cached_event = ev;
		validated_at = now;
	}

	if (!rr_read(cached_event + RR_OFF_EVENT_INVOKED, &invoked, 1) || invoked > 1) {
		cached_event = 0;
		return -1;
	}

	return invoked ? 1 : 0;
}

int rr_write_target_aiming(uint64_t bim, int value) {
	uint8_t v = value ? 1 : 0;
	uint8_t one = 1;
	if (!PL(bim) || !rr_write(bim + RR_OFF_BIM_TARGET_AIMING, &v, 1))
		return 0;

	return rr_write(bim + RR_OFF_BIM_TARGET_AIMING_CHANGED, &one, 1);
}

static int unit_vec(const rr_v3* v) {
	if (!v || !std::isfinite(v->x) || !std::isfinite(v->y) || !std::isfinite(v->z))
		return 0;

	float len = v->x * v->x + v->y * v->y + v->z * v->z;
	return len > 0.81f && len < 1.21f;
}

int rr_write_camera_pose(const rr_v3* pos, const rr_v3* fwd, const rr_v3* right, const rr_v3* up, const rr_q4* rot, int write_rot) {
	uint64_t cam = g_cam_obj;
	if (!camera_validate(cam) || !pos || !unit_vec(fwd) || !unit_vec(right) || !unit_vec(up))
		return 0;

	if (!std::isfinite(pos->x) || !std::isfinite(pos->y) || !std::isfinite(pos->z))
		return 0;

	if (fabsf(pos->x) > 100000.0f || fabsf(pos->y) > 100000.0f || fabsf(pos->z) > 100000.0f)
		return 0;

	if (!rr_write(cam + RR_OFF_CAM_POS, pos, sizeof(rr_v3)) ||
		!rr_write(cam + RR_OFF_CAM_FWD, fwd, sizeof(rr_v3)) ||
		!rr_write(cam + RR_OFF_CAM_RIGHT, right, sizeof(rr_v3)) ||
		!rr_write(cam + RR_OFF_CAM_UP, up, sizeof(rr_v3)))
		return 0;

	if (write_rot && rot && std::isfinite(rot->x) && std::isfinite(rot->y) && std::isfinite(rot->z) && std::isfinite(rot->w))
		rr_write(cam + RR_OFF_CAM_ROT, rot, sizeof(rr_q4));

	return 1;
}

static uint64_t g_fc_row = 0;
static uint64_t g_fc_move_input = 0;
static uint64_t g_fc_rotation_input = 0;
static uint64_t g_fc_session_updater = 0;
static uint64_t g_fc_transform = 0;
static uint64_t g_fc_brain_slot = 0;
static uint64_t g_fc_brain_orig = 0;
static uint64_t g_fc_model_ref = 0;
static uint64_t g_fc_idle_slot = 0;
static uint64_t g_fc_idle_orig = 0;
static uint64_t g_fc_reset_ref = 0;
static volatile LONG g_fc_trs_ok = 0;
static rr_v3 g_fc_initial_pos{};
static char g_fc_note[192];

const char* rr_freecam_note() { return g_fc_note; }

static void fc_note(const char* text) {
	snprintf(g_fc_note, sizeof(g_fc_note), "%s", text ? text : "");
	dlog("freecam: %s\n", g_fc_note);
}

static int freecam_input_quat_valid(const rr_q4* q) {
	float n = q->x * q->x + q->y * q->y + q->z * q->z + q->w * q->w;
	return std::isfinite(n) && n > 0.95f && n < 1.05f;
}

static uint64_t freecam_brain() {
	uint64_t bu = static_cast<uint64_t>(InterlockedCompareExchange64(&g_battle_updater, 0, 0));
	if (!PL(bu) || !class_named(rr_u64(bu), "BattleUpdater"))
		return 0;

	uint64_t view = rr_u64(bu + 0x10);
	if (!PL(view) || !class_named(rr_u64(view), "BattleScreenView"))
		return 0;

	uint64_t brain = rr_u64(view + 0xA8);
	return PL(brain) && class_named(rr_u64(brain), "CinemachineBrain") ? brain : 0;
}

static void cham_matrix_multiply(const float a[12], const float b[12], float out[12]) {
	for (int r = 0; r < 3; ++r) {
		for (int c = 0; c < 3; ++c)
			out[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c];

		out[r * 4 + 3] = a[r * 4] * b[3] + a[r * 4 + 1] * b[7] + a[r * 4 + 2] * b[11] + a[r * 4 + 3];
	}
}

static int cham_local_matrix(const mesh_trs* t, float m[12]) {
	float x = t->q[0];
	float y = t->q[1];
	float z = t->q[2];
	float w = t->q[3];
	float sx = t->s[0];
	float sy = t->s[1];
	float sz = t->s[2];
	float norm = x * x + y * y + z * z + w * w;
	if (!std::isfinite(norm) || norm < 0.25f || norm > 2.25f || !std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz) ||
		!std::isfinite(t->p[0]) || !std::isfinite(t->p[1]) || !std::isfinite(t->p[2]))
		return 0;

	m[0] = (1 - 2 * (y * y + z * z)) * sx;
	m[1] = 2 * (x * y - z * w) * sy;
	m[2] = 2 * (x * z + y * w) * sz;
	m[3] = t->p[0];
	m[4] = 2 * (x * y + z * w) * sx;
	m[5] = (1 - 2 * (x * x + z * z)) * sy;
	m[6] = 2 * (y * z - x * w) * sz;
	m[7] = t->p[1];
	m[8] = 2 * (x * z - y * w) * sx;
	m[9] = 2 * (y * z + x * w) * sy;
	m[10] = (1 - 2 * (x * x + y * y)) * sz;
	m[11] = t->p[2];
	return 1;
}

static void quat_mul(const float a[4], const float b[4], float out[4]) {
	out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
}

static int freecam_slots(uint64_t transform, uint64_t* slots, int* depth) {
	if (!class_named(rr_u64(transform), "Transform"))
		return 0;

	uint64_t native = rr_u64(transform + 0x10);
	uint64_t hierarchy = PL(native) ? rr_u64(native + 0x28) : 0;
	int index = PL(native) ? rr_i32(native + 0x30) : -1;
	int capacity = PL(hierarchy) ? rr_i32(hierarchy + 0x10) : 0;
	uint64_t arrays[4];
	if (capacity <= 0 || capacity > 65536 || index < 0 || index >= capacity)
		return 0;

	if (!rr_read(hierarchy + 0x18, arrays, sizeof(arrays)) || !PL(arrays[0]) || !PL(arrays[1]) ||
		!PL(arrays[3]) || rr_u64(arrays[3] + static_cast<uint64_t>(index) * 8) != native)
		return 0;

	int count = 0;
	while (index >= 0 && index < capacity && count < RR_VEHICLE_POSE_DEPTH) {
		slots[count++] = arrays[0] + static_cast<uint64_t>(index) * sizeof(mesh_trs);
		if (!rr_read(arrays[1] + static_cast<uint64_t>(index) * sizeof(index), &index, sizeof(index)))
			return 0;
	}

	if (index != -1)
		return 0;

	*depth = count;
	return count > 0;
}

static int freecam_parent_world(const mesh_trs* chain, int depth, float m[12], float q[4]) {
	q[0] = q[1] = q[2] = 0.0f;
	q[3] = 1.0f;
	m[0] = m[5] = m[10] = 1.0f;
	m[1] = m[2] = m[3] = m[4] = m[6] = m[7] = m[8] = m[9] = m[11] = 0.0f;
	if (depth <= 1)
		return 1;

	for (int i = depth - 1; i >= 1; --i) {
		float local[12];
		float combined[12];
		float nq[4];
		float norm = 0.0f;
		for (int axis = 0; axis < 4; ++axis)
			norm += chain[i].q[axis] * chain[i].q[axis];

		if (!(norm > 0.25f && norm < 2.25f) || !cham_local_matrix(&chain[i], local))
			return 0;

		cham_matrix_multiply(m, local, combined);
		memcpy(m, combined, sizeof(combined));
		quat_mul(q, chain[i].q, nq);
		memcpy(q, nq, sizeof(nq));
	}

	return 1;
}

static int freecam_transform_world(uint64_t transform, rr_v3* pos, rr_q4* rot) {
	uint64_t slots[RR_VEHICLE_POSE_DEPTH];
	mesh_trs chain[RR_VEHICLE_POSE_DEPTH];
	float world[12];
	float q[4];
	float local[12];
	float full[12];
	float wq[4];
	int depth = 0;
	if (!PL(transform) || !class_named(u_klass(transform), "Transform"))
		return 0;

	int ok = freecam_slots(transform, slots, &depth);
	for (int i = 0; ok && i < depth; ++i)
		ok = rr_read(slots[i], &chain[i], sizeof(chain[i]));

	ok = ok && freecam_parent_world(chain, depth, world, q);
	if (!ok || !cham_local_matrix(&chain[0], local))
		return 0;

	cham_matrix_multiply(world, local, full);
	quat_mul(q, chain[0].q, wq);
	if (pos) {
		pos->x = full[3];
		pos->y = full[7];
		pos->z = full[11];
	}

	if (rot) {
		rot->x = wq[0];
		rot->y = wq[1];
		rot->z = wq[2];
		rot->w = wq[3];
	}

	return std::isfinite(full[3]) && std::isfinite(full[7]) && std::isfinite(full[11]);
}

int rr_freecam_hold_player() {
	const uint64_t zero = 0;
	return PL(g_fc_move_input) && rr_write(g_fc_move_input + 0x10, &zero, 8);
}

static int freecam_list(uint64_t composite, uint64_t* items, int32_t* count) {
	if (!PL(composite) || !class_named(rr_u64(composite), "CompositeUpdater"))
		return 0;

	uint64_t list = rr_u64(composite + 0x10);
	if (!PL(list))
		return 0;

	*items = rr_u64(list + U_LIST_ITEMS);
	*count = rr_i32(list + U_LIST_SIZE);
	return PL(*items) && *count > 0 && *count <= 512 && rr_u64(*items + U_ARR_LEN) >= static_cast<uint64_t>(*count);
}

static uint64_t freecam_reset_updater() {
	uint64_t player = rr_u64(g_fc_session_updater + 0x110);
	if (!PL(player) || !class_named(rr_u64(player), "BattlePlayerUpdater"))
		return 0;

	uint64_t inputs = rr_u64(player + 0x68);
	if (!PL(inputs) || !class_named(rr_u64(inputs), "InputsUpdater"))
		return 0;

	uint64_t items = 0;
	int32_t count = 0;
	if (!freecam_list(rr_u64(inputs + 0x18), &items, &count))
		return 0;

	for (int32_t i = 0; i < count; ++i) {
		uint64_t u = rr_u64(items + U_ARR_DATA + static_cast<uint64_t>(i) * 8);
		if (PL(u) && class_named(rr_u64(u), "ResetMoveDirectionUpdater") && rr_u64(u + 0x10) == g_fc_move_input)
			return u;
	}

	return 0;
}

static int freecam_input_swap_apply() {
	uint64_t upd = static_cast<uint64_t>(InterlockedCompareExchange64(&g_city_input_updater, 0, 0));
	if (!PL(upd) || !class_named(rr_u64(upd), "PlayerCityInputStateUpdater") || rr_u64(upd + 0x10) != g_battle)
		return 0;

	uint64_t array = rr_u64(upd + 0x30);
	if (!PL(array))
		return 0;

	int32_t count = rr_i32(array + U_ARR_LEN);
	if (count <= 0 || count > 512)
		return 0;

	uint64_t slot = 0;
	uint64_t orig = 0;
	for (int32_t i = 0; i < count; ++i) {
		uint64_t entry = array + U_ARR_DATA + static_cast<uint64_t>(i) * 0x10;
		if (rr_i32(entry) == 4) {
			slot = entry + 8;
			orig = rr_u64(slot);
			break;
		}
	}

	uint64_t items = 0;
	int32_t n = 0;
	if (!slot || !freecam_list(orig, &items, &n))
		return 0;

	int matched = 0;
	for (int32_t i = 0; i < n; ++i) {
		uint64_t u = rr_u64(items + U_ARR_DATA + static_cast<uint64_t>(i) * 8);
		if (PL(u) && class_named(rr_u64(u), "MoveShooterKeyboardInputUpdater") && rr_u64(u + 0x28) == g_fc_move_input)
			matched = 1;
	}

	uint64_t reset = freecam_reset_updater();
	if (!matched || !reset)
		return 0;

	g_fc_idle_slot = slot;
	g_fc_idle_orig = orig;
	g_fc_reset_ref = reset;
	return rr_write(slot, &reset, 8);
}

static void freecam_input_swap_restore() {
	if (g_fc_idle_slot && PL(g_fc_idle_orig) &&
		class_named(rr_u64(g_fc_idle_orig), "CompositeUpdater") &&
		rr_u64(g_fc_idle_slot) == g_fc_reset_ref)
		rr_write(g_fc_idle_slot, &g_fc_idle_orig, 8);

	g_fc_idle_slot = 0;
	g_fc_idle_orig = 0;
	g_fc_reset_ref = 0;
}

static int freecam_shey_prepare() {
	uint64_t cam_upd = rr_u64(g_fc_session_updater + 0x128);
	uint64_t model = rr_u64(g_battle_model + RR_OFF_BATTLE_CAMERA);
	uint64_t brain = freecam_brain();
	if (!PL(model) || !class_named(rr_u64(model), "BattleCameraModel") || !brain)
		return 0;

	uint64_t items = 0;
	int32_t count = 0;
	if (!PL(cam_upd) || !class_named(rr_u64(cam_upd), "BattleCameraUpdater") ||
		!freecam_list(rr_u64(cam_upd + 0x10), &items, &count))
		return 0;

	for (int32_t i = 0; i < count; ++i) {
		uint64_t slot = items + U_ARR_DATA + static_cast<uint64_t>(i) * 8;
		uint64_t u = rr_u64(slot);
		if (!PL(u))
			continue;

		if (!g_fc_brain_slot && class_named(rr_u64(u), "CameraBrainUpdater") && rr_u64(u + 0x10) == brain) {
			g_fc_brain_slot = slot;
			g_fc_brain_orig = u;
		}

		if (!g_fc_model_ref && class_named(rr_u64(u), "BattleCameraModelUpdater") && rr_u64(u + 0x10) == model)
			g_fc_model_ref = u;
	}

	return g_fc_brain_slot && g_fc_model_ref;
}

static void freecam_shey_restore() {
	if (g_fc_brain_slot && PL(g_fc_brain_orig) &&
		class_named(rr_u64(g_fc_brain_orig), "CameraBrainUpdater") &&
		rr_u64(g_fc_brain_slot) == g_fc_model_ref)
		rr_write(g_fc_brain_slot, &g_fc_brain_orig, sizeof(g_fc_brain_orig));

	g_fc_brain_slot = 0;
	g_fc_brain_orig = 0;
	g_fc_model_ref = 0;
}

void rr_freecam_bind(int on) {
	uint64_t bm = 0;
	uint64_t native = 0;
	uint64_t hierarchy = 0;
	uint64_t rows = 0;
	int32_t index = 0;
	int32_t count = 0;
	mesh_trs initial{};
	rr_q4 native_q{};
	rr_q4 input_q{};
	if (!on) {
		InterlockedExchange(&g_fc_trs_ok, 0);
		freecam_input_swap_restore();
		freecam_shey_restore();
		g_fc_transform = g_fc_row = g_fc_move_input = g_fc_rotation_input = g_fc_session_updater = 0;
		return;
	}

	if (InterlockedCompareExchange(&g_fc_trs_ok, 0, 0))
		return;

	g_fc_session_updater = static_cast<uint64_t>(InterlockedCompareExchange64(&g_battle_updater, 0, 0));
	if (!PL(g_fc_session_updater) || !class_named(rr_u64(g_fc_session_updater), "BattleUpdater"))
		goto fail;

	bm = rr_u64(g_fc_session_updater + 0xE0);
	if (!PL(bm) || bm != g_battle_model || !class_named(rr_u64(bm), "BattleModel"))
		goto fail;

	g_fc_move_input = rr_u64(bm + 0x48);
	g_fc_rotation_input = rr_u64(bm + 0x40);
	if (!PL(g_fc_move_input) || !class_named(rr_u64(g_fc_move_input), "PlayerMovementInputModel") ||
		!PL(g_fc_rotation_input) || !class_named(rr_u64(g_fc_rotation_input), "PlayerRotationInputModel") ||
		!freecam_shey_prepare())
		goto fail;

	g_fc_transform = rr_u64(g_fc_model_ref + 0x18);
	if (!PL(g_fc_transform) || !class_named(rr_u64(g_fc_transform), "Transform"))
		goto fail;

	native = rr_u64(g_fc_transform + 0x10);
	if (!PL(native))
		goto fail;

	hierarchy = rr_u64(native + 0x28);
	index = rr_i32(native + 0x30);
	if (!PL(hierarchy))
		goto fail;

	count = rr_i32(hierarchy + 0x10);
	rows = rr_u64(hierarchy + 0x18);
	if (!PL(rows) || count <= 0 || count > 512 || index < 0 || index >= count)
		goto fail;

	g_fc_row = rows + 0x30ULL * static_cast<uint64_t>(index);
	if (!rr_read(g_fc_row, &initial, sizeof(initial)))
		goto fail;

	memcpy(&native_q, initial.q, sizeof(native_q));
	if (!freecam_input_quat_valid(&native_q) || !rr_read_look_rotation(&input_q) ||
		fabsf(native_q.x * input_q.x + native_q.y * input_q.y + native_q.z * input_q.z + native_q.w * input_q.w) < 0.98f)
		goto fail;

	for (int i = 0; i < 3; ++i) {
		if (!std::isfinite(initial.p[i]) || fabsf(initial.p[i]) > 100000.0f ||
			!std::isfinite(initial.s[i]) || initial.s[i] < 0.1f || initial.s[i] > 10.0f)
			goto fail;
	}

	memcpy(&g_fc_initial_pos, initial.p, sizeof(g_fc_initial_pos));
	if (!freecam_input_swap_apply() || !rr_freecam_hold_player() || !rr_write(g_fc_brain_slot, &g_fc_model_ref, 8))
		goto fail;

	InterlockedExchange(&g_fc_trs_ok, 1);
	fc_note("shey raw TRS + input/model updater swaps");
	return;
fail:
	rr_freecam_bind(0);
	fc_note("shey bind failed; slots restored");
}

int rr_read_look_rotation(rr_q4* out) {
	return out && PL(g_fc_rotation_input) &&
		class_named(rr_u64(g_fc_rotation_input), "PlayerRotationInputModel") &&
		rr_read(g_fc_rotation_input + 0x1C, out, sizeof(*out)) && freecam_input_quat_valid(out);
}

int rr_write_render_camera(const rr_v3* pos, const rr_q4* rot) {
	if (!pos || !rot || !InterlockedCompareExchange(&g_fc_trs_ok, 0, 0) ||
		!freecam_input_quat_valid(rot) || !PL(g_fc_transform) ||
		static_cast<uint64_t>(InterlockedCompareExchange64(&g_battle_updater, 0, 0)) != g_fc_session_updater ||
		rr_u64(g_fc_session_updater + 0xE0) != g_battle_model ||
		rr_u64(g_fc_idle_slot) != g_fc_reset_ref || rr_u64(g_fc_brain_slot) != g_fc_model_ref ||
		!class_named(rr_u64(g_fc_move_input), "PlayerMovementInputModel"))
		return 0;

	if (!PL(g_fc_row))
		return 0;

	return rr_write(g_fc_row, pos, 12) && rr_write(g_fc_row + 0x10, rot, 16) && rr_freecam_hold_player();
}

int rr_freecam_pivot(rr_v3* out) {
	if (!out || !InterlockedCompareExchange(&g_fc_trs_ok, 0, 0))
		return 0;

	*out = g_fc_initial_pos;
	return 1;
}

int rr_freecam_probe(rr_v3* pos, rr_q4* rot, rr_v3* brain_pos, rr_q4* brain_rot) {
	uint64_t brain = freecam_brain();
	if (!InterlockedCompareExchange(&g_fc_trs_ok, 0, 0) || !freecam_transform_world(g_fc_transform, pos, rot))
		return 0;

	if (brain_pos) {
		memset(brain_pos, 0, sizeof(*brain_pos));
		if (brain)
			rr_read(brain + RR_OFF_BRAIN_RAW_POS, brain_pos, sizeof(*brain_pos));
	}

	if (brain_rot) {
		memset(brain_rot, 0, sizeof(*brain_rot));
		if (brain)
			rr_read(brain + RR_OFF_BRAIN_RAW_ROT, brain_rot, sizeof(*brain_rot));
	}

	return 1;
}

static int read_tripod_desc(uint64_t addr, rr_tripod_desc* out) {
	float v[6];
	if (!PL(addr) || !rr_read(addr, v, sizeof(v)))
		return 0;

	for (int i = 0; i < 6; ++i) {
		if (!std::isfinite(v[i]) || fabsf(v[i]) > 20.0f)
			return 0;
	}

	out->height = v[0];
	out->shoulder.x = v[1];
	out->shoulder.y = v[2];
	out->shoulder.z = v[3];
	out->hand = v[4];
	out->distance = v[5];
	return 1;
}

static int party_members_valid(uint64_t data) {
	return PL(data) && class_named(u_klass(data), "BattlePartyMembersData");
}

static void resolve_party_members(DWORD now) {
	uint64_t bm = g_battle_model;
	if (party_members_valid(g_party_members))
		return;

	if (g_party_members_at && (now - g_party_members_at) < 15000)
		return;

	g_party_members_at = now;
	g_party_members = 0;
	for (uint32_t off = 0x10; PL(bm) && off + 8 <= 0x658 && !g_party_members; off += 8) {
		uint64_t child = rr_u64(bm + off);
		uint64_t kids[16];
		if (!PL(child))
			continue;

		if (party_members_valid(child)) {
			g_party_members = child;
			break;
		}

		if (!rr_read(child + 0x10, kids, sizeof(kids)))
			continue;

		for (int i = 0; i < 16; ++i) {
			if (party_members_valid(kids[i])) {
				g_party_members = kids[i];
				break;
			}
		}
	}

	if (!g_party_members) {
		uint64_t k = resolve_named_class("BattlePartyMemberModelsUpdater", "_partyMembersData");
		uint64_t updater = PL(k) ? find_instance_of(k, RR_OFF_PARTY_UPDATER_MEMBERS, "BattlePartyMembersData", 0) : 0;
		if (PL(updater))
			g_party_members = rr_u64(updater + RR_OFF_PARTY_UPDATER_MEMBERS);
	}

	dlog("party members data=%llX", static_cast<unsigned long long>(g_party_members));
}

struct dmg_track {
	int32_t id;
	int dealt;
	int tick_damage;
	long long tick;
	DWORD at;
	int was_dead;
};

static dmg_track g_dmg[DMG_TRACKS];
static long long g_dmg_tick = 0;

static dmg_track* dmg_slot(int32_t id, DWORD now) {
	dmg_track* oldest = &g_dmg[0];
	for (int i = 0; i < DMG_TRACKS; ++i) {
		if (g_dmg[i].id == id && g_dmg[i].at)
			return &g_dmg[i];

		if (g_dmg[i].at < oldest->at)
			oldest = &g_dmg[i];
	}

	memset(oldest, 0, sizeof(*oldest));
	oldest->id = id;
	oldest->at = now;
	return oldest;
}

static uint64_t dictionary_data_items(uint64_t dd) {
	if (!PL(dd))
		return 0;

	for (uint32_t off = 0x28; off <= 0x48; off += 8) {
		uint64_t v = rr_u64(dd + off);
		if (u_is(v, "Dictionary`2"))
			return v;
	}

	return 0;
}

static void track_damage(const ent_cache* local, DWORD now) {
	static DWORD diag_at = 0;
	long long tick = 0;
	int n = 0;
	int stride = 0;
	int diag = 0;
	char dn[48] = "-";
	char tn[48] = "-";
	char hn[48] = "-";
	if (!local || !PL(local->obj))
		return;

	if ((now - diag_at) >= 5000) {
		diag_at = now;
		diag = 1;
	}

	uint64_t data = rr_u64(local->obj + RR_OFF_CHAR_DATA);
	uint64_t private_data = PL(data) ? rr_u64(data + RR_OFF_DATA_PRIVATE) : 0;
	uint64_t damage = u_is(private_data, "BattleCharacterPrivateData") ? rr_u64(private_data + RR_OFF_PRIVATE_DAMAGE) : 0;
	uint64_t tick_obj = PL(damage) ? rr_u64(damage + RR_OFF_DAMAGE_TICK) : 0;
	uint64_t hits = PL(damage) ? rr_u64(damage + RR_OFF_DAMAGE_HITS) : 0;
	uint64_t dict = dictionary_data_items(hits);
	uint64_t entries = 0;
	if (PL(tick_obj))
		rr_read(tick_obj + RR_OFF_PRIM_VALUE, &tick, sizeof(tick));

	if (diag) {
		if (PL(damage))
			u_class_name(u_klass(damage), dn, sizeof(dn));

		if (PL(tick_obj))
			u_class_name(u_klass(tick_obj), tn, sizeof(tn));

		if (PL(hits))
			u_class_name(u_klass(hits), hn, sizeof(hn));

		dlog("damage path: private=%llX damage=%llX(%s) tick=%llX(%s)=%lld hits=%llX(%s) dict=%llX",
			static_cast<unsigned long long>(private_data), static_cast<unsigned long long>(damage), dn,
			static_cast<unsigned long long>(tick_obj), tn, tick, static_cast<unsigned long long>(hits), hn, static_cast<unsigned long long>(dict));
	}

	if (!dict || !u_dict(dict, &n, &entries, &stride) || n < 0 || n > 64 || stride != 0x18)
		return;

	if (n && tick != g_dmg_tick)
		dlog("damage path: tick %lld with %d hit entries", tick, n);

	uint8_t rows[64 * 0x18];
	n = dict_rows(entries, n, 0x18, rows, sizeof(rows));
	for (int i = 0; i < n; ++i) {
		const uint8_t* row = rows + static_cast<size_t>(i) * 0x18;
		uint64_t hit = 0;
		int32_t id = 0;
		int32_t dmg = 0;
		memcpy(&id, row + 8, 4);
		memcpy(&hit, row + 0x10, 8);
		if (id <= 0 || !u_is(hit, "HitData"))
			continue;

		uint64_t dmg_obj = rr_u64(hit + RR_OFF_HIT_DAMAGE);
		if (!u_is(dmg_obj, "IntData") || !rr_read(dmg_obj + RR_OFF_PRIM_VALUE, &dmg, sizeof(dmg)))
			continue;

		if (dmg <= 0 || dmg > 10000)
			continue;

		dmg_track* t = dmg_slot(id, now);
		if (t->tick != tick) {
			t->tick = tick;
			t->tick_damage = 0;
		}

		if (dmg > t->tick_damage) {
			t->dealt += dmg - t->tick_damage;
			t->tick_damage = dmg;
			t->at = now;
			dlog("damage: target=%d +%d dealt=%d tick=%lld", id, dmg, t->dealt, tick);
		}
	}

	g_dmg_tick = tick;
}

static int dealt_damage(int32_t id, int dead, DWORD now) {
	for (int i = 0; i < DMG_TRACKS; ++i) {
		dmg_track* t = &g_dmg[i];
		if (t->id != id || !t->at)
			continue;

		if (dead) {
			t->was_dead = 1;
			return t->dealt;
		}

		if (t->was_dead || (now - t->at) > 180000) {
			memset(t, 0, sizeof(*t));
			return 0;
		}

		return t->dealt;
	}

	return 0;
}

struct party_hp {
	int32_t id;
	int health;
};

static int read_party_health(party_hp* out, int max) {
	uint64_t data = g_party_members;
	if (!party_members_valid(data))
		return 0;

	uint64_t list = rr_u64(data + RR_OFF_REFMAP_ITEMS);
	if (!u_is(list, "List`1"))
		return 0;

	int count = rr_i32(list + U_LIST_SIZE);
	uint64_t array = rr_u64(list + U_LIST_ITEMS);
	if (!PL(array) || count < 0 || count > 16 || rr_u64(array + U_ARR_LEN) < static_cast<uint64_t>(count))
		return 0;

	int n = 0;
	for (int i = 0; i < count && n < max; ++i) {
		uint64_t m = rr_u64(array + U_ARR_DATA + static_cast<uint64_t>(i) * 8);
		int32_t id = -1;
		int32_t hp = -1;
		if (!u_is(m, "BattlePartyMemberData"))
			continue;

		uint64_t v = rr_u64(m + RR_OFF_PARTY_MEMBER_ENTITY);
		if (!u_is(v, "IntData") || !rr_read(v + RR_OFF_PRIM_VALUE, &id, sizeof(id)) || id <= 0)
			continue;

		v = rr_u64(m + RR_OFF_PARTY_MEMBER_HEALTH);
		if (u_is(v, "IntData"))
			rr_read(v + RR_OFF_PRIM_VALUE, &hp, sizeof(hp));

		out[n].id = id;
		out[n].health = hp;
		++n;
	}

	return n;
}

static void resolve_aim_tripods(DWORD now) {
	if (InterlockedCompareExchange(&g_naim_tripods, 0, 0) > 0)
		return;

	if (g_aim_tripods_at && (now - g_aim_tripods_at) < 15000)
		return;

	g_aim_tripods_at = now;
	uint64_t k = resolve_named_class("WeaponAimCameraDescriptions", "DefaultThirdPerson");
	if (!PL(k)) {
		dlog("aim tripods: class not found");
		return;
	}

	uint64_t statics = rr_u64(k + U_CLASS_STATIC);
	if (!PL(statics)) {
		dlog("aim tripods: no statics");
		return;
	}

	int n = 0;
	for (int i = 0; i < RR_AIM_CAM_ITEMS; ++i) {
		uint64_t item = rr_u64(statics + 8 + static_cast<uint64_t>(i) * 8);
		if (!PL(item) || !class_named(u_klass(item), "WeaponAimCameraDescription"))
			continue;

		if (read_tripod_desc(item + RR_OFF_AIM_CAM_STAND, &g_aim_tripods[n]) &&
			read_tripod_desc(item + RR_OFF_AIM_CAM_CROUCH, &g_aim_tripods[n + 1]))
			n += 2;
	}

	dlog("aim tripods: %d rigs from %d items", n, RR_AIM_CAM_ITEMS);
	InterlockedExchange(&g_naim_tripods, n);
}

int rr_aim_tripod_descs(rr_tripod_desc* out, int max) {
	int n = static_cast<int>(InterlockedCompareExchange(&g_naim_tripods, 0, 0));
	if (!out || max <= 0 || n <= 0)
		return 0;

	if (n > max)
		n = max;

	memcpy(out, g_aim_tripods, sizeof(rr_tripod_desc) * static_cast<size_t>(n));
	return n;
}

int rr_config_tripod_descs(rr_tripod_desc out[2]) {
	uint64_t local = rr_local_player();
	if (!out || !PL(local))
		return 0;

	uint64_t cfg = rr_u64(local + RR_OFF_CHAR_CONFIG);
	if (!PL(cfg) || !class_named(u_klass(cfg), "BattleCharacterConfig"))
		return 0;

	if (!read_tripod_desc(cfg + 0x30, &out[0]) || !read_tripod_desc(cfg + 0x48, &out[1]))
		return 0;

	return 2;
}

struct xf_job {
	const ent_cache* src;
	const uint16_t* idx;
	int count;
	int need;
	float (*dst)[6];
	uint8_t* ok;
	volatile LONG next;
	volatile LONG done;
	volatile LONG run;
};

static xf_job g_xf{};
static HANDLE g_xf_sem = nullptr;
static HANDLE g_xf_done = nullptr;
static int g_xf_started = 0;

static DWORD WINAPI xf_thread(LPVOID p) {
	(void)p;
	for (;;) {
		WaitForSingleObject(g_xf_sem, INFINITE);
		if (!InterlockedCompareExchange(&g_xf.run, 0, 0))
			return 0;

		for (;;) {
			LONG k = InterlockedIncrement(&g_xf.next) - 1;
			if (k >= g_xf.count)
				break;

			int i = g_xf.idx ? g_xf.idx[k] : static_cast<int>(k);
			if (i >= RR_MAX_PLAYERS)
				continue;

			g_xf.ok[i] = rr_read(g_xf.src[i].tr + RR_OFF_CTM_X, g_xf.dst[i], TR_READ_LEN) ? 1 : 0;
		}

		if (InterlockedIncrement(&g_xf.done) == g_xf.need)
			SetEvent(g_xf_done);
	}

	return 0;
}

static void xf_pool_init() {
	if (g_xf_started)
		return;

	g_xf_sem = CreateSemaphoreA(nullptr, 0, XF_THREADS * 4, nullptr);
	g_xf_done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
	if (!g_xf_sem || !g_xf_done)
		return;

	for (int i = 0; i < XF_THREADS; i++) {
		HANDLE th = CreateThread(nullptr, 0, xf_thread, nullptr, 0, nullptr);
		if (th)
			CloseHandle(th);
	}

	g_xf_started = 1;
}

static int xf_read_idx(const ent_cache* src, const uint16_t* idx, int count, float (*dst)[6], uint8_t* ok) {
	if (count <= 0)
		return 0;

	static unsigned batch_retries = 0;
	if (g_batch_state < 0 && (++batch_retries % 128u) == 0u)
		g_batch_state = 0;

	if (g_batch_state >= 0 && count <= BATCH_MAX) {
		static mem_rd_req reqs[BATCH_MAX];
		for (int k = 0; k < count; k++) {
			int i = idx[k];
			reqs[k].addr = src[i].tr + RR_OFF_CTM_X;
			reqs[k].size = TR_READ_LEN;
			reqs[k].dst = dst[i];
		}

		int r = rr_read_batch(reqs, count);
		if (r == -1) {
			g_batch_state = -1;
		} else {
			int good = 0;
			for (int k = 0; k < count; k++) {
				int i = idx[k];
				const float* f = dst[i];
				ok[i] = (f[0] != 0.0f || f[1] != 0.0f || f[2] != 0.0f ||
					f[3] != 0.0f || f[4] != 0.0f || f[5] != 0.0f) ? 1 : 0;
				good += ok[i];
			}

			return good;
		}
	}

	if (!g_xf_started || count <= 3) {
		for (int k = 0; k < count; k++) {
			int i = idx[k];
			ok[i] = rr_read(src[i].tr + RR_OFF_CTM_X, dst[i], TR_READ_LEN) ? 1 : 0;
		}

		return count;
	}

	g_xf.src = src;
	g_xf.idx = idx;
	g_xf.count = count;
	g_xf.dst = dst;
	g_xf.ok = ok;
	g_xf.next = 0;
	g_xf.done = 0;
	int workers = count < XF_THREADS ? count : XF_THREADS;
	g_xf.need = workers;
	InterlockedExchange(&g_xf.run, 1);
	ReleaseSemaphore(g_xf_sem, workers, nullptr);
	WaitForSingleObject(g_xf_done, 50);
	return count;
}

struct skel_cfg {
	uint64_t cfg;
	int count;
	int stride;
	int loff;
	int length;
	int group[4];
	int ok;
};

static skel_cfg g_skelcfg{};

static int skel_config(uint64_t cfg) {
	if (g_skelcfg.ok && g_skelcfg.cfg == cfg)
		return 1;

	memset(&g_skelcfg, 0, sizeof(g_skelcfg));
	int count = rr_i32(cfg + 0x10);
	int stride = rr_i32(cfg + 0x14);
	int loff = rr_i32(cfg + 0x18);
	int length = rr_i32(cfg + 0x20);
	int group[4] = { rr_i32(cfg + 0x48), rr_i32(cfg + 0x44), rr_i32(cfg + 0x40), rr_i32(cfg + 0x38) };
	if (count < 2 || count > RR_MAX_BONES || stride < 9 || stride > 16 || loff < 0 || loff + 3 >= stride || length < 0 || length >= stride)
		return 0;

	for (int i = 0; i < 4; ++i) {
		if (group[i] < 0 || group[i] >= count)
			return 0;
	}

	g_skelcfg.cfg = cfg;
	g_skelcfg.count = count;
	g_skelcfg.stride = stride;
	g_skelcfg.loff = loff;
	g_skelcfg.length = length;
	memcpy(g_skelcfg.group, group, sizeof(group));
	g_skelcfg.ok = 1;
	return 1;
}

static int build_bones(uint64_t skel, float yaw, float px, float py, float pz, float out[RR_MAX_BONES][3]) {
	if (!PL(skel))
		return 0;

	uint64_t cfg = rr_u64(skel + 0x10);
	uint64_t arr = rr_u64(skel + 0x18);
	if (!PL(cfg) || !PL(arr) || !skel_config(cfg))
		return 0;

	int count = g_skelcfg.count;
	int stride = g_skelcfg.stride;
	int loff = g_skelcfg.loff;
	static float bd[128];
	int need = count * stride;
	if (need > static_cast<int>(sizeof(bd) / sizeof(bd[0])))
		return 0;

	if (!rr_read(arr + 0x20, bd, static_cast<size_t>(need) * 4))
		return 0;

	float q[4] = { 0, 0, 0, 1 };
	float p[3] = { 0, 0, 0 };
	float s = sinf(yaw);
	float c = cosf(yaw);
	for (int i = 0; i < count; i++) {
		const float* b = bd + static_cast<size_t>(i) * static_cast<size_t>(stride);
		float lx = b[loff + 0];
		float ly = b[loff + 1];
		float lz = b[loff + 2];
		float lw = b[loff + 3];
		float len = b[g_skelcfg.length];
		float qlen = lx * lx + ly * ly + lz * lz + lw * lw;
		if (!std::isfinite(qlen) || qlen < 0.25f || qlen > 2.25f || !std::isfinite(len) || len < 0 || len > 3.0f)
			return 0;

		float ax = q[0];
		float ay = q[1];
		float az = q[2];
		float aw = q[3];
		q[0] = aw * lx + ax * lw + ay * lz - az * ly;
		q[1] = aw * ly - ax * lz + ay * lw + az * lx;
		q[2] = aw * lz + ax * ly - ay * lx + az * lw;
		q[3] = aw * lw - ax * lx - ay * ly - az * lz;

		float vx = 0;
		float vy = 0;
		float vz = len;
		float cx = q[1] * vz - q[2] * vy;
		float cy = q[2] * vx - q[0] * vz;
		float cz = q[0] * vy - q[1] * vx;
		float dx = vx + 2 * (q[3] * cx + q[1] * cz - q[2] * cy);
		float dy = vy + 2 * (q[3] * cy + q[2] * cx - q[0] * cz);
		float dz = vz + 2 * (q[3] * cz + q[0] * cy - q[1] * cx);
		if (i > 0) {
			p[0] += dx;
			p[1] += dy;
			p[2] += dz;
		}

		float wx = p[0];
		float wy = p[2];
		float wz = p[1];
		out[i][0] = px + wx * c + wz * s;
		out[i][1] = py + wy;
		out[i][2] = pz - wx * s + wz * c;
		if (!std::isfinite(out[i][0]) || !std::isfinite(out[i][1]) || !std::isfinite(out[i][2]) ||
			fabsf(out[i][0] - px) > 4 || fabsf(out[i][1] - py) > 4 || fabsf(out[i][2] - pz) > 4)
			return 0;
	}

	return count;
}

static int mesh_point(const mesh_trs* trs, const int* parents, int count, int index, rr_v3* out) {
	if (index < 0 || index >= count)
		return 0;

	rr_v3 v{ trs[index].p[0], trs[index].p[1], trs[index].p[2] };
	int parent = parents[index];
	int steps = 0;
	while (parent >= 0 && parent < count && steps++ < 128) {
		const mesh_trs* m = &trs[parent];
		float x = v.x * m->s[0];
		float y = v.y * m->s[1];
		float z = v.z * m->s[2];
		float qx = m->q[0];
		float qy = m->q[1];
		float qz = m->q[2];
		float qw = m->q[3];
		float tx = 2 * (qy * z - qz * y);
		float ty = 2 * (qz * x - qx * z);
		float tz = 2 * (qx * y - qy * x);
		v.x = m->p[0] + x + qw * tx + (qy * tz - qz * ty);
		v.y = m->p[1] + y + qw * ty + (qz * tx - qx * tz);
		v.z = m->p[2] + z + qw * tz + (qx * ty - qy * tx);
		parent = parents[parent];
	}

	if (parent != -1 || !std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
		return 0;

	*out = v;
	return 1;
}

static int cham_world_matrix(int index, int count, const mesh_trs* trs, const int* parents, float world[][12], uint8_t* ready) {
	int path[128];
	int length = 0;
	int i = index;
	while (i >= 0 && i < count && !ready[i]) {
		if (length >= 128)
			return 0;

		for (int k = 0; k < length; ++k) {
			if (path[k] == i)
				return 0;
		}

		path[length++] = i;
		i = parents[i];
	}

	if (i != -1 && (i < 0 || i >= count))
		return 0;

	while (length) {
		int node = path[--length];
		int parent = parents[node];
		float local[12];
		if (!cham_local_matrix(&trs[node], local))
			return 0;

		if (parent < 0) {
			memcpy(world[node], local, sizeof(local));
		} else {
			if (!ready[parent])
				return 0;

			cham_matrix_multiply(world[parent], local, world[node]);
		}

		ready[node] = 1;
	}

	return 1;
}

static int build_cham_skin(const ent_cache* e, rr_player* p, const mesh_trs* trs, const int* parents, const uint64_t* slots, int first, int count) {
	if (!e->cham_ready)
		return 0;

	float world[2048][12];
	uint8_t ready[2048]{};
	for (int b = 0; b < RR_CHAM_BONES; ++b) {
		for (int k = 0; k < 3; ++k)
			p->bone[b][k] = NAN;

		for (int k = 0; k < 12; ++k)
			p->cham_skin[b][k] = NAN;

		int idx = e->cham_idx[b] - first;
		if (idx < 0 || idx >= count || !PL(e->cham_native[b]) || slots[idx] != e->cham_native[b] ||
			!cham_world_matrix(idx, count, trs, parents, world, ready)) {
			if (rr_cham_bones[b].required)
				return 0;

			continue;
		}

		float dx = world[idx][3] - p->pos.x;
		float dy = world[idx][7] - p->pos.y;
		float dz = world[idx][11] - p->pos.z;
		if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) || dx * dx + dy * dy + dz * dz > (p->inveh ? 36.0f : 9.0f)) {
			if (rr_cham_bones[b].required)
				return 0;

			continue;
		}

		float skin[12];
		cham_matrix_multiply(world[idx], rr_cham_bones[b].bind, skin);
		int valid = 1;
		for (int component = 0; component < 12; ++component) {
			if (!std::isfinite(skin[component]))
				valid = 0;
		}

		if (!valid) {
			if (rr_cham_bones[b].required)
				return 0;

			continue;
		}

		memcpy(p->cham_skin[b], skin, sizeof(skin));
		p->bone[b][0] = world[idx][3];
		p->bone[b][1] = world[idx][7];
		p->bone[b][2] = world[idx][11];
	}

	p->nbones = RR_CHAM_BONES;
	p->full_rig = 1;
	p->bone_group[0] = RR_RIG_M_HEAD_1_JNT;
	p->bone_group[1] = RR_RIG_M_NECK_JNT;
	p->bone_group[2] = RR_RIG_M_SPINE_3_JNT;
	p->bone_group[3] = RR_RIG_M_SPINE_1_JNT;
	p->cham_valid = 1;
	return 1;
}

static void reuse_cham_pose(const ent_cache* e, const motion_state* m, rr_player* p, rr_v3 origin, DWORD now) {
	if (!m->mesh_cham_valid || now - m->cham_time >= 100 ||
		(e->mesh_h && (m->mesh_h != e->mesh_h || m->mesh_head != e->mesh_native[0])) ||
		(e->cham_ready && m->cham_root != e->cham_native[0]))
		return;

	float dx = origin.x - m->cham_origin.x;
	float dy = origin.y - m->cham_origin.y;
	float dz = origin.z - m->cham_origin.z;
	if (dx * dx + dy * dy + dz * dz >= 0.25f)
		return;

	memcpy(p->cham_skin, m->cham_skin, sizeof(p->cham_skin));
	p->cham_sample_at = m->cham_time;
	p->cham_rig = m->cham_root;
	p->cham_valid = 1;
}

static int reuse_mesh_pose(const ent_cache* e, const motion_state* m, rr_player* p, rr_v3 origin, DWORD now) {
	if (!m->mesh_valid || m->mesh_nbones < 1 || m->mesh_nbones > RR_MAX_BONES ||
		now - m->mesh_time >= 100 || !PL(e->mesh_h) ||
		m->mesh_h != e->mesh_h || m->mesh_head != e->mesh_native[0] ||
		m->mesh_cham_ready != e->cham_ready || (e->cham_ready && m->cham_root != e->cham_native[0]))
		return 0;

	float dx = origin.x - m->mesh_origin.x;
	float dy = origin.y - m->mesh_origin.y;
	float dz = origin.z - m->mesh_origin.z;
	if (dx * dx + dy * dy + dz * dz >= 0.25f)
		return 0;

	memcpy(p->bone, m->mesh_bone, sizeof(m->mesh_bone));
	p->nbones = m->mesh_nbones;
	p->mesh_bones = 1;
	p->full_rig = m->mesh_full_rig;
	memcpy(p->bone_group, m->mesh_group, sizeof(p->bone_group));
	if (p->full_rig) {
		p->pos = m->mesh_feet;
		p->head = m->mesh_top;
	}

	return 1;
}

static float diag_quat_similarity(const float a[4], const float b[4]) {
	float dot = 0;
	float aa = 0;
	float bb = 0;
	for (int i = 0; i < 4; ++i) {
		dot += a[i] * b[i];
		aa += a[i] * a[i];
		bb += b[i] * b[i];
	}

	if (!std::isfinite(dot) || aa < 0.25f || bb < 0.25f)
		return 0;

	return fabsf(dot) / sqrtf(aa * bb);
}

static void diagnose_local_rotations(const ent_cache* e, motion_state* motion, const mesh_trs* trs, int first, int count, uint64_t matrices) {
	if (!g_pose_diag_enabled || !motion || !e->cham_ready)
		return;

	const int bone[3] = { RR_RIG_M_NECK_JNT, RR_RIG_L_ARM_1_JNT, RR_RIG_R_ARM_1_JNT };
	float q[3][4];
	mem_rd_req reads[3];
	mesh_trs again[3];
	for (int i = 0; i < 3; ++i) {
		int index = e->cham_idx[bone[i]] - first;
		if (index < 0 || index >= count)
			return;

		memcpy(q[i], trs[index].q, sizeof(q[i]));
		reads[i].addr = matrices + static_cast<uint64_t>(e->cham_idx[bone[i]]) * sizeof(mesh_trs);
		reads[i].size = sizeof(mesh_trs);
		reads[i].dst = &again[i];
	}

	++g_pose_diag.quat_samples;
	const float rest_arm[4] = { 0.0322450772f, -0.0249513127f, 0.499164045f, 0.865547776f };
	int both_rest = diag_quat_similarity(q[1], rest_arm) > 0.9990f && diag_quat_similarity(q[2], rest_arm) > 0.9990f;
	if (both_rest)
		++g_pose_diag.both_arms_rest;

	if (motion->diag_quat_count >= 2 &&
		diag_quat_similarity(motion->diag_quat[0][1], rest_arm) > 0.9990f &&
		diag_quat_similarity(motion->diag_quat[0][2], rest_arm) > 0.9990f &&
		!both_rest && diag_quat_similarity(q[1], motion->diag_quat[1][1]) > 0.9962f &&
		diag_quat_similarity(q[2], motion->diag_quat[1][2]) > 0.9962f)
		++g_pose_diag.rest_reversions;

	if (motion->diag_quat_count >= 2) {
		for (int i = 0; i < 3; ++i) {
			if (diag_quat_similarity(q[i], motion->diag_quat[0][i]) < 0.9763f &&
				diag_quat_similarity(q[i], motion->diag_quat[1][i]) > 0.9962f) {
				if (i == 0)
					++g_pose_diag.neck_reversals;
				else if (i == 1)
					++g_pose_diag.left_reversals;
				else
					++g_pose_diag.right_reversals;
			}
		}
	}

	for (int axis = 0; axis < 3; ++axis) {
		int available = motion->diag_rotation_count;
		for (int length = 1; length <= 6 && length < available; ++length) {
			if (diag_quat_similarity(q[axis], motion->diag_rotation_history[axis][length]) < 0.9962f)
				continue;

			int apart = 1;
			for (int j = 0; j < length; ++j) {
				if (diag_quat_similarity(q[axis], motion->diag_rotation_history[axis][j]) >= 0.9763f) {
					apart = 0;
					break;
				}
			}

			if (apart) {
				++g_pose_diag.rotation_run_return[length - 1];
				break;
			}
		}

		for (int j = 7; j > 0; --j)
			memcpy(motion->diag_rotation_history[axis][j], motion->diag_rotation_history[axis][j - 1], sizeof(q[axis]));

		memcpy(motion->diag_rotation_history[axis][0], q[axis], sizeof(q[axis]));
	}

	if (motion->diag_rotation_count < 8)
		++motion->diag_rotation_count;

	memcpy(motion->diag_quat[1], motion->diag_quat[0], sizeof(motion->diag_quat[0]));
	memcpy(motion->diag_quat[0], q, sizeof(q));
	if (motion->diag_quat_count < 2)
		++motion->diag_quat_count;

	if ((g_pose_diag.quat_samples & 7u) == 0 && rr_read_batch(reads, 3) == 3) {
		++g_pose_diag.pair_samples;
		for (int i = 0; i < 3; ++i) {
			if (diag_quat_similarity(q[i], again[i].q) < 0.9763f) {
				++g_pose_diag.pair_changes;
				break;
			}
		}
	}
}

static void filter_arm_branches(const ent_cache* e, motion_state* motion, mesh_trs* trs, int first, int count, DWORD now) {
	if (!motion || !e->cham_ready)
		return;

	int reset = !motion->mesh_valid || motion->mesh_h != e->mesh_h || motion->mesh_head != e->mesh_native[0] ||
		motion->cham_root != e->cham_native[0] || now - motion->mesh_time >= 100;
	const int chain_parents[4] = { -1, 0, 1, 2 };
	mesh_trs torso[4];
	float torso_q[4][4];
	int valid_torso = 1;
	for (int b = 0; b < 4; ++b) {
		int index = e->cham_idx[b] - first;
		if (index < 0 || index >= count) {
			valid_torso = 0;
			break;
		}

		torso[b] = trs[index];
		memcpy(torso_q[b], torso[b].q, sizeof(torso_q[b]));
	}

	rr_v3 torso_tip{};
	if (valid_torso && mesh_point(torso, chain_parents, 4, 3, &torso_tip)) {
		int hold = rr_pose_gate_hold(&motion->torso_gate, torso_q, 4, &torso_tip.x, now, reset);
		for (int b = 0; b < 4; ++b) {
			if (hold)
				trs[e->cham_idx[b] - first] = motion->torso_trs[b];
			else
				motion->torso_trs[b] = torso[b];
		}
	}

	int head_index = e->cham_idx[RR_RIG_M_HEAD_1_JNT] - first;
	if (head_index >= 0 && head_index < count) {
		float head_q[4][4]{};
		memcpy(head_q[0], trs[head_index].q, sizeof(head_q[0]));
		int hold = rr_pose_gate_hold(&motion->head_gate, head_q, 1, trs[head_index].p, now, reset);
		for (int b = RR_RIG_M_HEAD_1_JNT; b < RR_RIG_L_ARM_0_JNT; ++b) {
			int index = e->cham_idx[b] - first;
			int saved = b - RR_RIG_M_HEAD_1_JNT;
			if (index < 0 || index >= count)
				continue;

			if (hold)
				trs[index] = motion->head_trs[saved];
			else
				motion->head_trs[saved] = trs[index];
		}
	}

	const int starts[2] = { RR_RIG_L_ARM_0_JNT, RR_RIG_R_ARM_0_JNT };
	const int ends[2] = { RR_RIG_L_ARMTWIST_JNT, RR_RIG_R_ARMTWIST_JNT };
	for (int side = 0; side < 2; ++side) {
		float q[4][4];
		mesh_trs branch[4];
		int valid = 1;
		for (int j = 0; j < 4; ++j) {
			int index = e->cham_idx[starts[side] + j] - first;
			if (index < 0 || index >= count) {
				valid = 0;
				break;
			}

			memcpy(q[j], trs[index].q, sizeof(q[j]));
			branch[j] = trs[index];
		}

		if (!valid)
			continue;

		rr_v3 tip{};
		if (!mesh_point(branch, chain_parents, 4, 3, &tip))
			continue;

		int hold = rr_pose_gate_hold(&motion->arm_gate[side], q, 4, &tip.x, now, reset);
		for (int b = starts[side]; b <= ends[side]; ++b) {
			int index = e->cham_idx[b] - first;
			int saved = b - RR_RIG_L_ARM_0_JNT;
			if (index < 0 || index >= count)
				continue;

			if (hold)
				trs[index] = motion->arm_trs[saved];
			else
				motion->arm_trs[saved] = trs[index];
		}

		if (hold && g_pose_diag_enabled)
			++g_pose_diag.arm_branch_holds[side];
	}
}

static void stabilize_published(motion_state* m, rr_player* p, DWORD now) {
	if (!m || !p)
		return;

	if (m->pub_valid) {
		DWORD el = now - m->pub_time;
		if (el > 0 && el < 60) {
			float b = static_cast<float>(el) / (static_cast<float>(el) + 10.0f);
			float dx = p->pos.x - m->pub_pos.x;
			float dy = p->pos.y - m->pub_pos.y;
			float dz = p->pos.z - m->pub_pos.z;
			if (std::isfinite(dx) && std::isfinite(dy) && std::isfinite(dz) && dx * dx + dy * dy + dz * dz < 1.44f) {
				p->pos.x = m->pub_pos.x + dx * b;
				p->pos.y = m->pub_pos.y + dy * b;
				p->pos.z = m->pub_pos.z + dz * b;
			}

			float hx = p->head.x - m->pub_top.x;
			float hy = p->head.y - m->pub_top.y;
			float hz = p->head.z - m->pub_top.z;
			if (std::isfinite(hx) && std::isfinite(hy) && std::isfinite(hz) && hx * hx + hy * hy + hz * hz < 1.44f) {
				p->head.x = m->pub_top.x + hx * b;
				p->head.y = m->pub_top.y + hy * b;
				p->head.z = m->pub_top.z + hz * b;
			}
		}

		DWORD age = now - m->pub_time;
		if (age >= 16 && age <= 150) {
			float dx = p->pos.x - m->pub_pos.x;
			float dz = p->pos.z - m->pub_pos.z;
			if (std::isfinite(dx) && std::isfinite(dz) && dx * dx + dz * dz < 25.0f) {
				float inv = 1000.0f / static_cast<float>(age);
				float nvx = dx * inv;
				float nvz = dz * inv;
				if (sqrtf(nvx * nvx + nvz * nvz) < 16.0f) {
					if (m->vel_ok) {
						m->vel_x = m->vel_x * 0.6f + nvx * 0.4f;
						m->vel_z = m->vel_z * 0.6f + nvz * 0.4f;
					} else {
						m->vel_x = nvx;
						m->vel_z = nvz;
						m->vel_ok = 1;
					}
				}
			}
		}
	}

	m->pub_pos = p->pos;
	m->pub_top = p->head;
	m->pub_time = now;
	m->pub_valid = 1;
	if (m->vel_ok) {
		float speed = sqrtf(m->vel_x * m->vel_x + m->vel_z * m->vel_z);
		if (speed >= 0.2f && speed <= 16.0f) {
			p->vx = m->vel_x;
			p->vz = m->vel_z;
			p->vel_valid = 1;
			p->vel_age_ms = static_cast<unsigned>(now - m->pub_time);
		}
	}
}

static int build_mesh_bones(const ent_cache* e, rr_player* p, DWORD now) {
	static int mesh_batch_state = 0;
	if (!PL(e->mesh_h))
		return 0;

	int use_cache = (g_cfg.show_skeleton || g_cfg.cham_on || g_cfg.aa_on || g_cfg.sa_on) && !p->local;
	motion_state* motion = use_cache ? motion_slot(e->obj) : nullptr;
	rr_v3 origin = p->pos;
	if (motion && motion->mesh_valid && motion->mesh_h == e->mesh_h &&
		motion->mesh_head == e->mesh_native[0] && motion->mesh_cham_ready == e->cham_ready &&
		(!e->cham_ready || motion->cham_root == e->cham_native[0]) &&
		motion->mesh_nbones > 0 && motion->mesh_nbones <= RR_MAX_BONES &&
		!g_pose_clock_changed && now - motion->mesh_time < 4) {
		float dx = origin.x - motion->mesh_origin.x;
		float dy = origin.y - motion->mesh_origin.y;
		float dz = origin.z - motion->mesh_origin.z;
		if (dx * dx + dy * dy + dz * dz < 0.25f) {
			memcpy(p->bone, motion->mesh_bone, sizeof(motion->mesh_bone));
			p->nbones = motion->mesh_nbones;
			p->mesh_bones = 1;
			p->full_rig = motion->mesh_full_rig;
			memcpy(p->bone_group, motion->mesh_group, sizeof(p->bone_group));
			if (p->full_rig) {
				p->pos = motion->mesh_feet;
				p->head = motion->mesh_top;
			}

			reuse_cham_pose(e, motion, p, origin, now);
			stabilize_published(motion, p, now);
			return 1;
		}
	}

	if (motion && (motion->mesh_h != e->mesh_h || motion->mesh_head != e->mesh_native[0])) {
		motion->mesh_valid = 0;
		motion->mesh_cham_valid = 0;
		motion->diag_quat_count = 0;
		motion->diag_rotation_count = 0;
		motion->cham_hold_pending = 0;
	}

	if (motion && e->cham_ready && motion->cham_root != e->cham_native[0]) {
		motion->mesh_cham_valid = 0;
		motion->diag_quat_count = 0;
		motion->diag_rotation_count = 0;
		motion->cham_hold_pending = 0;
	}

	uint8_t header[0x28];
	if (!rr_read(e->mesh_h + 0x10, header, sizeof(header)))
		return 0;

	int count = 0;
	uint64_t matrices = 0;
	uint64_t parents = 0;
	uint64_t pointers = 0;
	memcpy(&count, header, 4);
	memcpy(&matrices, header + 8, 8);
	memcpy(&parents, header + 0x10, 8);
	memcpy(&pointers, header + 0x20, 8);
	if (count <= 0 || count > 2048 || !PL(matrices) || !PL(parents) || !PL(pointers))
		return 0;

	int first = e->mesh_span > 0 ? e->mesh_first : 0;
	if (e->mesh_span > 0) {
		if (first < 0 || first >= count || e->mesh_span > count - first)
			return 0;

		count = e->mesh_span;
	}

	mesh_trs trs[2048];
	int hierarchy[2048];
	uint64_t slots[2048];
	rr_v3 pt[5];
	mem_rd_req reads[] = {
		{ matrices + static_cast<uint64_t>(first) * sizeof(trs[0]), static_cast<uint32_t>(count * sizeof(trs[0])), trs },
		{ parents + static_cast<uint64_t>(first) * sizeof(hierarchy[0]), static_cast<uint32_t>(count * sizeof(hierarchy[0])), hierarchy },
		{ pointers + static_cast<uint64_t>(first) * sizeof(slots[0]), static_cast<uint32_t>(count * sizeof(slots[0])), slots },
	};
	int copied = -1;
	if (mesh_batch_state >= 0 && reads[0].size + reads[1].size + reads[2].size <= 0xF000) {
		copied = rr_read_batch(reads, static_cast<int>(_countof(reads)));
		if (copied >= 0 && copied != _countof(reads))
			return 0;

		if (copied >= 0)
			mesh_batch_state = 1;
		else if (!mesh_batch_state)
			mesh_batch_state = -1;
	}

	if (copied < 0) {
		for (size_t i = 0; i < _countof(reads); ++i) {
			if (!read_mesh_array(reads[i].addr, reads[i].dst, reads[i].size))
				return 0;
		}
	}

	for (int i = 0; i < count; ++i) {
		int parent = hierarchy[i];
		if (parent != -1)
			hierarchy[i] = parent >= first && parent < first + count ? parent - first : -2;
	}

	diagnose_local_rotations(e, motion, trs, first, count, matrices);
	filter_arm_branches(e, motion, trs, first, count, now);
	for (int i = 0; i < 5; ++i) {
		int index = e->mesh_idx[i] - first;
		if (index < 0 || index >= count || !PL(e->mesh_native[i]) || slots[index] != e->mesh_native[i])
			return 0;

		if (!mesh_point(trs, hierarchy, count, index, &pt[i]))
			return 0;

		if (p->inveh) {
			if (fabsf(pt[i].x - p->pos.x) > 2 || fabsf(pt[i].y - p->pos.y) > 3 || fabsf(pt[i].z - p->pos.z) > 2)
				return 0;
		} else if (fabsf(pt[i].x - p->pos.x) > 1.5f || fabsf(pt[i].y - p->pos.y) > 2.2f || fabsf(pt[i].z - p->pos.z) > 1.5f) {
			return 0;
		}
	}

	if (!p->inveh && fabsf(pt[4].y - p->pos.y) > 0.75f)
		return 0;

	rr_v3 chain[7] = { pt[4], pt[4], pt[3], pt[2], pt[1], pt[0], pt[0] };
	chain[1].y += p->crouch == 1 ? 0.48f : 0.88f;
	chain[6].y += 0.10f;
	for (int i = 0; i < 7; ++i) {
		p->bone[i][0] = chain[i].x;
		p->bone[i][1] = chain[i].y;
		p->bone[i][2] = chain[i].z;
	}

	p->nbones = 7;
	p->full_rig = 0;
	p->bone_group[0] = 5;
	p->bone_group[1] = 4;
	p->bone_group[2] = 3;
	p->bone_group[3] = 1;
	p->mesh_bones = 1;
	if (e->cham_ready && !build_cham_skin(e, p, trs, hierarchy, slots, first, count)) {
		if (motion && motion->mesh_cham_valid && motion->cham_root == e->cham_native[0] && now - motion->cham_time < 50) {
			memcpy(p->cham_skin, motion->cham_skin, sizeof(p->cham_skin));
			p->cham_valid = 1;
			p->cham_sample_at = motion->cham_time;
		} else {
			p->cham_valid = 0;
			p->nbones = 0;
			p->full_rig = 0;
			p->mesh_bones = 0;
			return 0;
		}
	}

	if (p->cham_valid) {
		if (motion && motion->mesh_cham_valid && motion->cham_root == e->cham_native[0]) {
			DWORD elapsed = now - motion->cham_time;
			if (elapsed > 0 && elapsed < 60) {
				float move = 0.0f;
				int counted = 0;
				for (int b = 0; b < RR_CHAM_BONES; ++b) {
					float dx = p->cham_skin[b][3] - motion->cham_skin[b][3];
					float dy = p->cham_skin[b][7] - motion->cham_skin[b][7];
					float dz = p->cham_skin[b][11] - motion->cham_skin[b][11];
					if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
						continue;

					move += dx * dx + dy * dy + dz * dz;
					++counted;
				}

				float blend = 1.0f;
				if (counted > 0 && move / static_cast<float>(counted) < 0.0025f)
					blend = static_cast<float>(elapsed) / (static_cast<float>(elapsed) + 4.0f);

				for (int b = 0; b < RR_CHAM_BONES; ++b) {
					for (int c = 0; c < 12; ++c) {
						float prev = motion->cham_skin[b][c];
						if (!std::isfinite(prev) || !std::isfinite(p->cham_skin[b][c]))
							continue;

						p->cham_skin[b][c] = prev + (p->cham_skin[b][c] - prev) * blend;
					}
				}
			}
		}

		p->cham_sample_at = now;
	}

	int top_bone = std::isfinite(p->bone[RR_RIG_M_HEAD_2_JNT][0]) ? RR_RIG_M_HEAD_2_JNT : RR_RIG_M_HEAD_1_JNT;
	rr_v3 top = p->full_rig ? rr_v3{ p->bone[top_bone][0], p->bone[top_bone][1], p->bone[top_bone][2] } : chain[6];
	float rise = top.y - pt[4].y;
	float tx = top.x - pt[4].x;
	float tz = top.z - pt[4].z;
	if (!std::isfinite(rise) || !std::isfinite(tx) || !std::isfinite(tz) || rise < 0.4f || rise > 2.3f || tx * tx + tz * tz > 2.25f) {
		if (motion) {
			motion->mesh_valid = 0;
			motion->mesh_cham_valid = 0;
		}

		p->cham_valid = 0;
		p->nbones = 0;
		p->full_rig = 0;
		p->mesh_bones = 0;
		return 0;
	}

	if (motion) {
		if (p->cham_valid) {
			float hx = origin.x - motion->cham_origin.x;
			float hy = origin.y - motion->cham_origin.y;
			float hz = origin.z - motion->cham_origin.z;
			if (hx * hx + hy * hy + hz * hz > 0.0225f)
				motion->cham_hold_pending = 0;

			if (g_pose_diag_enabled && !p->local) {
				if (p->inveh) {
					++g_pose_diag.seated_samples;
					if (hx * hx + hy * hy + hz * hz > 0.0225f)
						++g_pose_diag.seated_root_bypass;
				} else {
					++g_pose_diag.standing_samples;
				}
			}

			if (g_pose_diag_enabled && motion->mesh_cham_valid && motion->mesh_valid && motion->mesh_h == e->mesh_h &&
				motion->mesh_head == e->mesh_native[0] && motion->cham_root == e->cham_native[0] &&
				hx * hx + hy * hy + hz * hz <= 0.0225f && now - motion->cham_time < 100) {
				const int bones[3] = { RR_RIG_M_HEAD_1_JNT, RR_RIG_L_ARM_1_JNT, RR_RIG_R_ARM_1_JNT };
				int mask = 0;
				for (int b = 0; b < 3; ++b) {
					float sum = 0;
					for (int row = 0; row < 3; ++row) {
						for (int col = 0; col < 3; ++col) {
							int idx = row * 4 + col;
							float v = p->cham_skin[bones[b]][idx] - motion->cham_skin[bones[b]][idx];
							sum += v * v;
						}
					}

					if (sum > 0.16f)
						mask |= 1 << b;
				}

				++g_pose_diag.change_mask[mask];
			}

			if (motion->mesh_cham_valid && motion->mesh_valid && motion->mesh_h == e->mesh_h &&
				motion->mesh_head == e->mesh_native[0] && motion->cham_root == e->cham_native[0] &&
				hx * hx + hy * hy + hz * hz <= 0.0225f &&
				rr_cham_coherence_hold(motion->cham_skin, p->cham_skin, motion->cham_yaw, p->rot_yaw,
					now, now - motion->cham_time, &motion->cham_hold_since, &motion->cham_hold_pending)) {
				if (g_pose_diag_enabled) {
					++g_pose_diag.held_spikes;
					if (p->inveh)
						++g_pose_diag.seated_holds;
				}

				memcpy(p->cham_skin, motion->cham_skin, sizeof(p->cham_skin));
				p->cham_sample_at = motion->cham_time;
			}

			p->cham_sample_at = now;
			motion->cham_root = e->cham_native[0];
			motion->cham_time = now;
			motion->cham_origin = origin;
			motion->cham_yaw = p->rot_yaw;
			motion->mesh_cham_valid = 1;
			memcpy(motion->cham_skin, p->cham_skin, sizeof(motion->cham_skin));
		}

		motion->mesh_h = e->mesh_h;
		motion->mesh_head = e->mesh_native[0];
		motion->mesh_time = now;
		motion->mesh_origin = origin;
		motion->mesh_cham_ready = e->cham_ready;
		motion->mesh_nbones = p->nbones;
		motion->mesh_full_rig = p->full_rig;
		memcpy(motion->mesh_group, p->bone_group, sizeof(motion->mesh_group));
		motion->mesh_feet = pt[4];
		motion->mesh_top = top;
		memcpy(motion->mesh_bone, p->bone, sizeof(motion->mesh_bone));
		motion->mesh_valid = 1;
	}

	if (p->full_rig) {
		p->pos = pt[4];
		p->head = top;
	}

	stabilize_published(motion, p, now);
	return 1;
}

static int vehicle_cham_matrix(const mesh_trs* chain, int depth, float matrix[12]) {
	if (depth < 1 || depth > RR_VEHICLE_POSE_DEPTH)
		return 0;

	for (int i = depth - 1; i >= 0; --i) {
		mesh_trs trs = chain[i];
		float norm = 0.0f;
		for (int axis = 0; axis < 4; ++axis)
			norm += trs.q[axis] * trs.q[axis];

		if (!(norm >= 0.9f && norm <= 1.1f))
			return 0;

		float inverse_norm = 1.0f / sqrtf(norm);
		for (int axis = 0; axis < 4; ++axis)
			trs.q[axis] *= inverse_norm;

		float local[12];
		if (!cham_local_matrix(&trs, local))
			return 0;

		if (i == depth - 1) {
			memcpy(matrix, local, sizeof(local));
		} else {
			float combined[12];
			cham_matrix_multiply(matrix, local, combined);
			memcpy(matrix, combined, sizeof(combined));
		}
	}

	return fabsf(matrix[3]) <= 500000.0f && fabsf(matrix[7]) <= 500000.0f && fabsf(matrix[11]) <= 500000.0f;
}

struct veh_cham_pose {
	int valid;
	float matrix[12];
};

struct veh_cham_key {
	uint64_t world;
	uint64_t object;
	uint64_t links[RR_VEHICLE_POSE_DEPTH];
	int id;
	int depth;
	DWORD valid_at;
};

static void read_vehicle_pose_batch(mem_rd_req* requests, int count) {
	if (g_batch_state >= 0 && rr_read_batch(requests, count) >= 0) {
		g_batch_state = 1;
		return;
	}

	if (g_batch_state == 0)
		g_batch_state = -1;

	for (int i = 0; i < count; ++i) {
		mesh_trs* trs = static_cast<mesh_trs*>(requests[i].dst);
		if (!rr_read(requests[i].addr, trs, sizeof(*trs)))
			trs->q[3] = NAN;
	}
}

static const veh_cham_pose* sample_vehicle_poses(const veh_cache* vehicles, int count, unsigned generation, DWORD now) {
	static veh_cham_pose poses[RR_MAX_VEHICLES];
	static mesh_trs chains[RR_MAX_VEHICLES][RR_VEHICLE_POSE_DEPTH];
	static veh_cham_key keys[RR_MAX_VEHICLES];
	(void)generation;
	mem_rd_req requests[BATCH_MAX];
	int requested = 0;
	for (int i = 0; i < count; ++i) {
		for (int link = 0; link < vehicles[i].render_depth; ++link) {
			mesh_trs* trs = &chains[i][link];
			trs->q[3] = NAN;
			requests[requested].addr = vehicles[i].render_trs[link];
			requests[requested].size = sizeof(*trs);
			requests[requested].dst = trs;
			++requested;
			if (requested == BATCH_MAX) {
				read_vehicle_pose_batch(requests, requested);
				requested = 0;
			}
		}
	}

	if (requested)
		read_vehicle_pose_batch(requests, requested);

	for (int i = 0; i < count; ++i) {
		const veh_cache* vehicle = &vehicles[i];
		veh_cham_key* key = &keys[i];
		int same_pose = key->world == g_world && key->object == vehicle->obj && key->id == vehicle->id &&
			key->depth == vehicle->render_depth && vehicle->render_depth > 0 &&
			memcmp(key->links, vehicle->render_trs, vehicle->render_depth * sizeof(key->links[0])) == 0;
		float matrix[12];
		if (vehicle_cham_matrix(chains[i], vehicle->render_depth, matrix)) {
			memcpy(poses[i].matrix, matrix, sizeof(matrix));
			poses[i].valid = 1;
			key->world = g_world;
			key->object = vehicle->obj;
			key->id = vehicle->id;
			key->depth = vehicle->render_depth;
			memcpy(key->links, vehicle->render_trs, key->depth * sizeof(key->links[0]));
			key->valid_at = now;
		} else if (!same_pose || now - key->valid_at > 80) {
			poses[i].valid = 0;
		}
	}

	return poses;
}

struct seat_filter_state {
	uint64_t addr;
	int vehicle_id;
	rr_v3 local;
	DWORD at;
};

static seat_filter_state g_seats[RR_MAX_PLAYERS];

static seat_filter_state* seat_filter(uint64_t addr, int vehicle_id, DWORD now) {
	seat_filter_state* oldest = &g_seats[0];
	for (int i = 0; i < RR_MAX_PLAYERS; ++i) {
		if (g_seats[i].addr == addr && g_seats[i].at) {
			if (g_seats[i].vehicle_id != vehicle_id || (now - g_seats[i].at) > 1000)
				g_seats[i].at = 0;
			else
				return &g_seats[i];
		}

		if (g_seats[i].at < oldest->at)
			oldest = &g_seats[i];
	}

	memset(oldest, 0, sizeof(*oldest));
	oldest->addr = addr;
	oldest->vehicle_id = vehicle_id;
	return oldest;
}

static void seat_to_rendered_vehicle(rr_player* out, int written, const veh_cache* vehicles, int count, const veh_cham_pose* poses) {
	DWORD now = GetTickCount();
	if (!out || !vehicles || !poses)
		return;

	for (int v = 0; v < count; ++v) {
		rr_v3 render{};
		rr_v3 model{};
		rr_v3 axis[3]{};
		if (!poses[v].valid)
			continue;

		const float* m = poses[v].matrix;
		render.x = m[3];
		render.y = m[7];
		render.z = m[11];
		if (!rr_read(vehicles[v].tr + 0x38, &model, sizeof(model)) ||
			!std::isfinite(model.x) || !std::isfinite(model.y) || !std::isfinite(model.z) ||
			fabsf(model.x) > 500000.0f || fabsf(model.y) > 500000.0f || fabsf(model.z) > 500000.0f)
			continue;

		float vx = render.x - model.x;
		float vy = render.y - model.y;
		float vz = render.z - model.z;
		float gap = vx * vx + vy * vy + vz * vz;
		if (!std::isfinite(gap) || gap > 64.0f)
			continue;

		int ok = 1;
		for (int k = 0; k < 3; ++k) {
			axis[k].x = m[k];
			axis[k].y = m[4 + k];
			axis[k].z = m[8 + k];
			float len = sqrtf(axis[k].x * axis[k].x + axis[k].y * axis[k].y + axis[k].z * axis[k].z);
			if (!(len > 0.5f && len < 2.0f)) {
				ok = 0;
				break;
			}

			axis[k].x /= len;
			axis[k].y /= len;
			axis[k].z /= len;
		}

		if (!ok)
			continue;

		for (int i = 0; i < written; ++i) {
			rr_player* p = &out[i];
			if (!p->inveh || p->is_vehicle || p->is_loot || p->pos_rendered || p->vehicle_id != vehicles[v].id || p->hidden_in_object)
				continue;

			float ox = p->model_pos.x - model.x;
			float oy = p->model_pos.y - model.y;
			float oz = p->model_pos.z - model.z;
			float od = ox * ox + oy * oy + oz * oz;
			if (!std::isfinite(od) || od > 64.0f)
				continue;

			rr_v3 shifted = p->mesh_bones ? p->pos : rr_v3{ p->model_pos.x + vx, p->model_pos.y + vy, p->model_pos.z + vz };
			rr_v3 rel{ shifted.x - render.x, shifted.y - render.y, shifted.z - render.z };
			rr_v3 local{
				rel.x * axis[0].x + rel.y * axis[0].y + rel.z * axis[0].z,
				rel.x * axis[1].x + rel.y * axis[1].y + rel.z * axis[1].z,
				rel.x * axis[2].x + rel.y * axis[2].y + rel.z * axis[2].z
			};
			seat_filter_state* f = seat_filter(p->addr, p->vehicle_id, now);
			if (!f->at) {
				f->local = local;
			} else {
				float dt = static_cast<float>(now - f->at) / 1000.0f;
				float jx = local.x - f->local.x;
				float jy = local.y - f->local.y;
				float jz = local.z - f->local.z;
				if (dt < 0.0f)
					dt = 0.0f;

				if (dt > 0.5f)
					dt = 0.5f;

				float kk = 1.0f - expf(-dt / 0.8f);
				if (jx * jx + jy * jy + jz * jz > 2.25f) {
					f->local = local;
				} else {
					f->local.x += jx * kk;
					f->local.y += jy * kk;
					f->local.z += jz * kk;
				}
			}

			f->at = now;
			rr_v3 target{
				render.x + axis[0].x * f->local.x + axis[1].x * f->local.y + axis[2].x * f->local.z,
				render.y + axis[0].y * f->local.x + axis[1].y * f->local.y + axis[2].y * f->local.z,
				render.z + axis[0].z * f->local.x + axis[1].z * f->local.y + axis[2].z * f->local.z
			};
			float dx = target.x - p->pos.x;
			float dy = target.y - p->pos.y;
			float dz = target.z - p->pos.z;
			if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) || dx * dx + dy * dy + dz * dz > 64.0f)
				continue;

			p->pos.x += dx;
			p->pos.y += dy;
			p->pos.z += dz;
			p->head.x += dx;
			p->head.y += dy;
			p->head.z += dz;
			for (int b = 0; b < p->nbones && b < RR_MAX_BONES; ++b) {
				if (!std::isfinite(p->bone[b][0]))
					continue;

				p->bone[b][0] += dx;
				p->bone[b][1] += dy;
				p->bone[b][2] += dz;
			}

			if (p->cham_valid) {
				for (int b = 0; b < RR_CHAM_BONES; ++b) {
					p->cham_skin[b][3] += dx;
					p->cham_skin[b][7] += dy;
					p->cham_skin[b][11] += dz;
				}
			}
		}
	}
}

struct rider_memory {
	int32_t id;
	int vehicle_id;
	unsigned relationships;
	DWORD seen;
	long long public_id;
	char name[RR_NAME_MAX];
	char role[20];
	char veh[20];
	char clan_tag[12];
};

static rider_memory g_riders[RR_MAX_RIDERS];

static int remember_vehicle_riders(rr_player* out, int written, int max, const veh_cache* vehicles, int nv, const veh_cham_pose* poses, DWORD now) {
	int remembered = 0;
	if (!now)
		now = 1;

	for (int i = 0; i < written; ++i) {
		const rr_player* p = &out[i];
		rider_memory* r = nullptr;
		if (!p->valid || p->is_vehicle || p->is_loot || p->local || p->vehicle_proxy)
			continue;

		for (int j = 0; j < RR_MAX_RIDERS; ++j) {
			if (g_riders[j].seen && g_riders[j].id == p->id) {
				r = &g_riders[j];
				break;
			}
		}

		if (!p->inveh || p->vehicle_id < 0 || p->dead || !p->name[0]) {
			if (r)
				r->seen = 0;

			continue;
		}

		if (!r) {
			r = &g_riders[0];
			for (int j = 0; j < RR_MAX_RIDERS; ++j) {
				if (!g_riders[j].seen) {
					r = &g_riders[j];
					break;
				}

				if ((now - g_riders[j].seen) > (now - r->seen))
					r = &g_riders[j];
			}
		}

		r->id = p->id;
		r->vehicle_id = p->vehicle_id;
		r->relationships = p->relationships;
		r->public_id = p->public_id;
		snprintf(r->name, sizeof(r->name), "%s", p->name);
		snprintf(r->role, sizeof(r->role), "%s", p->role);
		snprintf(r->veh, sizeof(r->veh), "%s", p->veh);
		snprintf(r->clan_tag, sizeof(r->clan_tag), "%s", p->clan_tag);
		r->seen = now;
	}

	for (int j = 0; j < RR_MAX_RIDERS; ++j) {
		rider_memory* r = &g_riders[j];
		const veh_cache* v = nullptr;
		rr_v3 pos{};
		int present = 0;
		if (!r->seen)
			continue;

		if ((now - r->seen) > RR_RIDER_MEMORY_MS) {
			r->seen = 0;
			continue;
		}

		for (int i = 0; i < written && !present; ++i)
			present = out[i].valid && !out[i].is_vehicle && !out[i].is_loot && !out[i].vehicle_proxy && out[i].id == r->id;

		++remembered;
		if (present)
			continue;

		int vi = 0;
		for (; vi < nv; ++vi) {
			if (vehicles[vi].id == r->vehicle_id) {
				v = &vehicles[vi];
				break;
			}
		}

		if (!v)
			continue;

		if (v->occupants_known && v->occupants == 0) {
			r->seen = 0;
			--remembered;
			continue;
		}

		if (poses && poses[vi].valid) {
			pos.x = poses[vi].matrix[3];
			pos.y = poses[vi].matrix[7];
			pos.z = poses[vi].matrix[11];
		} else if (!rr_read(v->tr + 0x38, &pos, sizeof(pos))) {
			continue;
		}

		if (!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
			fabsf(pos.x) > 500000.0f || fabsf(pos.y) > 500000.0f || fabsf(pos.z) > 500000.0f)
			continue;

		if (written >= max)
			break;

		rr_player* p = &out[written++];
		memset(p, 0, sizeof(*p));
		p->valid = 1;
		p->vehicle_proxy = 1;
		p->id = r->id;
		p->inveh = 1;
		p->vehicle_id = r->vehicle_id;
		p->relationships = r->relationships;
		p->public_id = r->public_id;
		p->health = -1;
		p->pos = p->model_pos = pos;
		p->head = pos;
		p->head.y += 1.45f;
		snprintf(p->name, sizeof(p->name), "%s", r->name);
		snprintf(p->role, sizeof(p->role), "%s", r->role);
		snprintf(p->veh, sizeof(p->veh), "%s", r->veh);
		snprintf(p->clan_tag, sizeof(p->clan_tag), "%s", r->clan_tag);
	}

	InterlockedExchange(&g_rider_count, remembered);
	return written;
}

struct ex_slot {
	uint64_t key;
	rr_v3 raw;
	rr_v3 vel;
	DWORD changed;
};

static ex_slot g_ex[RR_MAX_PLAYERS];

struct hide_guess {
	int used;
	int id;
	int near_object;
	int seen;
	int object_id;
	int voice_candidate;
	uint64_t identity;
	DWORD last_seen;
	DWORD last_near_check;
	DWORD last_near;
	rr_v3 object_pos;
	rr_v3 object_anchor;
	unsigned relationships;
	char name[RR_NAME_MAX];
	char role[20];
	char weapon[20];
};

static hide_guess g_hide_guesses[RR_MAX_PLAYERS];
static uint64_t g_guess_world = 0;

static int update_hide_guesses(rr_player* out, int count, int max, uint64_t world, const rr_hide_object* objects, int nobjects, DWORD now) {
	if (!world || g_guess_world != world) {
		memset(g_hide_guesses, 0, sizeof(g_hide_guesses));
		g_guess_world = world;
	}

	if (!world)
		return count;

	int have_local = 0;
	for (int i = 0; i < count; ++i) {
		if (out[i].valid && out[i].local == RR_LOCAL_CONFIRMED)
			have_local = 1;
	}

	if (!have_local)
		return count;

	for (int j = 0; j < RR_MAX_PLAYERS; ++j)
		g_hide_guesses[j].seen = 0;

	for (int i = 0; i < count; ++i) {
		rr_player* p = &out[i];
		if (!p->valid || p->local || p->is_loot || p->is_vehicle || p->id <= 0)
			continue;

		hide_guess* slot = nullptr;
		hide_guess* free_slot = nullptr;
		for (int j = 0; j < RR_MAX_PLAYERS; ++j) {
			hide_guess* g = &g_hide_guesses[j];
			if (g->used && g->id == p->id) {
				slot = g;
				break;
			}

			if (!free_slot && (!g->used || now - g->last_seen > 60000))
				free_slot = g;
		}

		if (!slot) {
			if (!free_slot)
				continue;

			slot = free_slot;
			memset(slot, 0, sizeof(*slot));
			slot->used = 1;
			slot->id = p->id;
		}

		slot->seen = 1;
		slot->last_seen = now;
		slot->relationships = p->relationships;
		snprintf(slot->name, sizeof(slot->name), "%s", p->name);
		snprintf(slot->role, sizeof(slot->role), "%s", p->role);
		snprintf(slot->weapon, sizeof(slot->weapon), "%s", p->weapon);
		if (p->hidden_in_object || p->inveh) {
			slot->near_object = 0;
			continue;
		}

		if (!slot->last_near_check || now - slot->last_near_check >= 200) {
			slot->last_near_check = now;
			slot->near_object = 0;
			float closest = 4.0f;
			for (int j = 0; j < nobjects; ++j) {
				rr_v3 interaction = objects[j].has_interaction ? objects[j].anchor : objects[j].pos;
				float dx = p->pos.x - interaction.x;
				float dz = p->pos.z - interaction.z;
				float dy = fabsf(p->pos.y - objects[j].pos.y);
				float d2 = dx * dx + dz * dz;
				if (dy <= 2.5f && d2 <= closest) {
					closest = d2;
					slot->near_object = 1;
					slot->object_pos = objects[j].pos;
					slot->object_id = objects[j].id;
					slot->object_anchor = objects[j].anchor;
				}
			}

			if (slot->near_object)
				slot->last_near = now;
		}
	}

	for (int j = 0; j < RR_MAX_PLAYERS; ++j) {
		hide_guess* g = &g_hide_guesses[j];
		if (!g->used || g->seen)
			continue;

		DWORD age = now - g->last_seen;
		if (age > 60000) {
			memset(g, 0, sizeof(*g));
			continue;
		}

		if (age < 700 || !g->near_object || g->last_seen - g->last_near > 1000 || count >= max)
			continue;

		int still_present = 0;
		for (int o = 0; o < nobjects; ++o) {
			if (objects[o].id == g->object_id) {
				still_present = 1;
				break;
			}
		}

		if (!still_present)
			continue;

		rr_player* p = &out[count++];
		memset(p, 0, sizeof(*p));
		p->health = -1;
		p->valid = 1;
		p->id = g->id;
		p->relationships = g->relationships;
		p->hidden_in_object = 2;
		p->pos = g->object_pos;
		p->head = g->object_anchor;
		snprintf(p->name, sizeof(p->name), "%s", g->name);
		snprintf(p->role, sizeof(p->role), "%s", g->role);
		snprintf(p->weapon, sizeof(p->weapon), "%s", g->weapon);
	}

	return count;
}

static int apply_hide_signals(rr_player* out, int count, int max, uint64_t world, const rr_hide_slot* slots, int nslots, int slots_known, const rr_hide_object* objects, int nobjects) {
	if (g_guess_world != world) {
		memset(g_hide_guesses, 0, sizeof(g_hide_guesses));
		g_guess_world = world;
	}

	if (!slots_known)
		return count;

	int local_id = -1;
	for (int i = 0; i < count; ++i) {
		if (out[i].valid && out[i].local == RR_LOCAL_CONFIRMED)
			local_id = out[i].id;
	}

	for (int j = 0; j < RR_MAX_PLAYERS; ++j) {
		hide_guess* g = &g_hide_guesses[j];
		if (!g->used)
			continue;

		const rr_hide_slot* slot = nullptr;
		for (int s = 0; s < nslots; ++s) {
			if (slots[s].id == g->id) {
				slot = &slots[s];
				break;
			}
		}

		if (!slot || (g->identity && slot->identity && g->identity != slot->identity)) {
			memset(g, 0, sizeof(*g));
			continue;
		}

		if (slot->identity)
			g->identity = slot->identity;

		if (g->voice_candidate && slot->voice_known && slot->voice_hide_id == -1) {
			g->near_object = 0;
			g->voice_candidate = 0;
		}
	}

	if (local_id < 0)
		return count;

	for (int s = 0; s < nslots; ++s) {
		const rr_hide_slot* slot = &slots[s];
		if (slot->id == local_id || !slot->voice_known || slot->voice_hide_id < 0)
			continue;

		const rr_hide_object* object = nullptr;
		for (int o = 0; o < nobjects; ++o) {
			if (objects[o].id == slot->voice_hide_id) {
				object = &objects[o];
				break;
			}
		}

		if (!object)
			continue;

		int confirmed = object->occupant_known && object->occupant == slot->id;
		if (object->occupant_known && object->occupant >= 0 && !confirmed)
			continue;

		rr_player* p = nullptr;
		for (int i = 0; i < count; ++i) {
			if (out[i].valid && !out[i].is_vehicle && !out[i].is_loot && out[i].id == slot->id) {
				p = &out[i];
				break;
			}
		}

		hide_guess* history = nullptr;
		for (int j = 0; j < RR_MAX_PLAYERS; ++j) {
			if (g_hide_guesses[j].used && g_hide_guesses[j].id == slot->id) {
				history = &g_hide_guesses[j];
				break;
			}
		}

		if (p && (p->hidden_in_object == 1 || !confirmed)) {
			if (p->hidden_in_object == 2 && history) {
				history->voice_candidate = 1;
				history->identity = slot->identity;
			}

			continue;
		}

		if (!p) {
			if (count >= max)
				continue;

			p = &out[count++];
			memset(p, 0, sizeof(*p));
			p->id = slot->id;
			p->health = -1;
			p->crouch = -1;
			if (history) {
				p->relationships = history->relationships;
				snprintf(p->role, sizeof(p->role), "%s", history->role);
				snprintf(p->weapon, sizeof(p->weapon), "%s", history->weapon);
			}

			snprintf(p->name, sizeof(p->name), "%s", slot->name);
		}

		p->valid = 1;
		p->hidden_in_object = confirmed ? 1 : 2;
		p->pos = object->pos;
		p->head = object->anchor;
		p->cham_valid = 0;
		p->nbones = 0;
		p->mesh_bones = 0;
		p->full_rig = 0;
		if (history) {
			history->voice_candidate = 1;
			history->identity = slot->identity;
		}
	}

	return count;
}

struct snap_batch {
	mem_rd_req req[BATCH_MAX];
	int count;
	int batches;
};

static void snap_batch_flush(snap_batch* b) {
	int r = -1;
	if (b->count <= 0)
		return;

	if (g_batch_state >= 0)
		r = rr_read_batch(b->req, b->count);

	if (r < 0) {
		for (int i = 0; i < b->count; ++i)
			rr_read(b->req[i].addr, b->req[i].dst, b->req[i].size);
	}

	++b->batches;
	b->count = 0;
}

static void snap_batch_add(snap_batch* b, uint64_t addr, void* dst, uint32_t size) {
	memset(dst, 0xFF, size);
	if (b->count == BATCH_MAX)
		snap_batch_flush(b);

	b->req[b->count].addr = addr;
	b->req[b->count].size = size;
	b->req[b->count].dst = dst;
	++b->count;
}

static int snap_read_ok(const void* dst, size_t size) {
	const uint8_t* p = static_cast<const uint8_t*>(dst);
	for (size_t i = 0; i < size; ++i) {
		if (p[i] != 0xFF)
			return 1;
	}

	return 0;
}

struct root_read {
	uint8_t header[0x28];
	mesh_trs trs[RR_ROOT_CHAIN_MAX];
	int32_t par[RR_ROOT_CHAIN_MAX];
	uint64_t slot;
};

static int root_chain_point(const mesh_trs* trs, int len, rr_v3* out) {
	rr_v3 v{ trs[0].p[0], trs[0].p[1], trs[0].p[2] };
	for (int k = 1; k < len; ++k) {
		const mesh_trs* m = &trs[k];
		float x = v.x * m->s[0];
		float y = v.y * m->s[1];
		float z = v.z * m->s[2];
		float qx = m->q[0];
		float qy = m->q[1];
		float qz = m->q[2];
		float qw = m->q[3];
		float norm = qx * qx + qy * qy + qz * qz + qw * qw;
		if (!std::isfinite(norm) || norm < 0.9f || norm > 1.1f)
			return 0;

		float tx = 2 * (qy * z - qz * y);
		float ty = 2 * (qz * x - qx * z);
		float tz = 2 * (qx * y - qy * x);
		v.x = m->p[0] + x + qw * tx + (qy * tz - qz * ty);
		v.y = m->p[1] + y + qw * ty + (qz * tx - qx * tz);
		v.z = m->p[2] + z + qw * tz + (qx * ty - qy * tx);
	}

	if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z) ||
		fabsf(v.x) > 500000.0f || fabsf(v.y) > 500000.0f || fabsf(v.z) > 500000.0f)
		return 0;

	*out = v;
	return 1;
}

static void snapshot_root_points(const ent_cache* snap, int n, rr_v3* pos, uint8_t* ok) {
	static root_read reads[RR_MAX_PLAYERS];
	snap_batch b{};
	for (int i = 0; i < n; ++i) {
		const ent_cache* e = &snap[i];
		root_read* r = &reads[i];
		ok[i] = 0;
		if (!PL(e->root_h) || e->root_chain_len <= 0 || e->root_chain_len > RR_ROOT_CHAIN_MAX)
			continue;

		snap_batch_add(&b, e->root_h + 0x10, r->header, sizeof(r->header));
		snap_batch_add(&b, e->root_ptr_addr + static_cast<uint64_t>(e->root_idx) * 8, &r->slot, sizeof(r->slot));
		for (int k = 0; k < e->root_chain_len; ++k) {
			snap_batch_add(&b, e->root_trs_addr + static_cast<uint64_t>(e->root_chain[k]) * sizeof(mesh_trs), &r->trs[k], sizeof(mesh_trs));
			snap_batch_add(&b, e->root_par_addr + static_cast<uint64_t>(e->root_chain[k]) * 4, &r->par[k], 4);
		}
	}

	snap_batch_flush(&b);
	for (int i = 0; i < n; ++i) {
		const ent_cache* e = &snap[i];
		root_read* r = &reads[i];
		int count = 0;
		int valid = 1;
		uint64_t matrices = 0;
		uint64_t parents_addr = 0;
		uint64_t pointers = 0;
		if (!PL(e->root_h) || e->root_chain_len <= 0 || e->root_chain_len > RR_ROOT_CHAIN_MAX)
			continue;

		if (!snap_read_ok(r->header, sizeof(r->header)) || !snap_read_ok(&r->slot, sizeof(r->slot)))
			continue;

		memcpy(&count, r->header, 4);
		memcpy(&matrices, r->header + 8, 8);
		memcpy(&parents_addr, r->header + 0x10, 8);
		memcpy(&pointers, r->header + 0x20, 8);
		if (count <= e->root_idx || count > 2048 || matrices != e->root_trs_addr ||
			parents_addr != e->root_par_addr || pointers != e->root_ptr_addr || r->slot != e->root_native)
			continue;

		for (int k = 0; k < e->root_chain_len && valid; ++k) {
			int expected = k + 1 < e->root_chain_len ? e->root_chain[k + 1] : -1;
			if (r->par[k] != expected || !snap_read_ok(&r->trs[k], sizeof(r->trs[k])))
				valid = 0;
		}

		if (valid)
			ok[i] = root_chain_point(r->trs, e->root_chain_len, &pos[i]) ? 1 : 0;
	}
}

static int snapshot_prefetch(const ent_cache* snap, int n, int want_health, float (*tr)[6], uint8_t* tr_ok, int32_t* hp, int32_t* max_hp) {
	snap_batch b{};
	for (int i = 0; i < n; ++i) {
		tr_ok[i] = 0;
		hp[i] = -1;
		max_hp[i] = -1;
		if (PL(snap[i].tr))
			snap_batch_add(&b, snap[i].tr + RR_OFF_CTM_X, tr[i], TR_READ_LEN);
		else
			memset(tr[i], 0xFF, TR_READ_LEN);

		if (want_health && PL(snap[i].health_addr))
			snap_batch_add(&b, snap[i].health_addr, &hp[i], sizeof(int32_t));

		if (want_health && PL(snap[i].max_health_addr))
			snap_batch_add(&b, snap[i].max_health_addr, &max_hp[i], sizeof(int32_t));
	}

	snap_batch_flush(&b);
	for (int i = 0; i < n; ++i)
		tr_ok[i] = PL(snap[i].tr) && snap_read_ok(tr[i], TR_READ_LEN);

	return b.batches;
}

static int read_camera_from_local(rr_camera* cam) {
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	int count = g_ncache;
	static ent_cache loc[RR_MAX_PLAYERS];
	memcpy(loc, g_cache, sizeof(ent_cache) * static_cast<size_t>(count));
	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	for (int i = 0; i < count; i++) {
		if (!loc[i].local)
			continue;

		float pos[3]{};
		float look[3]{};
		if (!rr_read(loc[i].tr + RR_OFF_CTM_X, pos, sizeof(pos)))
			return 0;

		uint64_t lm = rr_u64(loc[i].obj + RR_OFF_LOOK_MODEL);
		if (!PL(lm) || !rr_read(lm + 0x10, look, sizeof(look)))
			return 0;

		float len = sqrtf(look[0] * look[0] + look[1] * look[1] + look[2] * look[2]);
		if (len < 0.5f)
			return 0;

		look[0] /= len;
		look[1] /= len;
		look[2] /= len;
		cam->pos.x = pos[0];
		cam->pos.y = pos[1] + 1.60f;
		cam->pos.z = pos[2];
		cam->fwd.x = look[0];
		cam->fwd.y = look[1];
		cam->fwd.z = look[2];
		cam->rot.w = 1.0f;
		cam->fov = g_fov;
		cam->valid = 1;
		return 1;
	}

	return 0;
}

static int read_camera(rr_camera* cam) {
	memset(cam, 0, sizeof(*cam));
	if (camera_near_local(g_cam_obj) == 1 || (rr_camera_far_held() && camera_validate(g_cam_obj))) {
		uint8_t buf[0x78];
		if (rr_read(g_cam_obj, buf, sizeof(buf))) {
			memcpy(&cam->pos, buf + RR_OFF_CAM_POS, sizeof(rr_v3));
			memcpy(&cam->rot, buf + RR_OFF_CAM_ROT, sizeof(rr_q4));
			memcpy(&cam->fwd, buf + RR_OFF_CAM_FWD, sizeof(rr_v3));
			memcpy(&cam->right, buf + RR_OFF_CAM_RIGHT, sizeof(rr_v3));
			memcpy(&cam->up, buf + RR_OFF_CAM_UP, sizeof(rr_v3));
			cam->fov = g_fov;
			uint64_t aim = g_aim_updater;
			if (PL(aim) && PL(g_battle) && rr_u64(g_battle + RR_OFF_BATTLE_WORLD) == g_world &&
				rr_u64(aim + RR_OFF_AIM_BATTLE) == g_battle && class_named(rr_u64(aim), "BattleAimTargetUpdater")) {
				uint64_t brain = rr_u64(aim + RR_OFF_AIM_BRAIN);
				float fov = 0;
				rr_v3 raw{};
				if (PL(brain) && class_named(rr_u64(brain), "CinemachineBrain") &&
					rr_read(brain + RR_OFF_BRAIN_STATE, &fov, sizeof(fov)) &&
					rr_read(brain + RR_OFF_BRAIN_RAW_POS, &raw, sizeof(raw)) &&
					std::isfinite(fov) && fov > 10.0f && fov < 170.0f &&
					std::isfinite(raw.x) && std::isfinite(raw.y) && std::isfinite(raw.z)) {
					float dx = raw.x - cam->pos.x;
					float dy = raw.y - cam->pos.y;
					float dz = raw.z - cam->pos.z;
					if (dx * dx + dy * dy + dz * dz < 25.0f)
						cam->fov = fov;
				}
			}

			cam->valid = 1;
			cam->model_source = g_cam_obj;
			return 1;
		}
	}

	return read_camera_from_local(cam);
}

int game_refresh_render_camera(rr_camera* cam) {
	uint64_t model = g_cam_obj;
	uint64_t world = g_world;
	uint8_t buf[0x78];
	if (!cam || !cam->valid || cam->model_source != model || !PL(model) || !PL(world) || !rr_read(model, buf, sizeof(buf)))
		return 0;

	rr_camera next = *cam;
	memcpy(&next.pos, buf + RR_OFF_CAM_POS, sizeof(rr_v3));
	memcpy(&next.rot, buf + RR_OFF_CAM_ROT, sizeof(rr_q4));
	memcpy(&next.fwd, buf + RR_OFF_CAM_FWD, sizeof(rr_v3));
	memcpy(&next.right, buf + RR_OFF_CAM_RIGHT, sizeof(rr_v3));
	memcpy(&next.up, buf + RR_OFF_CAM_UP, sizeof(rr_v3));
	float fl = next.fwd.x * next.fwd.x + next.fwd.y * next.fwd.y + next.fwd.z * next.fwd.z;
	float rl = next.right.x * next.right.x + next.right.y * next.right.y + next.right.z * next.right.z;
	float ul = next.up.x * next.up.x + next.up.y * next.up.y + next.up.z * next.up.z;
	float fr = next.fwd.x * next.right.x + next.fwd.y * next.right.y + next.fwd.z * next.right.z;
	float fu = next.fwd.x * next.up.x + next.fwd.y * next.up.y + next.fwd.z * next.up.z;
	float ru = next.right.x * next.up.x + next.right.y * next.up.y + next.right.z * next.up.z;
	float dx = next.pos.x - cam->pos.x;
	float dy = next.pos.y - cam->pos.y;
	float dz = next.pos.z - cam->pos.z;
	if (!std::isfinite(next.pos.x) || !std::isfinite(next.pos.y) || !std::isfinite(next.pos.z) ||
		!std::isfinite(fl) || !std::isfinite(rl) || !std::isfinite(ul) ||
		fl < 0.81f || fl > 1.21f || rl < 0.81f || rl > 1.21f || ul < 0.81f || ul > 1.21f ||
		fabsf(fr) > 0.05f || fabsf(fu) > 0.05f || fabsf(ru) > 0.05f ||
		dx * dx + dy * dy + dz * dz > (rr_camera_far_held() ? 400.0f * 400.0f : 100.0f) ||
		model != g_cam_obj || world != g_world)
		return 0;

	*cam = next;
	return 1;
}

static int snapshot_read(rr_player* out, int max, rr_camera* cam) {
	if (!out || max <= 0)
		return 0;

	ensure_winmm();
	LONG ex_n = 0;
	int pose_rejects = 0;
	DWORD snap_t0 = timeGetTime();
	long snap_calls0 = g_mem_calls;
	LONG graced = 0;
	static float trbuf[RR_MAX_PLAYERS][6];
	static uint8_t trok[RR_MAX_PLAYERS];
	static int32_t hpbuf[RR_MAX_PLAYERS];
	static int32_t maxhpbuf[RR_MAX_PLAYERS];
	static rr_v3 rootpos[RR_MAX_PLAYERS];
	static uint8_t rootok[RR_MAX_PLAYERS];
	static ent_cache snap[RR_MAX_PLAYERS];
	static veh_cache vsnap[RR_MAX_VEHICLES];
	static loot_cache lsnap[2 * RR_MAX_LOOT + RR_MAX_WORLD_MARKERS];
	static rr_hide_object hide_snap[RR_MAX_HIDE_OBJECTS];
	static rr_hide_slot hide_slots[RR_MAX_PLAYERS];
	int nl = 0;
	if (g_cs_ready)
		EnterCriticalSection(&g_cache_cs);

	int n = g_ncache < max ? g_ncache : max;
	if (n > 0)
		memcpy(snap, g_cache, sizeof(ent_cache) * static_cast<size_t>(n));

	uint64_t vehicle_world = g_world;
	unsigned vehicle_generation = g_vehicle_generation;
	int want_vehicles = g_cfg.show_vehicle_markers;
	int seated = 0;
	for (int i = 0; i < n; ++i) {
		if (snap[i].inveh) {
			seated = 1;
			break;
		}
	}

	InterlockedExchange(&g_any_seated, seated);
	int nv = (want_vehicles || seated || InterlockedCompareExchange(&g_rider_count, 0, 0)) && g_vehicle_world == vehicle_world ? g_nvehicles : 0;
	if (nv > 0)
		memcpy(vsnap, g_vehicles, sizeof(veh_cache) * static_cast<size_t>(nv));

	uint64_t loot_world = g_world;
	DWORD now = GetTickCount();
	int hide_fresh = g_hide_world == g_world && now - g_hide_stamp < 1500;
	int nhide = hide_fresh ? g_nhide_objects : 0;
	if (nhide > 0)
		memcpy(hide_snap, g_hide_objects, sizeof(hide_snap[0]) * static_cast<size_t>(nhide));

	int hide_slots_known = hide_fresh && g_hide_snapshot.slots_known;
	int nhide_slots = hide_slots_known ? g_hide_snapshot.nslots : 0;
	if (nhide_slots > 0)
		memcpy(hide_slots, g_hide_snapshot.slots, sizeof(hide_slots[0]) * static_cast<size_t>(nhide_slots));

	const int loot_enabled[] = { g_cfg.show_loot, g_cfg.show_loot_nodes };
	for (int slot = 0; slot < 2; ++slot) {
		if (!loot_enabled[slot] || g_loot_world[slot] != loot_world || now - g_loot_stamp[slot] >= 1000)
			continue;

		int count = g_nloot[slot];
		for (int li = 0; li < count; ++li) {
			if ((now - g_loot[slot][li].shey_at) < 1000)
				lsnap[nl++] = g_loot[slot][li];
		}
	}

	if (g_markers_world == loot_world && now - g_markers_stamp < 1000) {
		memcpy(lsnap + nl, g_world_markers, sizeof(loot_cache) * static_cast<size_t>(g_nworld_markers));
		nl += g_nworld_markers;
	}

	if (g_cs_ready)
		LeaveCriticalSection(&g_cache_cs);

	rr_camera camv{};
	DWORD tnow = GetTickCount();
	DWORD pose_now = timeGetTime();
	const ent_cache* local = nullptr;
	int local_claims = 0;
	for (int i = 0; i < n; ++i) {
		if (snap[i].local) {
			if (!local)
				local = &snap[i];

			++local_claims;
		}
	}

	int local_is_police = local_claims == 1 && strcmp(local->role, "cop") == 0;
	const char* local_clan = local_claims == 1 ? local->clan_tag : "";
	party_hp party[16];
	int want_health = g_cfg.show_health || g_cfg.show_health_bar;
	int nparty = read_party_health(party, 16);
	if (want_health)
		track_damage(local, tnow);

	int batches = snapshot_prefetch(snap, n, want_health, trbuf, trok, hpbuf, maxhpbuf);
	InterlockedExchange(&g_snap_batches, batches);
	snapshot_root_points(snap, n, rootpos, rootok);
	DWORD snap_t1 = timeGetTime();

	int written = 0;
	for (int i = 0; i < n && written < max; i++) {
		float f[6]{};
		int sampled_now = 0;
		motion_state* m = motion_slot(snap[i].obj);
		if (snap[i].hidden_in_object) {
			f[0] = snap[i].hidden_pos.x;
			f[1] = snap[i].hidden_pos.y;
			f[2] = snap[i].hidden_pos.z;
			if (trok[i] && std::isfinite(trbuf[i][4]))
				f[4] = trbuf[i][4];
		} else if (trok[i] && std::isfinite(trbuf[i][0]) && std::isfinite(trbuf[i][1]) && std::isfinite(trbuf[i][2]) &&
			fabsf(trbuf[i][0]) <= 500000.0f && fabsf(trbuf[i][1]) <= 500000.0f && fabsf(trbuf[i][2]) <= 500000.0f) {
			memcpy(f, trbuf[i], sizeof(f));
			sampled_now = 1;
		} else if (m->hold_valid && (tnow - m->hold_at) <= 1500) {
			f[0] = m->hold_pos.x;
			f[1] = m->hold_pos.y;
			f[2] = m->hold_pos.z;
			f[4] = m->hold_yaw;
			++graced;
		} else {
			continue;
		}

		if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2]))
			continue;

		if (fabsf(f[0]) > 500000.0f || fabsf(f[1]) > 500000.0f || fabsf(f[2]) > 500000.0f)
			continue;

		m->t = tnow;
		m->ok = 1;
		if (sampled_now) {
			m->hold_pos.x = f[0];
			m->hold_pos.y = f[1];
			m->hold_pos.z = f[2];
			m->hold_yaw = f[4];
			m->hold_at = tnow;
			m->hold_valid = 1;
		}

		rr_v3 sampled_pos{ f[0], f[1], f[2] };
		rr_player* p = &out[written];
		memset(p, 0, sizeof(*p));
		p->addr = snap[i].obj;
		p->id = snap[i].id;
		if (snap[i].cham_ready)
			p->cham_rig = snap[i].cham_native[0];

		p->health = -1;
		p->dead = snap[i].dead;
		p->downed = snap[i].downed;
		if (want_health) {
			if (PL(snap[i].health_addr) && snap_read_ok(&hpbuf[i], sizeof(int32_t)) && hpbuf[i] >= 0 && hpbuf[i] <= 10000)
				p->health = hpbuf[i];

			if (p->health < 0) {
				for (int j = 0; j < nparty; ++j) {
					if (party[j].id != snap[i].id)
						continue;

					if (party[j].health >= 0 && party[j].health <= 10000)
						p->health = party[j].health;

					break;
				}
			}

			if (PL(snap[i].max_health_addr) && snap_read_ok(&maxhpbuf[i], sizeof(int32_t)) && maxhpbuf[i] > 0 && maxhpbuf[i] <= 10000)
				p->max_health = maxhpbuf[i];

			if (p->health < 0 && !snap[i].local) {
				int max_value = p->max_health > 0 ? p->max_health : 100;
				int dealt = dealt_damage(snap[i].id, p->dead, tnow);
				p->health = dealt >= max_value ? 1 : max_value - dealt;
				p->health_estimated = 1;
			}
		}

		p->crouch = snap[i].crouch;
		p->local = snap[i].local;
		p->hidden_in_object = snap[i].hidden_in_object;
		if (!p->local) {
			if (local_clan[0] && strcmp(local_clan, snap[i].clan_tag) == 0)
				p->relationships |= RR_REL_CLAN;

			if (local_is_police && strcmp(snap[i].role, "cop") == 0)
				p->relationships |= RR_REL_POLICE;

			for (int j = 0; j < nparty; ++j) {
				if (party[j].id == snap[i].id) {
					p->relationships |= RR_REL_PARTY;
					break;
				}
			}
		}

		p->inveh = snap[i].inveh;
		p->vehicle_id = snap[i].vehicle_id;
		snprintf(p->veh, sizeof(p->veh), "%s", snap[i].veh);
		snprintf(p->role, sizeof(p->role), "%s", snap[i].role);
		snprintf(p->weapon, sizeof(p->weapon), "%s", snap[i].weapon);
		snprintf(p->name, sizeof(p->name), "%s", snap[i].name);
		snprintf(p->clan_tag, sizeof(p->clan_tag), "%s", snap[i].clan_tag);
		p->public_id = snap[i].public_id;
		p->pos.x = f[0];
		p->pos.y = f[1];
		p->pos.z = f[2];
		p->model_pos = p->pos;
		if (rootok[i] && !snap[i].hidden_in_object) {
			float rx = rootpos[i].x - p->pos.x;
			float ry = rootpos[i].y - p->pos.y;
			float rz = rootpos[i].z - p->pos.z;
			if (rx * rx + ry * ry + rz * rz <= (snap[i].inveh ? 400.0f : 25.0f)) {
				p->pos = rootpos[i];
				p->pos_rendered = 1;
			}
		}

		p->rot_yaw = f[4];
		p->head = p->pos;
		p->head.y += (snap[i].crouch == 1) ? 1.05f : 1.75f;
		if (p->hidden_in_object)
			p->head = snap[i].hidden_anchor;

		if (!p->hidden_in_object) {
			ex_slot* s = &g_ex[i];
			if (s->key != snap[i].obj) {
				s->key = snap[i].obj;
				s->raw = p->pos;
				s->vel.x = 0.0f;
				s->vel.y = 0.0f;
				s->vel.z = 0.0f;
				s->changed = pose_now;
			} else {
				if (p->pos.x != s->raw.x || p->pos.y != s->raw.y || p->pos.z != s->raw.z) {
					DWORD dt = pose_now - s->changed;
					if (dt >= 8 && dt <= 250) {
						s->vel.x = (p->pos.x - s->raw.x) * 1000.0f / static_cast<float>(dt);
						s->vel.y = (p->pos.y - s->raw.y) * 1000.0f / static_cast<float>(dt);
						s->vel.z = (p->pos.z - s->raw.z) * 1000.0f / static_cast<float>(dt);
					} else {
						s->vel.x = 0.0f;
						s->vel.y = 0.0f;
						s->vel.z = 0.0f;
					}

					s->raw = p->pos;
					s->changed = pose_now;
				}

				DWORD lead = pose_now - s->changed;
				float speed = sqrtf(s->vel.x * s->vel.x + s->vel.z * s->vel.z);
				if (!snap[i].inveh && lead >= 4 && lead <= 70 && speed >= 0.3f && speed <= 20.0f) {
					float lead_s = static_cast<float>(lead) * 0.001f;
					p->pos.x += s->vel.x * lead_s;
					p->pos.y += s->vel.y * lead_s;
					p->pos.z += s->vel.z * lead_s;
					p->head = p->pos;
					p->head.y += (snap[i].crouch == 1) ? 1.05f : 1.75f;
					++ex_n;
				}
			}
		}

		int simple_seat = p->inveh && g_cfg.esp_simple_veh && !(g_cfg.aa_on && g_cfg.aa_target_vehicle) && !g_cfg.sa_on;
		if ((g_cfg.show_skeleton || g_cfg.aa_on || g_cfg.sa_on) && snap[i].skel && !simple_seat) {
			int nb = build_bones(snap[i].skel, f[4], p->pos.x, p->pos.y, p->pos.z, p->bone);
			p->nbones = (nb > 0 && nb <= RR_MAX_BONES) ? nb : 0;
			if (p->nbones)
				memcpy(p->bone_group, g_skelcfg.group, sizeof(p->bone_group));
		}

		int mesh_ok = 0;
		if ((g_cfg.enabled || g_cfg.aa_on || g_cfg.sa_on) && snap[i].mesh_h && !simple_seat &&
			(!p->inveh || g_cfg.show_skeleton || g_cfg.cham_on || g_cfg.aa_on || g_cfg.sa_on)) {
			if (g_pose_diag_enabled && !p->local)
				++g_pose_diag.attempts;

			__try {
				mesh_ok = build_mesh_bones(&snap[i], p, pose_now);
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				mesh_ok = 0;
				p->cham_valid = 0;
			}

			p->mesh_fresh = mesh_ok;
			if (g_pose_diag_enabled && !p->local) {
				if (mesh_ok)
					++g_pose_diag.success;
				else
					++g_pose_diag.failed;
			}
		} else if (g_pose_diag_enabled && !p->local && !p->hidden_in_object && !snap[i].mesh_h) {
			++g_pose_diag.missing_rig;
		}

		if (!mesh_ok && !p->local && !simple_seat &&
			(g_cfg.show_skeleton || g_cfg.cham_on || g_cfg.aa_on || g_cfg.sa_on)) {
			mesh_ok = reuse_mesh_pose(&snap[i], m, p, sampled_pos, pose_now);
			if (g_pose_diag_enabled && mesh_ok)
				++g_pose_diag.reused_mesh;
		}

		if (mesh_ok && !p->full_rig) {
			p->pos.x = p->bone[0][0];
			p->pos.y = p->bone[0][1];
			p->pos.z = p->bone[0][2];
			p->head.x = p->bone[6][0];
			p->head.y = p->bone[6][1];
			p->head.z = p->bone[6][2];
		}

		if (!p->hidden_in_object && !simple_seat && (g_cfg.cham_on || g_cfg.aa_on || g_cfg.sa_on) && !p->local && !p->cham_valid) {
			reuse_cham_pose(&snap[i], m, p, sampled_pos, pose_now);
			if (g_pose_diag_enabled && p->cham_valid)
				++g_pose_diag.reused_cham;
		}

		if (!p->hidden_in_object && !p->inveh) {
			float px = p->pos.x - sampled_pos.x;
			float py = p->pos.y - sampled_pos.y;
			float pz = p->pos.z - sampled_pos.z;
			float qx = p->head.x - sampled_pos.x;
			float qy = p->head.y - sampled_pos.y;
			float qz = p->head.z - sampled_pos.z;
			if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz) || px * px + py * py + pz * pz > 6.25f ||
				!std::isfinite(qx) || !std::isfinite(qy) || !std::isfinite(qz) || qx * qx + qz * qz > 6.25f || qy < -1.0f || qy > 3.5f) {
				p->pos = sampled_pos;
				p->head = sampled_pos;
				p->head.y += (snap[i].crouch == 1) ? 1.05f : 1.75f;
				p->nbones = 0;
				p->mesh_bones = 0;
				p->full_rig = 0;
				p->mesh_fresh = 0;
				p->cham_valid = 0;
				++pose_rejects;
			}
		}

		p->valid = 1;
		written++;
	}

	if (pose_rejects)
		g_cfg.telem_pose_reject += pose_rejects;

	written = apply_hide_signals(out, written, max, vehicle_world, hide_slots, nhide_slots, hide_slots_known, hide_snap, nhide);
	written = update_hide_guesses(out, written, max, vehicle_world, hide_snap, nhide, tnow);
	written = apply_hide_signals(out, written, max, vehicle_world, hide_slots, nhide_slots, hide_slots_known, hide_snap, nhide);
	for (int i = 0; i < written; ++i) {
		if (out[i].hidden_in_object) {
			float dx = out[i].pos.x - camv.pos.x;
			float dy = out[i].pos.y - camv.pos.y;
			float dz = out[i].pos.z - camv.pos.z;
			out[i].dist = sqrtf(dx * dx + dy * dy + dz * dz);
		}
	}

	const veh_cham_pose* poses = seated && nv > 0 && vehicle_world == g_world
		? sample_vehicle_poses(vsnap, nv, vehicle_generation, GetTickCount()) : nullptr;
	seat_to_rendered_vehicle(out, written, vsnap, nv, poses);
	if (vehicle_world == g_world)
		written = remember_vehicle_riders(out, written, max, vsnap, nv, poses, tnow);

	for (int i = 0; i < nv && written < max && vehicle_world == g_world; ++i) {
		const veh_cache* vehicle = &vsnap[i];
		rr_v3 pos{};
		int cham_ok = poses && poses[i].valid;
		if (cham_ok) {
			pos.x = poses[i].matrix[3];
			pos.y = poses[i].matrix[7];
			pos.z = poses[i].matrix[11];
		}

		if (!cham_ok && g_cfg.show_vehicle_markers) {
			uint8_t head[0x18];
			uint64_t klass = 0;
			int32_t id = 0;
			if (!rr_read(vehicle->obj, head, sizeof(head)))
				continue;

			memcpy(&klass, head, 8);
			memcpy(&id, head + 0x10, 4);
			if (klass != vehicle->klass || id != vehicle->id ||
				!rr_read(vehicle->tr + 0x38, &pos, sizeof(pos)) ||
				!std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z) ||
				fabsf(pos.x) > 500000 || fabsf(pos.y) > 500000 || fabsf(pos.z) > 500000)
				continue;
		} else if (!cham_ok) {
			continue;
		}

		rr_player* p = &out[written++];
		memset(p, 0, sizeof(*p));
		p->valid = 1;
		p->is_vehicle = vehicle->kind + 1;
		p->id = vehicle->id;
		p->addr = vehicle->obj;
		p->pos = p->head = pos;
		p->occupants = vehicle->occupants;
		p->occupants_known = vehicle->occupants_known;
		snprintf(p->name, sizeof(p->name), "%s", vehicle->name);
		snprintf(p->role, sizeof(p->role), "%s", vehicle->role);
		p->veh_speed = vehicle->speed;
		p->veh_engine = vehicle->engine;
		p->veh_unowned = vehicle->unowned;
		p->veh_rented = vehicle->rented;
		snprintf(p->icon, sizeof(p->icon), "%s", vehicle->kind ? "@heli" : "@car");
		if (PL(vehicle->driver_obj)) {
			for (int j = 0; j < written - 1; ++j) {
				if (out[j].is_vehicle || out[j].is_loot || out[j].addr != vehicle->driver_obj)
					continue;

				snprintf(p->veh_driver, sizeof(p->veh_driver), "%s", out[j].name);
				break;
			}

			if (!p->veh_driver[0])
				snprintf(p->veh_driver, sizeof(p->veh_driver), "%s", "someone");
		}
	}

	if (loot_world == g_world) {
		for (int i = 0; i < nl && written < max; ++i) {
			const loot_cache* loot = &lsnap[i];
			rr_player* p = &out[written++];
			memset(p, 0, sizeof(*p));
			p->valid = 1;
			p->is_loot = loot->kind;
			p->loot_rarity = loot->rarity;
			p->loot_group = loot->group;
			p->loot_cat = loot->cat;
			p->loot_price = loot->price;
			p->loot_extra = loot->extra;
			memcpy(p->icon, loot->icon, sizeof(p->icon));
			p->id = loot->id;
			p->pos = p->head = loot->pos;
			snprintf(p->name, sizeof(p->name), "%s", loot->name);
		}
	}

	InterlockedExchange(&g_ex_count, ex_n);
	int cam_ok = read_camera(&camv);
	if (cam)
		*cam = camv;

	if (cam_ok) {
		for (int i = 0; i < written; ++i) {
			float dx = out[i].pos.x - camv.pos.x;
			float dy = out[i].pos.y - camv.pos.y;
			float dz = out[i].pos.z - camv.pos.z;
			out[i].dist = sqrtf(dx * dx + dy * dy + dz * dz);
		}
	}

	int have_local = 0;
	for (int i = 0; i < written; i++) {
		if (out[i].local)
			have_local = 1;
	}

	if (!have_local) {
		int best = -1;
		float best_d = 1e30f;
		for (int i = 0; i < written; i++) {
			if (!out[i].is_vehicle && !out[i].is_loot && !out[i].vehicle_proxy && out[i].dist > 0.0f && out[i].dist < best_d) {
				best_d = out[i].dist;
				best = i;
			}
		}

		if (best >= 0 && best_d < 10.0f)
			out[best].local = RR_LOCAL_ESTIMATED;
	}

	InterlockedExchange(&g_snap_ms, static_cast<LONG>(timeGetTime() - snap_t0));
	InterlockedExchange(&g_snap_xf_ms, static_cast<LONG>(snap_t1 - snap_t0));
	InterlockedExchange(&g_snap_calls, static_cast<LONG>(g_mem_calls - snap_calls0));
	InterlockedExchange(&g_snap_graced, graced);
	InterlockedExchange(&g_snap_players, n);
	return written;
}

struct frame_clock {
	uint64_t world;
	uint64_t model;
	int period;
	int64_t server;
	int64_t simulated;
	int64_t player;
};

static int read_frame_clock(frame_clock* clock) {
	memset(clock, 0, sizeof(*clock));
	uint64_t world = static_cast<uint64_t>(InterlockedCompareExchange64(&g_time_world, 0, 0));
	uint64_t model = static_cast<uint64_t>(InterlockedCompareExchange64(&g_time_model, 0, 0));
	if (!world || world != g_world || !u_is(model, "TimeModel"))
		return 0;

	unsigned char fields[0x68];
	if (!rr_read(model + 0x10, fields, sizeof(fields)))
		return 0;

	uint64_t simulated = 0;
	uint64_t player = 0;
	memcpy(&clock->period, fields, 4);
	memcpy(&simulated, fields + 0x50, 8);
	memcpy(&player, fields + 0x58, 8);
	memcpy(&clock->server, fields + 0x60, 8);
	if (clock->period < 1 || clock->period > 1000 ||
		!u_is(simulated, "SetNow") || !u_is(player, "SetNow") ||
		!rr_read(simulated + 0x10, &clock->simulated, 8) ||
		!rr_read(player + 0x10, &clock->player, 8) || world != g_world)
		return 0;

	clock->world = world;
	clock->model = model;
	InterlockedExchange(&g_tick_period, clock->period);
	return 1;
}

static int frame_clock_changed(const frame_clock* a, const frame_clock* b) {
	return a->world != b->world || a->model != b->model || a->period != b->period ||
		a->server != b->server || a->simulated != b->simulated || a->player != b->player;
}

int game_camera_stamp(unsigned char out[28]) {
	uint64_t cam = g_cam_obj;
	if (!PL(cam) || !PL(g_world))
		return 0;

	return (rr_read(cam + RR_OFF_CAM_POS, out, 12) && rr_read(cam + RR_OFF_CAM_ROT, out + 12, 16)) ? 1 : 0;
}

int game_snapshot(rr_player* out, int max, rr_camera* cam) {
	static frame_clock previous{};
	frame_clock before{};
	frame_clock after{};
	int have_clock = read_frame_clock(&before);
	g_pose_clock_changed = have_clock && frame_clock_changed(&before, &previous);
	int count = snapshot_read(out, max, cam);
	if (have_clock && read_frame_clock(&after)) {
		if (frame_clock_changed(&before, &after)) {
			g_pose_clock_changed = 1;
			count = snapshot_read(out, max, cam);
		}

		previous = after;
	} else {
		memset(&previous, 0, sizeof(previous));
		InterlockedExchange(&g_tick_period, 0);
	}

	g_pose_clock_changed = 0;
	return count;
}

int game_w2s(const rr_camera* cam, const rr_v3* world, int w, int h, float* sx, float* sy) {
	if (!cam || !cam->valid || !world)
		return 0;

	float fx = cam->fwd.x;
	float fy = cam->fwd.y;
	float fz = cam->fwd.z;
	float fl = sqrtf(fx * fx + fy * fy + fz * fz);
	if (fl < 1e-6f)
		return 0;

	fx /= fl;
	fy /= fl;
	fz /= fl;
	float rx = cam->right.x;
	float ry = cam->right.y;
	float rz = cam->right.z;
	float rl = sqrtf(rx * rx + ry * ry + rz * rz);
	float vx = cam->up.x;
	float vy = cam->up.y;
	float vz = cam->up.z;
	float vl = sqrtf(vx * vx + vy * vy + vz * vz);
	if (rl < 0.5f || rl > 1.5f || vl < 0.5f || vl > 1.5f) {
		rx = fz;
		ry = 0.0f;
		rz = -fx;
		rl = sqrtf(rx * rx + rz * rz);
		if (rl < 1e-4f) {
			rx = 1.0f;
			ry = 0.0f;
			rz = 0.0f;
			rl = 1.0f;
		}

		vx = fy * rz - fz * ry;
		vy = fz * rx - fx * rz;
		vz = fx * ry - fy * rx;
		vl = sqrtf(vx * vx + vy * vy + vz * vz);
		if (vl < 1e-4f)
			vl = 1.0f;
	}

	rx /= rl;
	ry /= rl;
	rz /= rl;
	vx /= vl;
	vy /= vl;
	vz /= vl;
	float dx = world->x - cam->pos.x;
	float dy = world->y - cam->pos.y;
	float dz = world->z - cam->pos.z;
	float cx = dx * rx + dy * ry + dz * rz;
	float cy = dx * vx + dy * vy + dz * vz;
	float cz = dx * fx + dy * fy + dz * fz;
	if (cz <= 0.05f)
		return 0;

	float aspect = (h > 0) ? static_cast<float>(w) / static_cast<float>(h) : 1.7778f;
	float tan_half = tanf(cam->fov * 3.14159265f / 360.0f);
	float ndc_x = (cx / cz) / (tan_half * aspect);
	float ndc_y = (cy / cz) / tan_half;
	if (sx)
		*sx = (ndc_x * 0.5f + 0.5f) * static_cast<float>(w);

	if (sy)
		*sy = (0.5f - ndc_y * 0.5f) * static_cast<float>(h);

	return (ndc_x > -1.2f && ndc_x < 1.2f && ndc_y > -1.2f && ndc_y < 1.2f) ? 1 : 0;
}

void game_w2s_many(const rr_camera* cam, const rr_v3* world, int count, int w, int h, float* xy) {
	if (!world || !xy || count <= 0)
		return;

	for (int i = 0; i < count; ++i)
		xy[i * 2] = xy[i * 2 + 1] = NAN;

	if (!cam || !cam->valid || w <= 0 || h <= 0)
		return;

	float fx = cam->fwd.x;
	float fy = cam->fwd.y;
	float fz = cam->fwd.z;
	float fl = sqrtf(fx * fx + fy * fy + fz * fz);
	if (fl < 1e-6f || !std::isfinite(fl))
		return;

	fx /= fl;
	fy /= fl;
	fz /= fl;
	float rx = cam->right.x;
	float ry = cam->right.y;
	float rz = cam->right.z;
	float rl = sqrtf(rx * rx + ry * ry + rz * rz);
	float ux = cam->up.x;
	float uy = cam->up.y;
	float uz = cam->up.z;
	float ul = sqrtf(ux * ux + uy * uy + uz * uz);
	if (rl < 0.5f || rl > 1.5f || ul < 0.5f || ul > 1.5f) {
		rx = fz;
		ry = 0;
		rz = -fx;
		rl = sqrtf(rx * rx + rz * rz);
		if (rl < 1e-4f) {
			rx = 1;
			ry = rz = 0;
			rl = 1;
		}

		ux = fy * rz - fz * ry;
		uy = fz * rx - fx * rz;
		uz = fx * ry - fy * rx;
		ul = sqrtf(ux * ux + uy * uy + uz * uz);
		if (ul < 1e-4f)
			ul = 1;
	}

	rx /= rl;
	ry /= rl;
	rz /= rl;
	ux /= ul;
	uy /= ul;
	uz /= ul;
	float t = tanf(cam->fov * 3.14159265f / 360.0f);
	if (!std::isfinite(t) || fabsf(t) < 1e-6f)
		return;

	float px = static_cast<float>(h) * 0.5f / t;
	float py = px;
	for (int i = 0; i < count; ++i) {
		float dx = world[i].x - cam->pos.x;
		float dy = world[i].y - cam->pos.y;
		float dz = world[i].z - cam->pos.z;
		float depth = dx * fx + dy * fy + dz * fz;
		if (!std::isfinite(depth) || depth <= 0.05f)
			continue;

		float x = (dx * rx + dy * ry + dz * rz) / depth;
		float y = (dx * ux + dy * uy + dz * uz) / depth;
		if (std::isfinite(x) && std::isfinite(y)) {
			xy[2 * i] = w * 0.5f + x * px;
			xy[2 * i + 1] = h * 0.5f - y * py;
		}
	}
}

static int world_char_count(uint64_t world) {
	uint64_t dict = 0;
	int used = 0;
	if (!PL(world) || !rr_read(world + RR_OFF_WEM_BATTLE_CHARS, &dict, sizeof(dict)) || !PL(dict))
		return 0;

	if (!rr_read(dict + U_DICT_COUNT, &used, sizeof(used)) || used < 0 || used > 4096)
		return 0;

	return used;
}

static DWORD WINAPI roster_worker(LPVOID p) {
	(void)p;
	for (;;) {
		Sleep(PL(g_world) && g_k_char ? RR_ROSTER_PERIOD_MS : 1000);
		if (!PL(g_world) || !g_k_world || !g_k_char)
			continue;

		instance_scan(0, 0);
	}

	return 0;
}

static DWORD WINAPI scan_worker(LPVOID p) {
	(void)p;
	DWORD last_full = GetTickCount();
	DWORD last_camera_scan = last_full - 5000;
	DWORD last_battle_scan = last_full - 30000;
	DWORD last_graph_scan = last_full - 30000;
	DWORD last_world_scan = last_full - 8000;
	DWORD last_hide_scan = last_full - 10000;
	DWORD last_entry_scan = last_full - 8000;
	DWORD last_entry_success = 0;
	int entry_seen = 0;
	uint64_t entry_world = 0;
	int entry_chars = 0;
	DWORD stale_since = 0;
	DWORD last_recover = 0;
	for (;;) {
		Sleep(PL(g_world) && g_ncache > 0 ? 1000 : 4000);
		DWORD now = GetTickCount();
		int full = (now - last_full >= 40000) || (PL(g_world) && g_ncache == 0);
		if (now - last_entry_scan >= 8000) {
			entry_roots roots{};
			last_entry_scan = now;
			if (resolve_entry_roots(&roots)) {
				last_entry_success = now;
				entry_seen = 1;
				dlog("entry: world=%llX battle=%llX bm=%llX cam=%llX current=%llX ncache=%d",
					static_cast<unsigned long long>(roots.world), static_cast<unsigned long long>(roots.battle),
					static_cast<unsigned long long>(roots.battle_model), static_cast<unsigned long long>(roots.camera),
					static_cast<unsigned long long>(g_world), g_ncache);
				entry_world = roots.world;
				entry_chars = world_char_count(roots.world);
				if (roots.world != g_world) {
					if (g_cs_ready)
						EnterCriticalSection(&g_cache_cs);

					g_ncache = 0;
					g_nvehicles = 0;
					if (g_cs_ready)
						LeaveCriticalSection(&g_cache_cs);

					memset(g_motion, 0, sizeof(g_motion));
					g_world = roots.world;
					g_k_world = u_klass(roots.world);
					InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_views_updater), 0);
					InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_aim_updater), 0);
					InterlockedExchange64(&g_recoil_model, 0);
					g_cam_obj = 0;
					last_battle_scan = now - 30000;
					full = 1;
				}

				InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_battle), static_cast<LONG64>(roots.battle));
				InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_battle_model), static_cast<LONG64>(roots.battle_model));
				if (roots.camera)
					g_cam_obj = roots.camera;
			} else {
				dlog("entry: roots unavailable world=%llX ncache=%d", static_cast<unsigned long long>(g_world), g_ncache);
				entry_world = 0;
				entry_chars = 0;
			}
		}

		LONG players = InterlockedCompareExchange(&g_snapshot_players, 0, 0);
		LONG camera_ok = InterlockedCompareExchange(&g_snapshot_camera, 0, 0);
		DWORD noted = static_cast<DWORD>(InterlockedCompareExchange(&g_snapshot_noted, 0, 0));
		int live = entry_chars > 0 && PL(entry_world) && entry_world == g_world && (now - noted) < 3000;
		int broken = live && (players == 0 || !camera_ok || g_ncache == 0);
		if (!broken) {
			stale_since = 0;
		} else if (!stale_since) {
			stale_since = now;
		} else if ((now - stale_since) >= 12000 && (now - last_recover) >= 30000) {
			dlog("recover: world=%llX chars=%d players=%ld camera=%ld ncache=%d",
				static_cast<unsigned long long>(g_world), entry_chars, players, camera_ok, g_ncache);
			last_recover = now;
			stale_since = 0;
			entry_world = 0;
			entry_chars = 0;
			game_reattach_reset();
			game_init();
			last_entry_scan = GetTickCount() - 8000;
			last_full = GetTickCount();
			continue;
		}

		if (PL(g_world) && PL(g_battle) && rr_u64(g_battle + RR_OFF_BATTLE_WORLD) == g_world &&
			(!PL(g_views_updater) || !PL(g_aim_updater) || !InterlockedCompareExchange64(&g_recoil_model, 0, 0)) &&
			now - last_graph_scan >= static_cast<DWORD>((PL(g_views_updater) && PL(g_aim_updater)) ? 15000 : 3000)) {
			uint64_t views = 0;
			uint64_t aim = 0;
			last_graph_scan = now;
			find_updaters_from_game(g_battle, &views, &aim);
			if (PL(views) && !PL(g_views_updater))
				InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_views_updater), static_cast<LONG64>(views));

			if (PL(aim) && !PL(g_aim_updater))
				InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_aim_updater), static_cast<LONG64>(aim));

			now = GetTickCount();
		}

		if (!g_k_char || !class_named(g_k_char, "BattleCharacterModel")) {
			uint64_t k = resolve_class("BattleCharacterModel");
			if (k) {
				g_k_char = k;
				full = 1;
			}
		}

		uint64_t world_class = 0;
		int world_invalid = !PL(g_world);
		if (!world_invalid && rr_read(g_world, &world_class, sizeof(world_class)))
			world_invalid = world_class != g_k_world;

		if (g_k_world && world_invalid) {
			uint64_t was = g_world;
			if (g_cs_ready)
				EnterCriticalSection(&g_cache_cs);

			g_ncache = 0;
			g_nvehicles = 0;
			if (g_cs_ready)
				LeaveCriticalSection(&g_cache_cs);

			memset(g_motion, 0, sizeof(g_motion));
			g_cam_obj = 0;
			g_world = 0;
			if (PL(was))
				g_saved_world = was;

			find_heap_regions();
			g_world = find_world_instance();
			dlog("world: invalid was=%llX class=%llX expected=%llX rescan=%llX",
				static_cast<unsigned long long>(was), static_cast<unsigned long long>(world_class),
				static_cast<unsigned long long>(g_k_world), static_cast<unsigned long long>(g_world));
			last_full = GetTickCount();
			full = 0;
		}

		if (full) {
			last_full = now;
			find_heap_regions();
			int found = instance_scan(0, 0);
			dlog("scan: full world=%llX battle=%llX found=%d", static_cast<unsigned long long>(g_world), static_cast<unsigned long long>(g_battle), found);
		} else if (g_ninst_regions > 0 && (!PL(g_world) || !g_k_world || g_ncache == 0)) {
			g_scan_idx = 0;
			int total = 0;
			for (int i = 0; i < g_ninst_regions; i++)
				total += scan_window(g_inst_regions[i].base, g_inst_regions[i].base + g_inst_regions[i].size);

			int limit = (total < RR_MAX_PLAYERS) ? total : RR_MAX_PLAYERS;
			int n = 0;
			for (int i = 0; i < limit; i++) {
				if (!g_stage[i].obj)
					continue;

				if (n != i)
					g_stage[n] = g_stage[i];

				n++;
			}

			DWORD now_throttle = GetTickCount();
			static DWORD g_identity_at = 0;
			static DWORD g_mesh_views_at = 0;
			if (g_cs_ready)
				EnterCriticalSection(&g_cache_cs);

			for (int i = 0; i < n; ++i) {
				for (int j = 0; j < g_ncache; ++j) {
					if (g_cache[j].obj != g_stage[i].obj || g_cache[j].id != g_stage[i].id)
						continue;

					if (!g_stage[i].name[0])
						memcpy(g_stage[i].name, g_cache[j].name, sizeof(g_stage[i].name));

					if (!g_stage[i].public_id)
						g_stage[i].public_id = g_cache[j].public_id;

					memcpy(g_stage[i].clan_tag, g_cache[j].clan_tag, sizeof(g_stage[i].clan_tag));
					g_stage[i].mesh_h = g_cache[j].mesh_h;
					memcpy(g_stage[i].mesh_idx, g_cache[j].mesh_idx, sizeof(g_stage[i].mesh_idx));
					memcpy(g_stage[i].mesh_native, g_cache[j].mesh_native, sizeof(g_stage[i].mesh_native));
					g_stage[i].mesh_first = g_cache[j].mesh_first;
					g_stage[i].mesh_span = g_cache[j].mesh_span;
					g_stage[i].mesh_view_at = g_cache[j].mesh_view_at;
					g_stage[i].root_h = g_cache[j].root_h;
					g_stage[i].root_native = g_cache[j].root_native;
					g_stage[i].root_trs_addr = g_cache[j].root_trs_addr;
					g_stage[i].root_par_addr = g_cache[j].root_par_addr;
					g_stage[i].root_ptr_addr = g_cache[j].root_ptr_addr;
					g_stage[i].root_idx = g_cache[j].root_idx;
					g_stage[i].root_chain_len = g_cache[j].root_chain_len;
					memcpy(g_stage[i].root_chain, g_cache[j].root_chain, sizeof(g_stage[i].root_chain));
					memcpy(g_stage[i].cham_idx, g_cache[j].cham_idx, sizeof(g_stage[i].cham_idx));
					memcpy(g_stage[i].cham_native, g_cache[j].cham_native, sizeof(g_stage[i].cham_native));
					g_stage[i].cham_ready = g_cache[j].cham_ready;
					break;
				}
			}

			if (g_cs_ready)
				LeaveCriticalSection(&g_cache_cs);

			if (!g_identity_at || now_throttle - g_identity_at >= 1000) {
				cache_roster_identity(g_stage, n);
				g_identity_at = now_throttle;
			}

			if (!g_mesh_views_at || now_throttle - g_mesh_views_at >= 250) {
				cache_mesh_views(g_stage, n);
				g_mesh_views_at = now_throttle;
			}

			LONG seated = 0;
			for (int si = 0; si < n; ++si) {
				if (g_stage[si].inveh) {
					seated = 1;
					break;
				}
			}

			InterlockedExchange(&g_any_seated, seated);
			if (g_cs_ready)
				EnterCriticalSection(&g_cache_cs);

			memcpy(g_cache, g_stage, sizeof(ent_cache) * static_cast<size_t>(n));
			g_ncache = n;
			if (g_cs_ready)
				LeaveCriticalSection(&g_cache_cs);
		} else if (PL(g_world)) {
			instance_scan(0, 0);
		}

		now = GetTickCount();
		if (PL(g_world) && now - last_hide_scan >= 500) {
			last_hide_scan = now;
			cache_hide_objects();
		}

		if (!g_ncache && g_k_world && now - last_world_scan >= 2000 &&
			(!entry_seen || now - last_entry_success >= 12000)) {
			last_world_scan = now;
			find_heap_regions();
			uint64_t current = find_world_instance();
			if (PL(current) && current != g_world) {
				g_world = current;
				if (g_cs_ready)
					EnterCriticalSection(&g_cache_cs);

				g_nvehicles = 0;
				if (g_cs_ready)
					LeaveCriticalSection(&g_cache_cs);

				instance_scan(0, 0);
				last_battle_scan = GetTickCount() - 30000;
				last_camera_scan = GetTickCount() - 5000;
			}
		}

		int scan_vehicles = g_cfg.show_vehicle_markers || InterlockedCompareExchange(&g_any_seated, 0, 0) ||
			InterlockedCompareExchange(&g_rider_count, 0, 0);
		if (scan_vehicles) {
			static DWORD vehicle_log_at = 0;
			cache_vehicles();
			if ((now - vehicle_log_at) >= 5000) {
				int roots = 0;
				vehicle_log_at = now;
				for (int vi = 0; vi < g_nvehicles; ++vi) {
					if (g_vehicles[vi].render_depth > 0)
						++roots;
				}

				dlog("vehicles cached: %d render_roots=%d seated=%ld views=%d", g_nvehicles, roots,
					InterlockedCompareExchange(&g_any_seated, 0, 0), views_updater_valid(g_views_updater, g_battle));
			}
		}

		if (!PL(g_battle) || InterlockedCompareExchange(&g_mesh_views_seen, 0, 0)) {
			now = GetTickCount();
			if (g_cfg.sa_on && g_k_char)
				resolve_aim_tripods(now);

			if (PL(g_battle_model))
				resolve_party_members(now);
		}

		now = GetTickCount();
		if (PL(g_views_updater) && PL(g_battle) && !views_updater_valid(g_views_updater, g_battle)) {
			InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_views_updater), 0);
			last_battle_scan = now - 5000;
		}

		if (PL(g_aim_updater) && (rr_u64(g_aim_updater + RR_OFF_AIM_BATTLE) != g_battle ||
			!class_named(rr_u64(g_aim_updater), "BattleAimTargetUpdater")))
			InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_aim_updater), 0);

		if (PL(g_world) && (!PL(g_battle) || rr_u64(g_battle + RR_OFF_BATTLE_WORLD) != g_world ||
			!PL(g_views_updater) || !PL(g_aim_updater)) &&
			now - last_battle_scan >= 5000 &&
			InterlockedCompareExchange(&g_battle_scan_busy, 1, 0) == 0) {
			last_battle_scan = now;
			battle_scan* scan = static_cast<battle_scan*>(malloc(sizeof(*scan)));
			if (scan) {
				scan->world = g_world;
				scan->battle = g_battle;
				scan->nregions = g_nregions;
				memcpy(scan->regions, g_regions, sizeof(rr_heap) * static_cast<size_t>(g_nregions));
				HANDLE thread = CreateThread(nullptr, 0, battle_scan_worker, scan, 0, nullptr);
				if (thread) {
					CloseHandle(thread);
				} else {
					free(scan);
					InterlockedExchange(&g_battle_scan_busy, 0);
				}
			} else {
				InterlockedExchange(&g_battle_scan_busy, 0);
			}
		}

		if (PL(g_views_updater) && PL(g_battle) && views_updater_valid(g_views_updater, g_battle) && rr_u64(g_battle + RR_OFF_BATTLE_WORLD) == g_world) {
			uint64_t model = rr_u64(g_views_updater + RR_OFF_VIEWS_MODEL);
			uint64_t timing = rr_u64(model + 0x48);
			if (u_is(timing, "TimeModel")) {
				InterlockedExchange64(&g_time_model, static_cast<LONG64>(timing));
				InterlockedExchange64(&g_time_world, static_cast<LONG64>(g_world));
			}

			uint64_t scene_camera = rr_u64(model + RR_OFF_BATTLE_CAMERA);
			if (camera_validate(scene_camera))
				g_cam_obj = scene_camera;
		}

		int camera_state = camera_near_local(g_cam_obj);
		now = GetTickCount();
		static DWORD diag_at = 0;
		if ((now - diag_at) >= 5000) {
			diag_at = now;
			dlog("state: world=%llX battle=%llX bm=%llX cam=%llX cam_state=%d views=%llX aim=%llX ncache=%d roster=%ld sim=%d",
				static_cast<unsigned long long>(g_world), static_cast<unsigned long long>(g_battle),
				static_cast<unsigned long long>(g_battle_model), static_cast<unsigned long long>(g_cam_obj),
				camera_state, static_cast<unsigned long long>(g_views_updater), static_cast<unsigned long long>(g_aim_updater),
				g_ncache, InterlockedCompareExchange(&g_roster_count, 0, 0), g_nsim_pair);
		}

		if (g_ncache && camera_state == 0 && !rr_camera_far_held() && now - last_camera_scan >= 5000) {
			last_camera_scan = now;
			find_heap_regions();
			g_cam_obj = find_camera_scan();
			camera_state = camera_near_local(g_cam_obj);
			if (camera_state == 1)
				runtime_save();
		}

		char msg[96];
		snprintf(msg, sizeof(msg), "characters=%d camera=%s ex=%ld [%s]", g_ncache,
			camera_state == 1 ? "model" : "local",
			static_cast<long>(InterlockedCompareExchange(&g_ex_count, 0, 0)), g_dbg);
		set_status("%s", msg);
	}

	return 0;
}

static void start_workers() {
	if (InterlockedCompareExchange(&shey_esp_started, 1, 0) == 0) {
		HANDLE worker = CreateThread(nullptr, 0, shey_esp_worker, nullptr, 0, nullptr);
		if (worker)
			CloseHandle(worker);
		else
			InterlockedExchange(&shey_esp_started, 0);
	}

	if (InterlockedCompareExchange(&g_worker_started, 1, 0) == 0) {
		HANDLE worker = CreateThread(nullptr, 0, scan_worker, nullptr, 0, nullptr);
		if (worker)
			CloseHandle(worker);
		else
			InterlockedExchange(&g_worker_started, 0);
	}

	if (InterlockedCompareExchange(&g_roster_started, 1, 0) == 0) {
		HANDLE worker = CreateThread(nullptr, 0, roster_worker, nullptr, 0, nullptr);
		if (worker)
			CloseHandle(worker);
		else
			InterlockedExchange(&g_roster_started, 0);
	}
}

int game_pose_diag_init(uint64_t world_hint) {
	entry_roots roots{};
	if (!resolve_entry_roots(&roots)) {
		if (!u_is(world_hint, "WorldEntitiesModel"))
			return 0;

		roots.world = world_hint;
	}

	uint64_t entries = 0;
	int n = 0;
	int stride = 0;
	uint64_t dict = rr_u64(roots.world + RR_OFF_WEM_BATTLE_CHARS);
	if (!u_dict(dict, &n, &entries, &stride) || stride != 0x18 || n < 1 || n > 4096)
		return 0;

	for (int i = 0; i < n; ++i) {
		uint64_t obj = rr_u64(entries + static_cast<uint64_t>(i) * stride + 0x10);
		if (u_is(obj, "BattleCharacterModel")) {
			g_k_char = u_klass(obj);
			break;
		}
	}

	if (!g_k_char)
		return 0;

	resolve_min_ts();
	g_world = roots.world;
	g_k_world = u_klass(roots.world);
	g_battle = roots.battle;
	g_battle_model = roots.battle_model;
	g_cam_obj = roots.camera;
	g_k_cam = roots.camera ? u_klass(roots.camera) : 0;
	locks_init();
	xf_pool_init();
	find_heap_regions();
	instance_scan(g_inst_lo, g_inst_hi);
	start_workers();
	return 1;
}

int game_init() {
	uint32_t size = 0;
	if (!rr_module("GameAssembly.dll", &g_module, &size)) {
		set_status("GameAssembly.dll not found");
		return 0;
	}

	runtime_load();
	chain_load("robrun_chain.txt");
	locks_init();
	xf_pool_init();
	DWORD t0 = GetTickCount();
	dlog("init start pid=%u", g_rr_pid);
	rr_trace_status("init_start pid=%u ga=0x%llX", static_cast<unsigned>(g_rr_pid), static_cast<unsigned long long>(g_module));

	entry_roots early{};
	if (resolve_entry_roots(&early) && PL(early.world)) {
		g_world = early.world;
		g_battle = early.battle;
		g_battle_model = early.battle_model;
		g_k_world = u_klass(early.world);
		resolve_note_class(g_k_world);
		if (early.camera) {
			g_cam_obj = early.camera;
			g_k_cam = u_klass(early.camera);
		}

		if (!PL(g_k_char)) {
			static const unsigned w_offs[2] = { RR_OFF_WEM_BATTLE_CHARS, 0x10u };
			for (int wi = 0; wi < 2 && !PL(g_k_char); ++wi) {
				uint64_t dict = rr_u64(g_world + w_offs[wi]);
				int dn = 0;
				int ds = 0;
				uint64_t de = 0;
				if (u_dict(dict, &dn, &de, &ds) && dn > 0 && ds >= 0x18) {
					for (int i = 0; i < dn && i < 4096 && !PL(g_k_char); ++i) {
						uint8_t ent[0x18];
						if (!rr_read(de + static_cast<uint64_t>(i) * static_cast<uint64_t>(ds), ent, sizeof(ent)))
							continue;

						int32_t hash = 0;
						memcpy(&hash, ent, 4);
						if (hash < 0)
							continue;

						uint64_t obj = 0;
						memcpy(&obj, ent + 0x10, 8);
						if (!PL(obj))
							continue;

						uint64_t k = rr_u64(obj);
						if (PL(k) && class_named(k, "BattleCharacterModel"))
							g_k_char = k;
					}
				}
			}
		}

		if (!PL(g_k_char) && PL(g_battle)) {
			uint64_t bdict = rr_u64(g_battle + RR_OFF_BATTLE_MODELS);
			int bdn = 0;
			int bds = 0;
			uint64_t bde = 0;
			if (u_dict(bdict, &bdn, &bde, &bds) && bdn > 0 && bds >= 0x18) {
				for (int i = 0; i < bdn && i < 4096 && !PL(g_k_char); ++i) {
					uint8_t ent[0x18];
					if (!rr_read(bde + static_cast<uint64_t>(i) * static_cast<uint64_t>(bds), ent, sizeof(ent)))
						continue;

					int32_t hash = 0;
					memcpy(&hash, ent, 4);
					if (hash < 0)
						continue;

					uint64_t obj = 0;
					memcpy(&obj, ent + 0x10, 8);
					if (!PL(obj))
						continue;

					uint64_t k = rr_u64(obj);
					if (PL(k) && class_named(k, "BattleCharacterModel")) {
						g_k_char = k;
						break;
					}

					if (PL(k) && class_named(k, "BattleCharacterEntityModel")) {
						uint64_t m1 = rr_u64(obj + 0x18);
						uint64_t m2 = rr_u64(obj + 0x20);
						if (PL(m1) && class_named(rr_u64(m1), "BattleCharacterModel")) {
							g_k_char = rr_u64(m1);
							break;
						}

						if (PL(m2) && class_named(rr_u64(m2), "BattleCharacterModel")) {
							g_k_char = rr_u64(m2);
							break;
						}
					}
				}
			}
		}

		dlog("fast entry world=0x%llX battle=0x%llX char=0x%llX",
			static_cast<unsigned long long>(g_world), static_cast<unsigned long long>(g_battle), static_cast<unsigned long long>(g_k_char));
	}

	find_heap_regions();
	dlog("regions=%d after %lu ms", g_nregions, static_cast<unsigned long>(GetTickCount() - t0));

	uint64_t ti_kc = typeinfo_class("BattleCharacterModel", nullptr);
	uint64_t raw_ti = (g_typeinfo_state > 0 && PL(g_typeinfo_base)) ? rr_u64(g_typeinfo_base + 0x8B488B0u) : 0;
	char tinm[48] = {};
	if (PL(raw_ti))
		u_class_name(raw_ti, tinm, sizeof(tinm));

	uint64_t tinsp = PL(raw_ti) ? rr_u64(raw_ti + 0x18) : 0;
	uint64_t wd = PL(g_world) ? rr_u64(g_world + RR_OFF_WEM_BATTLE_CHARS) : 0;
	int wdn = PL(wd) ? rr_i32(wd + U_DICT_COUNT) : -1;
	uint64_t wde = PL(wd) ? rr_u64(wd + U_DICT_ENTRIES) : 0;
	uint64_t wobj0 = (PL(wde) && wdn > 0) ? rr_u64(wde + U_ARR_DATA + 0x10) : 0;
	char wknm[48] = {};
	if (PL(wobj0))
		u_class_name(rr_u64(wobj0), wknm, sizeof(wknm));

	rr_trace_status("after_regions n=%d world=0x%llX kchar=0x%llX ti_st=%d ti_kc=0x%llX raw=0x%llX('%s',ns=0x%llX) wd=0x%llX(n=%d,k='%s') diag=[%s]",
		g_nregions, static_cast<unsigned long long>(g_world), static_cast<unsigned long long>(g_k_char),
		typeinfo_ready(), static_cast<unsigned long long>(ti_kc), static_cast<unsigned long long>(raw_ti), tinm,
		static_cast<unsigned long long>(tinsp), static_cast<unsigned long long>(wd), wdn, wknm, g_roots_diag);

	if (!g_k_char || !class_named(g_k_char, "BattleCharacterModel"))
		g_k_char = 0;

	if (!g_k_char)
		g_k_char = resolve_class("BattleCharacterModel");

	if (!g_k_char) {
		rr_trace_status("fail_kchar dbg=[%s] diag=[%s]", g_dbg, g_roots_diag);
		set_status("BattleCharacterModel class not found [%s]", g_dbg);
		return 0;
	}

	dlog("char=0x%llX after %lu ms", static_cast<unsigned long long>(g_k_char), static_cast<unsigned long>(GetTickCount() - t0));
	resolve_min_ts();
	if (!g_k_cam || !class_named(g_k_cam, "BattleCameraModel"))
		g_k_cam = 0;

	if (!g_k_cam)
		g_k_cam = resolve_camera_class("BattleCameraModel");

	rr_trace_status("after_classes kchar=0x%llX kcam=0x%llX world=0x%llX",
		static_cast<unsigned long long>(g_k_char), static_cast<unsigned long long>(g_k_cam), static_cast<unsigned long long>(g_world));

	entry_roots roots{};
	int entry_ok = 0;
	if (PL(g_world) && PL(g_battle) && PL(g_battle_model) && PL(g_entry_inst)) {
		roots.world = g_world;
		roots.battle = g_battle;
		roots.battle_model = g_battle_model;
		roots.camera = g_cam_obj;
		entry_ok = 1;
	} else {
		entry_ok = resolve_entry_roots(&roots);
	}

	rr_trace_status("after_roots ok=%d world=0x%llX cam=0x%llX diag=[%s]",
		entry_ok, static_cast<unsigned long long>(roots.world), static_cast<unsigned long long>(roots.camera), g_roots_diag);
	dlog("entry_roots=%d world=0x%llX battle=0x%llX after %lu ms", entry_ok,
		static_cast<unsigned long long>(roots.world), static_cast<unsigned long long>(roots.battle), static_cast<unsigned long>(GetTickCount() - t0));
	if (entry_ok) {
		g_world = roots.world;
		g_k_world = u_klass(roots.world);
		g_battle = roots.battle;
		g_battle_model = roots.battle_model;
		if (roots.camera)
			g_cam_obj = roots.camera;
	}

	if (g_k_world && !class_named(g_k_world, "WorldEntitiesModel"))
		g_k_world = 0;

	if (!g_k_world)
		g_k_world = resolve_world_class();

	dlog("world_class=0x%llX after %lu ms", static_cast<unsigned long long>(g_k_world), static_cast<unsigned long>(GetTickCount() - t0));
	if (g_k_world && !PL(g_world) && g_saved_pid == g_rr_pid && PL(g_saved_world) && rr_u64(g_saved_world) == g_k_world)
		g_world = g_saved_world;

	if (!PL(g_world) && g_k_world)
		g_world = find_world_instance();

	if (PL(g_world) && !PL(g_battle_model)) {
		uint64_t k_bm = typeinfo_class("BattleModel", nullptr);
		if (PL(k_bm)) {
			uint64_t bm = find_instance_of(k_bm, RR_OFF_BATTLE_WORLD_B, nullptr, g_world);
			if (PL(bm)) {
				g_battle_model = bm;
				uint64_t be = rr_u64(bm + RR_OFF_BATTLE_ENTITIES);
				if (PL(be) && class_named(rr_u64(be), "BattleEntitiesModel"))
					g_battle = be;

				uint64_t cam = rr_u64(bm + RR_OFF_BATTLE_CAMERA);
				if (camera_validate(cam))
					g_cam_obj = cam;
			}
		}
	}

	rr_trace_status("after_world world=0x%llX kw=0x%llX bm=0x%llX be=0x%llX cam=0x%llX",
		static_cast<unsigned long long>(g_world), static_cast<unsigned long long>(g_k_world),
		static_cast<unsigned long long>(g_battle_model), static_cast<unsigned long long>(g_battle), static_cast<unsigned long long>(g_cam_obj));
	dlog("world_instance=0x%llX after %lu ms", static_cast<unsigned long long>(g_world), static_cast<unsigned long>(GetTickCount() - t0));
	if (PL(g_world) && PL(g_battle) && rr_u64(g_battle + RR_OFF_BATTLE_WORLD) == g_world) {
		uint64_t init_views = 0;
		uint64_t init_aim = 0;
		find_updaters_from_game(g_battle, &init_views, &init_aim);
		if (PL(init_views))
			InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_views_updater), static_cast<LONG64>(init_views));

		if (PL(init_aim))
			InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&g_aim_updater), static_cast<LONG64>(init_aim));
	}

	int n = PL(g_world) ? instance_scan(g_inst_lo, g_inst_hi) : 0;
	rr_trace_status("init_done n=%d world=0x%llX cam=0x%llX diag=[%s]",
		n, static_cast<unsigned long long>(g_world), static_cast<unsigned long long>(g_cam_obj), g_roots_diag);
	dlog("instance_scan=%d after %lu ms", n, static_cast<unsigned long>(GetTickCount() - t0));
	g_last_scan = GetTickCount();
	if (n > 0 && (!g_cam_obj || !camera_validate(g_cam_obj)))
		g_cam_obj = find_camera_scan();

	runtime_save();
	dlog("init done after %lu ms", static_cast<unsigned long>(GetTickCount() - t0));
	start_workers();
	set_status("instance scan: %d characters, camera=%s", n,
		camera_near_local(g_cam_obj) == 1 ? "model" : "local");
	return n > 0;
}

int game_discovery_active() {
	return InterlockedCompareExchange(&g_worker_started, 0, 0) != 0;
}

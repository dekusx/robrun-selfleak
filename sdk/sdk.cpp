#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mem/mem.hpp"
#include "sdk/sdk.hpp"
#include "sdk/obf-map.hpp"

#define U_NAME_CACHE_SLOTS 4096
#define U_NAME_CACHE_MAX   96

struct u_name_slot {
	uint64_t klass;
	char name[U_NAME_CACHE_MAX];
};

struct chain_sym {
	char name[48];
	uint32_t base_kind;
	char base_sym[48];
	uint64_t base;
	uint32_t steps[RR_MAX_STEPS];
	int nsteps;
	int tried;
	uint64_t value;
};

static u_name_slot g_name_cache[U_NAME_CACHE_SLOTS];
static uint32_t g_name_cache_pid = 0;
static SRWLOCK g_name_cache_lock = SRWLOCK_INIT;

static chain_sym g_sym[RR_MAX_SYMBOLS];
static int g_nsym = 0;

static unsigned u_name_slot_idx(uint64_t klass) {
	uint64_t h = klass * 0x9E3779B97F4A7C15ULL;
	return static_cast<unsigned>(h >> 52) & (U_NAME_CACHE_SLOTS - 1);
}

static int u_name_cached(uint64_t klass, char* out, size_t n) {
	int hit = 0;
	AcquireSRWLockShared(&g_name_cache_lock);
	if (g_name_cache_pid == g_rr_pid) {
		unsigned slot = u_name_slot_idx(klass);
		for (unsigned i = 0; i < 4; ++i) {
			const u_name_slot* s = &g_name_cache[(slot + i) & (U_NAME_CACHE_SLOTS - 1)];
			if (s->klass == klass && s->name[0]) {
				size_t k = 0;
				while (s->name[k] && k + 1 < n) {
					out[k] = s->name[k];
					++k;
				}

				out[k] = 0;
				hit = 1;
				break;
			}
		}
	}

	ReleaseSRWLockShared(&g_name_cache_lock);
	return hit;
}

static void u_name_store(uint64_t klass, const char* name) {
	size_t len = strlen(name);
	if (!len || len >= U_NAME_CACHE_MAX)
		return;

	AcquireSRWLockExclusive(&g_name_cache_lock);
	if (g_name_cache_pid != g_rr_pid) {
		memset(g_name_cache, 0, sizeof(g_name_cache));
		g_name_cache_pid = g_rr_pid;
	}

	unsigned slot = u_name_slot_idx(klass);
	unsigned pick = 0;
	for (unsigned i = 0; i < 4; ++i) {
		unsigned at = (slot + i) & (U_NAME_CACHE_SLOTS - 1);
		if (g_name_cache[at].klass == klass || !g_name_cache[at].klass) {
			pick = at;
			break;
		}

		if (i == 0)
			pick = at;
	}

	g_name_cache[pick].klass = klass;
	memcpy(g_name_cache[pick].name, name, len + 1);
	ReleaseSRWLockExclusive(&g_name_cache_lock);
}

int u_valid(uint64_t p) {
	return PL(p) && (p & 7) == 0 ? 1 : PL(p);
}

uint64_t u_klass(uint64_t obj) {
	if (!PL(obj))
		return 0;

	uint64_t k = rr_u64(obj);
	return PL(k) ? k : 0;
}

int u_class_name(uint64_t klass, char* out, size_t n) {
	if (!out || n == 0)
		return 0;

	out[0] = 0;
	if (!PL(klass))
		return 0;

	if (u_name_cached(klass, out, n))
		return 1;

	uint64_t namep = rr_u64(klass + U_CLASS_NAME);
	if (!PL(namep))
		return 0;

	char tmp[160];
	size_t got_len = 0;
	int terminated = 0;
	while (got_len + 1 < sizeof(tmp)) {
		uint64_t cur = namep + got_len;
		size_t page_left = 0x1000 - static_cast<size_t>(cur & 0xFFF);
		size_t want = sizeof(tmp) - 1 - got_len;
		if (want > page_left)
			want = page_left;

		if (want == 0)
			break;

		if (!rr_read(cur, tmp + got_len, want))
			break;

		size_t j = 0;
		while (j < want && tmp[got_len + j])
			++j;

		got_len += j;
		if (j < want) {
			terminated = 1;
			break;
		}
	}

	if (got_len == 0 || !terminated)
		return 0;

	tmp[got_len] = 0;
	size_t i = 0;
	while (i + 1 < n && tmp[i]) {
		out[i] = tmp[i];
		i++;
	}

	out[i] = 0;
	if (i > 0)
		u_name_store(klass, tmp);

	return i > 0;
}

int u_is(uint64_t obj, const char* qualified) {
	uint64_t k = u_klass(obj);
	if (!k || !qualified)
		return 0;

	char name[160];
	if (!u_class_name(k, name, sizeof(name)))
		return 0;

	const char* dot = strrchr(qualified, '.');
	if (dot) {
		if (rr_obf_match(name, dot + 1))
			return 1;
	}

	if (rr_obf_match(name, qualified))
		return 1;

	return 0;
}

uint64_t u_static_fields(uint64_t klass) {
	if (!PL(klass))
		return 0;

	uint64_t sf = rr_u64(klass + U_CLASS_STATIC);
	return PL(sf) ? sf : 0;
}

int u_string(uint64_t str, char* out, size_t n) {
	if (!out || n == 0)
		return 0;

	out[0] = 0;
	if (!PL(str))
		return 0;

	int32_t len = rr_i32(str + U_STR_LEN);
	if (len <= 0 || len > 4096)
		return 0;

	wchar_t wbuf[1025];
	if (len > 1024)
		len = 1024;

	if (!rr_read(str + U_STR_CHARS, wbuf, static_cast<size_t>(len) * 2))
		return 0;

	wbuf[len] = 0;
	int written = WideCharToMultiByte(CP_UTF8, 0, wbuf, len, out, static_cast<int>(n) - 1, nullptr, nullptr);
	if (written <= 0) {
		out[0] = 0;
		return 0;
	}

	out[written < static_cast<int>(n) - 1 ? written : static_cast<int>(n) - 1] = 0;
	return written;
}

uint64_t u_chain(uint64_t base, const uint32_t* offsets, int count) {
	uint64_t p = base;
	for (int i = 0; i < count; i++) {
		if (!PL(p))
			return 0;

		uint64_t v = rr_u64(p + offsets[i]);
		if (!PL(v))
			return 0;

		p = v;
	}

	return p;
}

int u_list(uint64_t list, uint64_t* data) {
	if (data)
		*data = 0;

	if (!PL(list))
		return 0;

	uint64_t items = rr_u64(list + U_LIST_ITEMS);
	int32_t size = rr_i32(list + U_LIST_SIZE);
	if (!PL(items) || size <= 0 || size > 100000)
		return 0;

	if (data)
		*data = items + U_ARR_DATA;

	return size;
}

int u_array(uint64_t arr, uint64_t* data) {
	if (data)
		*data = 0;

	if (!PL(arr))
		return 0;

	int32_t len = rr_i32(arr + U_ARR_LEN);
	if (len <= 0 || len > 100000)
		return 0;

	if (data)
		*data = arr + U_ARR_DATA;

	return len;
}

int u_dict(uint64_t dict, int* count, uint64_t* entries, int* stride_hint) {
	if (count)
		*count = 0;

	if (entries)
		*entries = 0;

	if (!PL(dict))
		return 0;

	int32_t n = rr_i32(dict + U_DICT_COUNT);
	uint64_t ent = rr_u64(dict + U_DICT_ENTRIES);
	if (n <= 0 || n > 100000 || !PL(ent))
		return 0;

	if (count)
		*count = n;

	if (entries)
		*entries = ent + U_ARR_DATA;

	if (stride_hint)
		*stride_hint = 0x18;

	return n;
}

int u_dict_value_offset(uint64_t dict, const char* want_class, int samples) {
	int n = 0;
	uint64_t ent = 0;
	if (!u_dict(dict, &n, &ent, nullptr))
		return -1;

	if (n > samples)
		n = samples;

	static const int strides[] = { 0x18, 0x20, 0x10, 0x28 };
	for (int s = 0; s < static_cast<int>(sizeof(strides) / sizeof(strides[0])); s++) {
		int stride = strides[s];
		for (uint32_t voff = 8; voff + 8 <= static_cast<uint32_t>(stride); voff += 8) {
			int good = 0;
			int tested = 0;
			for (int i = 0; i < n; i++) {
				uint64_t e = ent + static_cast<uint64_t>(i) * stride;
				uint64_t v = rr_u64(e + voff);
				if (!PL(v))
					continue;

				tested++;
				if (u_is(v, want_class))
					good++;
			}

			if (tested >= (n < 3 ? n : 3) && good == tested && good > 0)
				return static_cast<int>(voff);
		}
	}

	return -1;
}

int u_find_float(uint64_t obj, uint32_t start, uint32_t end, float lo, float hi) {
	if (!PL(obj))
		return -1;

	for (uint32_t off = start; off + 4 <= end; off += 4) {
		float v = rr_f32(obj + off);
		if (!g_mem_ok)
			continue;

		if (v >= lo && v <= hi)
			return static_cast<int>(off);
	}

	return -1;
}

static void trim_ws(char* s) {
	char* p = s;
	while (*p && isspace(static_cast<unsigned char>(*p)))
		p++;

	if (p != s)
		memmove(s, p, strlen(p) + 1);

	size_t n = strlen(s);
	while (n && isspace(static_cast<unsigned char>(s[n - 1])))
		s[--n] = 0;
}

static int find_sym(const char* n) {
	for (int i = 0; i < g_nsym; i++) {
		if (!_stricmp(g_sym[i].name, n))
			return i;
	}

	return -1;
}

int chain_load(const char* path) {
	FILE* f = fopen(path, "r");
	if (!f)
		return 0;

	char line[512];
	while (fgets(line, sizeof(line), f) && g_nsym < RR_MAX_SYMBOLS) {
		char* hash = strchr(line, '#');
		if (hash)
			*hash = 0;

		char* semi = strchr(line, ';');
		if (semi)
			*semi = 0;

		trim_ws(line);
		if (!line[0])
			continue;

		char* eq = strchr(line, '=');
		if (!eq)
			continue;

		*eq = 0;
		char name[48];
		snprintf(name, sizeof(name), "%s", line);
		trim_ws(name);

		char* expr = eq + 1;
		trim_ws(expr);

		chain_sym s{};
		snprintf(s.name, sizeof(s.name), "%s", name);

		char token[64];
		int ti = 0;
		char* p = expr;
		while (*p && *p != '+' && ti < static_cast<int>(sizeof(token)) - 1)
			token[ti++] = *p++;

		token[ti] = 0;
		trim_ws(token);

		if (!_stricmp(token, "GameAssembly.dll")) {
			s.base_kind = 0;
		} else if (!_stricmp(token, "ROB RUN.exe") || !_stricmp(token, "main")) {
			s.base_kind = 1;
			s.base = 0;
		} else if (isdigit(static_cast<unsigned char>(token[0])) || (token[0] == '0' && (token[1] == 'x' || token[1] == 'X'))) {
			s.base_kind = 2;
			s.base = strtoull(token, nullptr, 0);
		} else {
			s.base_kind = 3;
			snprintf(s.base_sym, sizeof(s.base_sym), "%s", token);
		}

		while (*p == '+') {
			p++;
			char* end = nullptr;
			unsigned long long v = strtoull(p, &end, 0);
			if (end == p)
				break;

			p = end;
			while (*p && isspace(static_cast<unsigned char>(*p)))
				p++;

			if (s.nsteps < RR_MAX_STEPS)
				s.steps[s.nsteps++] = static_cast<uint32_t>(v);
		}

		int idx = find_sym(name);
		if (idx >= 0)
			g_sym[idx] = s;
		else
			g_sym[g_nsym++] = s;
	}

	fclose(f);
	return g_nsym;
}

static uint64_t eval_sym(int idx, int depth) {
	if (idx < 0 || idx >= g_nsym || depth > 8)
		return 0;

	chain_sym* s = &g_sym[idx];
	if (s->tried)
		return s->value;

	s->tried = 1;
	s->value = 0;

	uint64_t p = 0;
	switch (s->base_kind) {
	case 0: {
		uint64_t mod = 0;
		if (!rr_module("GameAssembly.dll", &mod, nullptr) || !mod)
			return (s->value = 0);

		p = mod;
		if (s->nsteps > 0) {
			p += s->steps[0];
			for (int i = 1; i < s->nsteps; i++) {
				uint64_t v = rr_u64(p + s->steps[i]);
				if (!PL(v))
					return (s->value = 0);

				p = v;
			}
		}

		return (s->value = p);
	}
	case 1:
		p = rr_image_base();
		if (!p)
			return (s->value = 0);

		for (int i = 0; i < s->nsteps; i++) {
			uint64_t v = rr_u64(p + s->steps[i]);
			if (!PL(v))
				return (s->value = 0);

			p = v;
		}

		return (s->value = p);
	case 2:
		p = s->base;
		for (int i = 0; i < s->nsteps; i++) {
			uint64_t v = rr_u64(p + s->steps[i]);
			if (!PL(v))
				return (s->value = 0);

			p = v;
		}

		return (s->value = p);
	default: {
		int bi = find_sym(s->base_sym);
		if (bi < 0)
			return (s->value = 0);

		p = eval_sym(bi, depth + 1);
		if (!PL(p))
			return (s->value = 0);

		for (int i = 0; i < s->nsteps; i++) {
			uint64_t v = rr_u64(p + s->steps[i]);
			if (!PL(v))
				return (s->value = 0);

			p = v;
		}

		return (s->value = p);
	}
	}
}

uint64_t chain_addr(const char* name) {
	int i = find_sym(name);
	return i < 0 ? 0 : eval_sym(i, 0);
}

int chain_defined(const char* name) {
	return find_sym(name) >= 0;
}

int chain_count() {
	return g_nsym;
}

const char* chain_name(int index) {
	static const char k_empty = 0;
	return (index >= 0 && index < g_nsym) ? g_sym[index].name : &k_empty;
}

uint64_t chain_value(int index) {
	return (index >= 0 && index < g_nsym) ? eval_sym(index, 0) : 0;
}

int chain_sweep_ptr(uint64_t obj, uint32_t start, uint32_t end, const char* want_class, uint64_t* hits, int max) {
	int n = 0;
	if (!PL(obj) || !want_class || max <= 0)
		return 0;

	for (uint32_t off = start; off + 8 <= end; off += 8) {
		uint64_t v = rr_u64(obj + off);
		if (!PL(v))
			continue;

		if (u_is(v, want_class)) {
			if (n < max)
				hits[n] = v;

			n++;
			if (n >= max)
				break;
		}
	}

	return n;
}

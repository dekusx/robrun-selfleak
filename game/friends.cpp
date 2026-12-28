#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "game/friends.hpp"

static rr_friend g_friends[RR_FRIENDS_MAX];
static int g_count = 0;
static CRITICAL_SECTION g_cs;
static int g_ready = 0;

static int friends_path(wchar_t* path, size_t capacity) {
	DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(capacity));
	if (!length || length >= capacity)
		return 0;

	wchar_t* slash = wcsrchr(path, L'\\');
	if (!slash)
		return 0;

	slash[1] = 0;
	if (wcslen(path) + 12 >= capacity)
		return 0;

	wcscat(path, L"friends.cfg");
	return 1;
}

static void trim(char* s) {
	size_t n = strlen(s);
	while (n && (s[n - 1] == '\r' || s[n - 1] == '\n' || s[n - 1] == ' ' || s[n - 1] == '\t'))
		s[--n] = 0;

	while (*s == ' ' || *s == '\t')
		memmove(s, s + 1, strlen(s));
}

static int find_index(long long id) {
	for (int i = 0; i < g_count; ++i) {
		if (g_friends[i].id == id)
			return i;
	}

	return -1;
}

static int save_locked() {
	wchar_t path[MAX_PATH];
	if (!friends_path(path, MAX_PATH))
		return 0;

	FILE* f = _wfopen(path, L"wb");
	if (!f)
		return 0;

	for (int i = 0; i < g_count; ++i)
		fprintf(f, "%lld\t%s\n", g_friends[i].id, g_friends[i].label);

	fclose(f);
	return 1;
}

static void load_locked() {
	wchar_t path[MAX_PATH];
	char line[256];
	g_count = 0;
	if (!friends_path(path, MAX_PATH))
		return;

	FILE* f = _wfopen(path, L"rb");
	if (!f)
		return;

	while (g_count < RR_FRIENDS_MAX && fgets(line, sizeof(line), f)) {
		trim(line);
		if (!line[0])
			continue;

		char* end = nullptr;
		long long id = strtoll(line, &end, 10);
		if (id <= 0 || end == line || (*end && *end != '\t' && *end != ' ') || find_index(id) >= 0)
			continue;

		while (*end == '\t' || *end == ' ')
			++end;

		g_friends[g_count].id = id;
		snprintf(g_friends[g_count].label, RR_FRIEND_NAME_MAX, "%s", end);
		trim(g_friends[g_count].label);
		++g_count;
	}

	fclose(f);
}

void rr_friends_init() {
	if (g_ready)
		return;

	InitializeCriticalSection(&g_cs);
	g_ready = 1;
	EnterCriticalSection(&g_cs);
	load_locked();
	LeaveCriticalSection(&g_cs);
}

int rr_friends_count() {
	if (!g_ready)
		return 0;

	EnterCriticalSection(&g_cs);
	int n = g_count;
	LeaveCriticalSection(&g_cs);
	return n;
}

int rr_friends_get(int index, rr_friend* out) {
	if (!g_ready || !out)
		return 0;

	int ok = 0;
	EnterCriticalSection(&g_cs);
	if (index >= 0 && index < g_count) {
		*out = g_friends[index];
		ok = 1;
	}

	LeaveCriticalSection(&g_cs);
	if (!ok)
		memset(out, 0, sizeof(*out));

	return ok;
}

int rr_friends_is(long long id) {
	if (!g_ready || id <= 0)
		return 0;

	EnterCriticalSection(&g_cs);
	int hit = find_index(id) >= 0;
	LeaveCriticalSection(&g_cs);
	return hit;
}

int rr_friends_label(long long id, char* out, size_t capacity) {
	if (out && capacity)
		out[0] = 0;

	if (!g_ready || id <= 0)
		return 0;

	int hit = 0;
	EnterCriticalSection(&g_cs);
	int i = find_index(id);
	if (i >= 0) {
		if (out && capacity)
			snprintf(out, capacity, "%s", g_friends[i].label);

		hit = 1;
	}

	LeaveCriticalSection(&g_cs);
	return hit;
}

int rr_friends_add(long long id, const char* label) {
	if (!g_ready || id <= 0)
		return 0;

	char clean[RR_FRIEND_NAME_MAX];
	snprintf(clean, sizeof(clean), "%s", label ? label : "");
	trim(clean);

	int added = 0;
	EnterCriticalSection(&g_cs);
	if (find_index(id) < 0 && g_count < RR_FRIENDS_MAX) {
		g_friends[g_count].id = id;
		snprintf(g_friends[g_count].label, RR_FRIEND_NAME_MAX, "%s", clean);
		++g_count;
		save_locked();
		added = 1;
	}

	LeaveCriticalSection(&g_cs);
	return added;
}

int rr_friends_set_label(long long id, const char* label) {
	if (!g_ready || id <= 0 || !label)
		return 0;

	char clean[RR_FRIEND_NAME_MAX];
	snprintf(clean, sizeof(clean), "%s", label);
	trim(clean);

	int changed = 0;
	EnterCriticalSection(&g_cs);
	int i = find_index(id);
	if (i >= 0 && strcmp(g_friends[i].label, clean) != 0) {
		snprintf(g_friends[i].label, RR_FRIEND_NAME_MAX, "%s", clean);
		save_locked();
		changed = 1;
	}

	LeaveCriticalSection(&g_cs);
	return changed;
}

int rr_friends_remove(long long id) {
	if (!g_ready || id <= 0)
		return 0;

	int removed = 0;
	EnterCriticalSection(&g_cs);
	int i = find_index(id);
	if (i >= 0) {
		memmove(&g_friends[i], &g_friends[i + 1], sizeof(g_friends[0]) * static_cast<size_t>(g_count - i - 1));
		--g_count;
		save_locked();
		removed = 1;
	}

	LeaveCriticalSection(&g_cs);
	return removed;
}

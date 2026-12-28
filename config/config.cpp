#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "config/config.hpp"

#define CFG_TEXT_MAX 16384

struct cfg_int {
	const char* key;
	size_t offset;
	int minimum;
	int maximum;
};

#define CFG_FIELD(field, initial, minimum, maximum) { #field, offsetof(br_config, field), minimum, maximum },
static const cfg_int g_cfg_ints[] = { BR_SETTINGS(CFG_FIELD) };
#undef CFG_FIELD

br_config g_cfg{};
char g_cfg_error[128];

static volatile LONG g_cfg_inited = 0;

void config_init() {
	if (InterlockedCompareExchange(&g_cfg_inited, 1, 0) != 0)
		return;

	memset(&g_cfg, 0, sizeof(g_cfg));
	g_cfg.magic = BR_MAGIC;
	g_cfg.version = BR_VERSION;
#define BR_DEFAULT(field, initial, minimum, maximum) g_cfg.field = initial;
	BR_SETTINGS(BR_DEFAULT)
#undef BR_DEFAULT
	g_cfg.menu_open = 1;

	static const unsigned char pal[BR_COLOR_COUNT][3] = {
		{ 86, 168, 255 }, { 255, 86, 86 }, { 120, 255, 140 }, { 86, 255, 246 },
		{ 158, 158, 158 }, { 255, 255, 255 }, { 255, 255, 255 }, { 255, 255, 255 },
		{ 255, 255, 255 }, { 255, 255, 255 }, { 255, 255, 255 }, { 120, 255, 140 },
		{ 255, 176, 66 }, { 139, 92, 246 }, { 220, 220, 220 },
		{ 120, 255, 140 }, { 255, 86, 86 }, { 255, 255, 255 }, { 255, 140, 80 },
		{ 255, 255, 255 }, { 124, 92, 252 }, { 255, 86, 86 }, { 10, 10, 10 },
		{ 66, 245, 132 }, { 245, 135, 66 }, { 245, 66, 66 }, { 80, 80, 80 },
		{ 85, 128, 200 }, { 69, 102, 157 }, { 45, 62, 92 }, { 80, 80, 80 },
		{ 220, 170, 110 }, { 200, 200, 200 },
		{ 218, 153, 255 }, { 86, 255, 246 }, { 90, 170, 255 }, { 255, 86, 86 }, { 220, 220, 220 }, { 200, 230, 200 },
		{ 90, 240, 170 },
		{ 255, 150, 60 }, { 105, 178, 255 }, { 200, 200, 200 }, { 255, 190, 92 }, { 255, 150, 60 }, { 111, 232, 145 }, { 111, 232, 145 },
		{ 255, 86, 86 }, { 185, 166, 255 }, { 154, 154, 163 }, { 255, 214, 110 }, { 255, 214, 110 }, { 255, 214, 110 },
		{ 255, 96, 176 },
		{ 168, 168, 178 }, { 168, 168, 178 }, { 168, 168, 178 }, { 168, 168, 178 },
		{ 255, 214, 110 },
	};

	for (int i = 0; i < BR_COLOR_COUNT; i++) {
		g_cfg.color[i].rgb[0] = pal[i][0];
		g_cfg.color[i].rgb[1] = pal[i][1];
		g_cfg.color[i].rgb[2] = pal[i][2];
	}
}

int config_set(br_config* config, const char* key, int value) {
	for (size_t i = 0; i < sizeof(g_cfg_ints) / sizeof(g_cfg_ints[0]); ++i) {
		const cfg_int* field = &g_cfg_ints[i];
		if (strcmp(key, field->key) != 0)
			continue;

		if (value < field->minimum)
			value = field->minimum;

		if (value > field->maximum)
			value = field->maximum;

		*reinterpret_cast<int*>(reinterpret_cast<char*>(config) + field->offset) = value;
		return 1;
	}

	return 0;
}

static int cfg_ensure_sub(wchar_t* path, size_t capacity, const wchar_t* sub) {
	size_t len = wcslen(path);
	if (len == 0 || len + 1 + wcslen(sub) + 1 >= capacity)
		return 0;

	if (path[len - 1] != L'\\') {
		path[len++] = L'\\';
		path[len] = 0;
	}

	if (wcscat_s(path, capacity, sub) != 0)
		return 0;

	DWORD attr = GetFileAttributesW(path);
	if (attr != INVALID_FILE_ATTRIBUTES)
		return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;

	return CreateDirectoryW(path, nullptr) != FALSE;
}

static int cfg_dir_writable(const wchar_t* dir) {
	wchar_t probe[MAX_PATH];
	if (swprintf_s(probe, _countof(probe), L"%ls\\.__rr_wtest_%lu.tmp", dir, GetCurrentProcessId()) < 0)
		return 0;

	FILE* f = _wfopen(probe, L"w");
	if (!f)
		return 0;

	fclose(f);
	DeleteFileW(probe);
	return 1;
}

static int cfg_legacy_path(wchar_t* path, size_t capacity) {
	DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(capacity));
	if (!length || length >= capacity)
		return 0;

	wchar_t* slash = wcsrchr(path, L'\\');
	if (!slash)
		return 0;

	size_t prefix = static_cast<size_t>(slash + 1 - path);
	return wcscpy_s(path + prefix, capacity - prefix, L"CoreRR.cfg") == 0;
}

static int cfg_dir(wchar_t* out, size_t capacity) {
	wchar_t base[MAX_PATH];
	DWORD length = GetModuleFileNameW(nullptr, base, static_cast<DWORD>(capacity));
	if (length > 0 && length < capacity) {
		if (wchar_t* slash = wcsrchr(base, L'\\')) {
			*slash = 0;
			if (cfg_ensure_sub(base, _countof(base), L"configs") && cfg_dir_writable(base))
				return wcscpy_s(out, capacity, base) == 0;
		}
	}

	wchar_t local[MAX_PATH]{};
	DWORD got = GetEnvironmentVariableW(L"LOCALAPPDATA", local, _countof(local));
	if (got > 0 && got < _countof(local)) {
		if (cfg_ensure_sub(local, _countof(local), L"RobRun") &&
			cfg_ensure_sub(local, _countof(local), L"configs") &&
			cfg_dir_writable(local)) {
			return wcscpy_s(out, capacity, local) == 0;
		}
	}

	return 0;
}

static int cfg_sanitize_name(const char* raw, char* clean, size_t cap) {
	if (!raw || !clean || cap < 4)
		return 0;

	while (*raw == ' ' || *raw == '\t')
		++raw;

	size_t len = strlen(raw);
	while (len > 0 && (raw[len - 1] == ' ' || raw[len - 1] == '\t' || raw[len - 1] == '.'))
		--len;

	if (len == 0 || len > 60 || len >= cap)
		return 0;

	for (size_t i = 0; i < len; ++i) {
		unsigned char c = static_cast<unsigned char>(raw[i]);
		if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' ||
			c == '/' || c == '\\' || c == '|' || c == '?' || c == '*')
			return 0;

		clean[i] = static_cast<char>(c);
	}
	clean[len] = 0;

	if (!strcmp(clean, ".") || !strcmp(clean, ".."))
		return 0;

	auto is_reserved = [](const char* s) -> bool {
		const char* r[] = { "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9" };
		for (const char* x : r) {
			if (_stricmp(s, x) == 0)
				return true;
		}
		return false;
	};
	if (is_reserved(clean))
		return 0;

	return 1;
}

static int cfg_named_path(const char* name, wchar_t* path, size_t capacity) {
	char clean[BR_CFG_NAME_MAX]{};
	if (!cfg_sanitize_name(name, clean, sizeof(clean)))
		return 0;

	wchar_t dir[MAX_PATH]{};
	if (!cfg_dir(dir, _countof(dir)))
		return 0;

	wchar_t wname[BR_CFG_NAME_MAX]{};
	if (MultiByteToWideChar(CP_UTF8, 0, clean, -1, wname, _countof(wname)) <= 0)
		return 0;

	return swprintf_s(path, capacity, L"%ls\\%ls.cfg", dir, wname) > 0;
}

static int cfg_path(wchar_t* path, size_t capacity) {
	return cfg_legacy_path(path, capacity);
}

static int cfg_write_text_meta(char* out, size_t capacity, const br_config* b, const char* name, int icon, const char* date) {
	int n = snprintf(out, capacity,
		"# CoreRR settings\n# meta_name=%s\n# meta_icon=%d\n# meta_date=%s\ndefaults_rev=%d\n",
		name ? name : "CoreRR",
		icon,
		(date && date[0]) ? date : "Saved",
		BR_DEFAULTS_REV);
	if (n < 0 || static_cast<size_t>(n) >= capacity)
		return 0;

	size_t used = static_cast<size_t>(n);
	for (size_t i = 0; i < sizeof(g_cfg_ints) / sizeof(g_cfg_ints[0]); ++i) {
		const cfg_int* field = &g_cfg_ints[i];
		int value = *reinterpret_cast<const int*>(reinterpret_cast<const char*>(b) + field->offset);
		n = snprintf(out + used, capacity - used, "%s=%d\n", field->key, value);
		if (n < 0 || static_cast<size_t>(n) >= capacity - used)
			return 0;

		used += static_cast<size_t>(n);
	}

	for (int i = 0; i < BR_COLOR_COUNT; ++i) {
		n = snprintf(out + used, capacity - used, "color%d=%u,%u,%u,0\n", i, static_cast<unsigned>(b->color[i].rgb[0]), static_cast<unsigned>(b->color[i].rgb[1]), static_cast<unsigned>(b->color[i].rgb[2]));
		if (n < 0 || static_cast<size_t>(n) >= capacity - used)
			return 0;

		used += static_cast<size_t>(n);
	}

	return 1;
}

static int cfg_write_text(char* out, size_t capacity, const br_config* b) {
	return cfg_write_text_meta(out, capacity, b, "CoreRR", 0, "Local");
}

static int cfg_save_at_meta(const wchar_t* path, const br_config* b, const char* name, int icon, const char* date) {
	char text[CFG_TEXT_MAX];
	if (!cfg_write_text_meta(text, sizeof(text), b, name, icon, date))
		return 0;

	wchar_t temp[MAX_PATH + 20];
	if (swprintf_s(temp, _countof(temp), L"%ls.%lu.tmp", path, GetCurrentProcessId()) < 0)
		return 0;

	FILE* f = _wfopen(temp, L"w");
	if (!f)
		return 0;

	int ok = fputs(text, f) >= 0 && !ferror(f);
	if (fclose(f) != 0)
		ok = 0;

	if (ok && MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
		return 1;

	DeleteFileW(temp);
	return 0;
}

static int cfg_save_at(const wchar_t* path, const br_config* b) {
	return cfg_save_at_meta(path, b, "CoreRR", 0, "Local");
}

static int cfg_parse_text(const char* text, br_config* b) {
	br_config loaded = *b;
	int legacy_visible = -1;
	int legacy_head = -1;
	int have_los = 0;
	int have_bone = 0;
	int defaults_rev = 0;
	const char* cursor = text;
	char line[256];

	while (*cursor) {
		size_t length = strcspn(cursor, "\r\n");
		size_t copy = length < sizeof(line) - 1 ? length : sizeof(line) - 1;
		memcpy(line, cursor, copy);
		line[copy] = 0;
		cursor += length;
		while (*cursor == '\r' || *cursor == '\n')
			++cursor;

		if (!line[0] || line[0] == '#')
			continue;

		char* value = strchr(line, '=');
		if (!value)
			continue;

		*value++ = 0;
		if (!strncmp(line, "color", 5)) {
			char* end = nullptr;
			long index = strtol(line + 5, &end, 10);
			int red = 0;
			int green = 0;
			int blue = 0;
			if (end != line + 5 && !*end && index >= 0 && index < BR_COLOR_COUNT && sscanf(value, "%d,%d,%d", &red, &green, &blue) == 3 && static_cast<unsigned>(red) <= 255 && static_cast<unsigned>(green) <= 255 && static_cast<unsigned>(blue) <= 255) {
				loaded.color[index].rgb[0] = static_cast<unsigned char>(red);
				loaded.color[index].rgb[1] = static_cast<unsigned char>(green);
				loaded.color[index].rgb[2] = static_cast<unsigned char>(blue);
			}

			continue;
		}

		char* end = nullptr;
		long number = strtol(value, &end, 10);
		if (end == value || *end)
			continue;

		if (!strcmp(line, "aa_visible") && (number == 0 || number == 1))
			legacy_visible = static_cast<int>(number);
		else if (!strcmp(line, "aa_head") && (number == 0 || number == 1))
			legacy_head = static_cast<int>(number);
		else if (!strcmp(line, "defaults_rev"))
			defaults_rev = static_cast<int>(number);
		else if (config_set(&loaded, line, static_cast<int>(number))) {
			if (!strcmp(line, "aa_los_on"))
				have_los = 1;

			if (!strcmp(line, "aa_bone"))
				have_bone = 1;
		}
	}

	if (!have_los && legacy_visible >= 0)
		loaded.aa_los_on = legacy_visible;

	if (!have_bone && legacy_head >= 0)
		loaded.aa_bone = legacy_head ? 0 : 1;

	if (defaults_rev < BR_DEFAULTS_REV) {
		loaded.enabled = loaded.cham_on = loaded.radar_on = loaded.aa_on = loaded.sa_on = loaded.tb_on = 0;
		loaded.fc_on = loaded.sp_on = loaded.sk_on = loaded.sk_weapon_on = 0;
		loaded.os_on = 0;
	}

#define BR_APPLY(field, initial, minimum, maximum) b->field = loaded.field;
	BR_SETTINGS(BR_APPLY)
#undef BR_APPLY
	memcpy(b->color, loaded.color, sizeof(b->color));
	return 1;
}

static int cfg_load_at(const wchar_t* path, br_config* b) {
	FILE* f = _wfopen(path, L"r");
	if (!f)
		return 0;

	char text[CFG_TEXT_MAX];
	size_t length = fread(text, 1, sizeof(text) - 1, f);
	int ok = !ferror(f);
	fclose(f);
	text[length] = 0;
	return ok && cfg_parse_text(text, b);
}

static void cfg_set_error(const char* text) {
	snprintf(g_cfg_error, sizeof(g_cfg_error), "%s", text);
}

static void cfg_today_str(char* out, size_t cap) {
	SYSTEMTIME st{};
	GetLocalTime(&st);
	snprintf(out, cap, "%04u.%02u.%02u",
		static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth), static_cast<unsigned>(st.wDay));
}

static void cfg_filetime_date(const FILETIME* ft, char* out, size_t cap) {
	FILETIME lft{};
	SYSTEMTIME st{};
	if (ft && FileTimeToLocalFileTime(ft, &lft) && FileTimeToSystemTime(&lft, &st)) {
		snprintf(out, cap, "%04u.%02u.%02u",
			static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth), static_cast<unsigned>(st.wDay));
	} else {
		cfg_today_str(out, cap);
	}
}

static void cfg_read_meta(const wchar_t* path, const WIN32_FIND_DATAW* fd, br_config_meta* meta) {
	char fallback_name[BR_CFG_NAME_MAX]{};
	wchar_t stem[MAX_PATH]{};
	wcscpy_s(stem, fd->cFileName);
	size_t wlen = wcslen(stem);
	if (wlen > 4 && _wcsicmp(stem + wlen - 4, L".cfg") == 0)
		stem[wlen - 4] = 0;
	WideCharToMultiByte(CP_UTF8, 0, stem, -1, fallback_name, sizeof(fallback_name), nullptr, nullptr);

	snprintf(meta->name, sizeof(meta->name), "%s", fallback_name);
	cfg_filetime_date(&fd->ftLastWriteTime, meta->date, sizeof(meta->date));
	meta->icon = 0;

	FILE* f = _wfopen(path, L"r");
	if (!f)
		return;

	char buf[1024]{};
	size_t got = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	buf[got] = 0;

	const char* cur = buf;
	while (*cur) {
		size_t len = strcspn(cur, "\r\n");
		char line[256];
		size_t copy = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
		memcpy(line, cur, copy);
		line[copy] = 0;
		cur += len;
		while (*cur == '\r' || *cur == '\n')
			++cur;

		if (line[0] != '#')
			break;

		if (!strncmp(line, "# meta_name=", 12)) {
			char clean[BR_CFG_NAME_MAX]{};
			if (cfg_sanitize_name(line + 12, clean, sizeof(clean)))
				snprintf(meta->name, sizeof(meta->name), "%s", clean);
		} else if (!strncmp(line, "# meta_icon=", 12)) {
			int iv = atoi(line + 12);
			meta->icon = (iv >= 0 && iv < 18) ? iv : 0;
		} else if (!strncmp(line, "# meta_date=", 12)) {
			if (line[12])
				snprintf(meta->date, sizeof(meta->date), "%s", line + 12);
		}
	}
}

int config_list(br_config_meta* out, int max_count, int* out_count) {
	config_init();
	if (out_count)
		*out_count = 0;
	if (!out || max_count <= 0)
		return 0;

	wchar_t dir[MAX_PATH]{};
	if (!cfg_dir(dir, _countof(dir))) {
		cfg_set_error("Could not access config directory");
		return 0;
	}

	// Preserve any existing single-file CoreRR.cfg by importing it once into configs/CoreRR.cfg
	wchar_t legacy[MAX_PATH]{};
	wchar_t imported[MAX_PATH]{};
	if (cfg_legacy_path(legacy, _countof(legacy)) &&
		GetFileAttributesW(legacy) != INVALID_FILE_ATTRIBUTES &&
		swprintf_s(imported, _countof(imported), L"%ls\\CoreRR.cfg", dir) > 0 &&
		GetFileAttributesW(imported) == INVALID_FILE_ATTRIBUTES) {
		(void)CopyFileW(legacy, imported, TRUE);
	}

	wchar_t pattern[MAX_PATH]{};
	if (swprintf_s(pattern, _countof(pattern), L"%ls\\*.cfg", dir) <= 0)
		return 0;

	WIN32_FIND_DATAW fd{};
	HANDLE find = FindFirstFileW(pattern, &fd);
	if (find == INVALID_HANDLE_VALUE) {
		g_cfg_error[0] = 0;
		return 1;
	}

	struct item {
		br_config_meta meta;
		FILETIME mtime;
	};
	item items[BR_CFG_MAX]{};
	int n = 0;

	do {
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;

		wchar_t full[MAX_PATH]{};
		if (swprintf_s(full, _countof(full), L"%ls\\%ls", dir, fd.cFileName) <= 0)
			continue;

		if (n < BR_CFG_MAX && n < max_count) {
			cfg_read_meta(full, &fd, &items[n].meta);
			items[n].mtime = fd.ftLastWriteTime;
			++n;
		}
	} while (FindNextFileW(find, &fd));

	FindClose(find);

	for (int i = 0; i < n; ++i) {
		for (int j = i + 1; j < n; ++j) {
			ULARGE_INTEGER ti{}, tj{};
			ti.LowPart = items[i].mtime.dwLowDateTime;
			ti.HighPart = items[i].mtime.dwHighDateTime;
			tj.LowPart = items[j].mtime.dwLowDateTime;
			tj.HighPart = items[j].mtime.dwHighDateTime;
			if (tj.QuadPart > ti.QuadPart) {
				item tmp = items[i];
				items[i] = items[j];
				items[j] = tmp;
			}
		}
		out[i] = items[i].meta;
	}

	if (out_count)
		*out_count = n;
	g_cfg_error[0] = 0;
	return 1;
}

int config_save_named(const char* name, int icon) {
	config_init();
	char clean[BR_CFG_NAME_MAX]{};
	if (!cfg_sanitize_name(name, clean, sizeof(clean))) {
		cfg_set_error("Invalid config name");
		return 0;
	}

	wchar_t path[MAX_PATH]{};
	if (!cfg_named_path(clean, path, _countof(path))) {
		cfg_set_error("Could not resolve config path");
		return 0;
	}

	if (icon < 0 || icon >= 18)
		icon = 0;

	char date[BR_CFG_DATE_MAX]{};
	cfg_today_str(date, sizeof(date));

	if (!cfg_save_at_meta(path, &g_cfg, clean, icon, date)) {
		cfg_set_error("Could not save config");
		return 0;
	}

	if (_stricmp(clean, "CoreRR") == 0) {
		wchar_t legacy[MAX_PATH]{};
		if (cfg_legacy_path(legacy, _countof(legacy)) && GetFileAttributesW(legacy) != INVALID_FILE_ATTRIBUTES)
			(void)cfg_save_at_meta(legacy, &g_cfg, clean, icon, date);
	}

	g_cfg_error[0] = 0;
	return 1;
}

int config_load_named(const char* name) {
	config_init();
	wchar_t path[MAX_PATH]{};
	if (!cfg_named_path(name, path, _countof(path))) {
		cfg_set_error("Invalid config name");
		return 0;
	}

	if (cfg_load_at(path, &g_cfg)) {
		g_cfg_error[0] = 0;
		return 1;
	}

	cfg_set_error("Could not load config");
	return 0;
}

int config_delete_named(const char* name) {
	config_init();
	char clean[BR_CFG_NAME_MAX]{};
	if (!cfg_sanitize_name(name, clean, sizeof(clean))) {
		cfg_set_error("Invalid config name");
		return 0;
	}

	wchar_t path[MAX_PATH]{};
	if (!cfg_named_path(clean, path, _countof(path))) {
		cfg_set_error("Could not resolve config path");
		return 0;
	}

	BOOL ok = DeleteFileW(path);
	if (_stricmp(clean, "CoreRR") == 0) {
		wchar_t legacy[MAX_PATH]{};
		if (cfg_legacy_path(legacy, _countof(legacy)) && GetFileAttributesW(legacy) != INVALID_FILE_ATTRIBUTES)
			(void)DeleteFileW(legacy);
	}

	if (ok) {
		g_cfg_error[0] = 0;
		return 1;
	}

	cfg_set_error("Could not delete config");
	return 0;
}

int config_save() {
	config_init();
	return config_save_named("CoreRR", 0);
}

int config_load() {
	config_init();
	if (config_load_named("CoreRR"))
		return 1;

	wchar_t path[MAX_PATH];
	if (cfg_path(path, MAX_PATH) && cfg_load_at(path, &g_cfg)) {
		g_cfg_error[0] = 0;
		return 1;
	}

	cfg_set_error("Could not load CoreRR.cfg");
	return 0;
}

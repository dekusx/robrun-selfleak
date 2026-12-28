#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "mem/mem.hpp"

#define PTR_VALID(v) ((v) >= 0x10000ULL && (v) < 0x00007FFFFFFFFFFFULL)

uint32_t g_rr_pid = 0;
volatile long g_mem_calls = 0;
volatile long g_mem_bytes = 0;
volatile long g_mem_ok = 0;
long g_batch_status = 0;
long g_batch_info = 0;
long g_batch_expected = 0;

static uint32_t g_forced_pid = 0;
static uint64_t g_peb = 0;
static uint64_t g_image_base = 0;

// Hook your kernel driver backend into rr_drv_open / rr_drv_close / rr_drv_ready /
// rr_attach / rr_read / rr_write / rr_query_region (EAC blocks user-mode handles).

int rr_drv_open() {
	g_mem_ok = 0;
	return 0;
}

void rr_drv_close() {
	g_peb = 0;
	g_image_base = 0;
	g_mem_ok = 0;
}

int rr_drv_ready() {
	return 0;
}

int rr_drv_alloc_remote(uint32_t pid, size_t size, uint32_t protect, uint64_t* out) {
	(void)pid;
	(void)size;
	(void)protect;
	if (out)
		*out = 0;

	return 0;
}

int rr_drv_mouse_synth(int dx, int dy, unsigned long* diag_out) {
	(void)dx;
	(void)dy;
	if (diag_out)
		*diag_out = 0;

	return 0;
}

long rr_drv_get_context(uint32_t thread_id, mem_thread_ctx* out) {
	(void)thread_id;
	if (out)
		memset(out, 0, sizeof(*out));

	return -1;
}

int rr_query_region(uint64_t addr, mem_region* out) {
	(void)addr;
	if (out)
		memset(out, 0, sizeof(*out));

	return 0;
}

int rr_read_batch(mem_rd_req* items, int n) {
	if (!items || n <= 0)
		return 0;

	int ok = 0;
	for (int i = 0; i < n; i++) {
		if (rr_read(items[i].addr, items[i].dst, items[i].size))
			ok++;
	}

	return ok > 0 ? ok : -1;
}

int rr_read(uint64_t addr, void* out, size_t n) {
	(void)addr;
	(void)out;
	(void)n;
	return 0;
}

int rr_write(uint64_t addr, const void* in, size_t n) {
	(void)addr;
	(void)in;
	(void)n;
	return 0;
}

uint64_t rr_u64(uint64_t addr) {
	uint64_t v = 0;
	g_mem_ok = 0;
	rr_read(addr, &v, 8);
	return v;
}

uint32_t rr_u32(uint64_t addr) {
	uint32_t v = 0;
	g_mem_ok = 0;
	rr_read(addr, &v, 4);
	return v;
}

int32_t rr_i32(uint64_t addr) {
	int32_t v = 0;
	g_mem_ok = 0;
	rr_read(addr, &v, 4);
	return v;
}

float rr_f32(uint64_t addr) {
	float v = 0.0f;
	g_mem_ok = 0;
	rr_read(addr, &v, 4);
	return v;
}

int rr_process_visible(uint32_t pid) {
	if (!pid)
		return 0;

	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE)
		return -1;

	PROCESSENTRY32 e{};
	e.dwSize = sizeof(e);
	int found = 0;
	if (Process32First(snap, &e)) {
		do {
			if (e.th32ProcessID == pid) {
				found = 1;
				break;
			}
		} while (Process32Next(snap, &e));
	}

	CloseHandle(snap);
	return found;
}

void rr_force_pid(uint32_t pid) {
	g_forced_pid = pid;
}

int rr_attach(const char* exe_name) {
	if (g_forced_pid) {
		g_rr_pid = g_forced_pid;
		return 0;
	}

	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
	if (snap == INVALID_HANDLE_VALUE)
		return 0;

	PROCESSENTRY32 e{};
	e.dwSize = sizeof(e);
	int found = 0;
	if (Process32First(snap, &e)) {
		do {
			if (!_stricmp(e.szExeFile, exe_name)) {
				g_rr_pid = e.th32ProcessID;
				found = 1;
				break;
			}
		} while (Process32Next(snap, &e));
	}

	CloseHandle(snap);
	if (!found)
		return 0;

	// Attach your kernel driver to g_rr_pid and populate g_peb / g_image_base.
	return 0;
}

uint64_t rr_image_base() {
	return g_image_base;
}

uint64_t rr_peb() {
	return g_peb;
}

int rr_module(const char* name, uint64_t* base, uint32_t* size) {
	*base = 0;
	if (size)
		*size = 0;

	uint64_t peb = g_peb;
	if (!peb)
		return 0;

	uint64_t ldr = rr_u64(peb + 0x18);
	if (!PTR_VALID(ldr))
		return 0;

	uint64_t head = ldr + 0x10;
	uint64_t cur = rr_u64(head);
	if (!PTR_VALID(cur))
		return 0;

	wchar_t want[64];
	MultiByteToWideChar(CP_ACP, 0, name, -1, want, 64);

	for (int i = 0; i < 512; i++) {
		if (cur == head || !PTR_VALID(cur))
			break;

		USHORT blen = static_cast<USHORT>(rr_u32(cur + 0x58));
		uint64_t bbuf = rr_u64(cur + 0x60);
		if (blen > 0 && blen < 512 && PTR_VALID(bbuf)) {
			wchar_t got[256];
			size_t chars = blen / 2;
			if (chars > 255)
				chars = 255;

			if (rr_read(bbuf, got, chars * 2)) {
				got[chars] = 0;
				if (_wcsicmp(got, want) == 0) {
					*base = rr_u64(cur + 0x30);
					if (size)
						*size = rr_u32(cur + 0x40);

					return PTR_VALID(*base) ? 1 : 0;
				}
			}
		}

		cur = rr_u64(cur);
	}

	return 0;
}

int rr_modules(char* names, uint64_t* bases, uint32_t* sizes, int max) {
	if (!names || !bases || max <= 0)
		return 0;

	uint64_t peb = g_peb;
	if (!peb)
		return 0;

	uint64_t ldr = rr_u64(peb + 0x18);
	if (!PTR_VALID(ldr))
		return 0;

	uint64_t head = ldr + 0x10;
	uint64_t cur = rr_u64(head);
	if (!PTR_VALID(cur))
		return 0;

	int n = 0;
	for (int i = 0; i < 512 && n < max; i++) {
		if (cur == head || !PTR_VALID(cur))
			break;

		USHORT blen = static_cast<USHORT>(rr_u32(cur + 0x58));
		uint64_t bbuf = rr_u64(cur + 0x60);
		char* slot = names + static_cast<size_t>(n) * 64;
		slot[0] = 0;
		if (blen > 0 && blen < 512 && PTR_VALID(bbuf)) {
			wchar_t got[256];
			size_t chars = blen / 2;
			if (chars > 255)
				chars = 255;

			if (rr_read(bbuf, got, chars * 2)) {
				got[chars] = 0;
				WideCharToMultiByte(CP_ACP, 0, got, -1, slot, 64, nullptr, nullptr);
			}
		}

		bases[n] = rr_u64(cur + 0x30);
		if (sizes)
			sizes[n] = rr_u32(cur + 0x40);

		if (slot[0])
			n++;

		cur = rr_u64(cur);
	}

	return n;
}

int rr_scan(uint64_t start, uint64_t size, const uint8_t* pat, const char* mask, uint64_t* hits, int max_hits) {
	if (!size || !pat || !mask)
		return 0;

	size_t plen = strlen(mask);
	if (!plen || plen > 128 || size < plen)
		return 0;

	enum { CHUNK = 0x10000 };
	static uint8_t buf[CHUNK + 128];
	int found = 0;

	for (uint64_t off = 0; off + plen <= size; off += CHUNK) {
		size_t want = static_cast<size_t>((size - off) < CHUNK ? (size - off) : CHUNK);
		size_t read_n = want + plen - 1;
		if (read_n > sizeof(buf))
			read_n = sizeof(buf);

		if (!rr_read(start + off, buf, read_n))
			continue;

		for (size_t i = 0; i + plen <= read_n; i++) {
			size_t k = 0;
			for (; k < plen; k++) {
				if (mask[k] == 'x' && buf[i + k] != pat[k])
					break;
			}

			if (k == plen) {
				if (found < max_hits)
					hits[found] = start + off + i;

				found++;
				if (found >= max_hits)
					return found;
			}
		}
	}

	return found;
}

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "features/visuals/esp/esp.hpp"
#include "mem/mem.hpp"

static char g_cli_exe[64] = "ROB RUN.exe";

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
	(void)hPrev;
	(void)nShow;
	int mode_menu = lpCmd && strstr(lpCmd, "--menu");

	if (const char* e = lpCmd ? strstr(lpCmd, "--exe ") : nullptr) {
		e += 6;
		size_t i = 0;
		while (*e && *e != ' ' && i + 1 < sizeof(g_cli_exe))
			g_cli_exe[i++] = *e++;

		g_cli_exe[i] = 0;
	}

	if (const char* p = lpCmd ? strstr(lpCmd, "--pid ") : nullptr) {
		unsigned long v = strtoul(p + 6, nullptr, 10);
		if (v)
			rr_force_pid((uint32_t)v);
	}

	return esp_run(hInst, mode_menu, g_cli_exe);
}

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <cmath>

#include "config/config.hpp"
#include "features/camera/freecam/freecam.hpp"
#include "game/game.hpp"
#include "shared/shared.hpp"

struct fc_request {
	int on;
	int speed;
};

static SRWLOCK g_fc_request_lock = SRWLOCK_INIT;
static fc_request g_fc_request;
static int g_fc_failed;
static HANDLE g_fc_writer_thread;
static volatile LONG g_fc_stop;

static void fc_ensure_winmm() {
	static volatile LONG winmm_loaded = 0;
	if (!InterlockedCompareExchange(&winmm_loaded, 0, 0)) {
		LoadLibraryW(L"winmm.dll");
		InterlockedExchange(&winmm_loaded, 1);
	}
}

static int fc_down(int key) {
	return (GetAsyncKeyState(key) & 0x8000) != 0;
}

static rr_v3 fc_rotate(rr_q4 q, rr_v3 v) {
	rr_v3 out;
	float tx = 2.0f * (q.y * v.z - q.z * v.y);
	float ty = 2.0f * (q.z * v.x - q.x * v.z);
	float tz = 2.0f * (q.x * v.y - q.y * v.x);
	out.x = v.x + q.w * tx + (q.y * tz - q.z * ty);
	out.y = v.y + q.w * ty + (q.z * tx - q.x * tz);
	out.z = v.z + q.w * tz + (q.x * ty - q.y * tx);
	return out;
}

static DWORD WINAPI fc_writer(LPVOID unused) {
	(void)unused;
	int bound = 0;
	rr_v3 pos = {};
	ULONGLONG last = 0;
	fc_ensure_winmm();
	timeBeginPeriod(1);

	for (;;) {
		Sleep(2);
		if (InterlockedCompareExchange(&g_quit, 0, 0) || InterlockedCompareExchange(&g_fc_stop, 0, 0))
			break;

		AcquireSRWLockShared(&g_fc_request_lock);
		fc_request request = g_fc_request;
		int failed = g_fc_failed;
		ReleaseSRWLockShared(&g_fc_request_lock);
		if (!request.on || failed) {
			if (bound)
				rr_freecam_bind(0);

			bound = 0;
			continue;
		}

		rr_q4 q;
		ULONGLONG now = 0;
		float dt = 0.0f;
		if (!bound) {
			rr_freecam_bind(1);
			if (!rr_freecam_pivot(&pos))
				goto fail;

			bound = 1;
			last = GetTickCount64();
		}

		if (!rr_read_look_rotation(&q))
			goto fail;

		now = GetTickCount64();
		dt = (float)(now - last) * 0.001f;
		last = now;
		if (dt > 0.05f)
			dt = 0.05f;

		{
			rr_v3 axes[3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
			rr_v3 right = fc_rotate(q, axes[0]);
			rr_v3 up = fc_rotate(q, axes[1]);
			rr_v3 forward = fc_rotate(q, axes[2]);
			rr_v3 dir = {};
			rr_v3 basis[6] = { forward, forward, right, right, up, up };
			int keys[6] = { 'W', 'S', 'D', 'A', VK_SPACE, VK_LCONTROL };
			for (int i = 0; i < 6; ++i) {
				if (fc_down(keys[i])) {
					float sign = (i & 1) ? -1.0f : 1.0f;
					dir.x += basis[i].x * sign;
					dir.y += basis[i].y * sign;
					dir.z += basis[i].z * sign;
				}
			}

			float len = sqrtf(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
			if (len > 0.0f) {
				int speed = request.speed < 1 ? 1 : request.speed > 100 ? 100 : request.speed;
				float scalar = (float)speed * (fc_down(VK_SHIFT) ? 4.0f : 1.0f);
				pos.x += ((dir.x / len) * scalar) * dt;
				pos.y += ((dir.y / len) * scalar) * dt;
				pos.z += ((dir.z / len) * scalar) * dt;
			}
		}

		if (rr_write_render_camera(&pos, &q))
			continue;

fail:
		rr_freecam_bind(0);
		bound = 0;
		AcquireSRWLockExclusive(&g_fc_request_lock);
		g_fc_failed = 1;
		ReleaseSRWLockExclusive(&g_fc_request_lock);
	}

	rr_freecam_bind(0);
	timeEndPeriod(1);
	return 0;
}

void fc_wait_writer_idle() {
	AcquireSRWLockExclusive(&g_fc_request_lock);
	InterlockedExchange(&g_fc_stop, 1);
	HANDLE thread = g_fc_writer_thread;
	ReleaseSRWLockExclusive(&g_fc_request_lock);
	if (thread)
		WaitForSingleObject(thread, INFINITE);
}

void fc_tick(DWORD now) {
	static int was_down;
	static int active;
	(void)now;

	int focused = !g_cfg.menu_open && game_focused();
	int down = g_cfg.fc_on && fc_down(g_cfg.fc_key);
	int edge = down && !was_down;
	was_down = down;

	AcquireSRWLockExclusive(&g_fc_request_lock);
	if (InterlockedCompareExchange(&g_quit, 0, 0) || InterlockedCompareExchange(&g_fc_stop, 0, 0)) {
		ReleaseSRWLockExclusive(&g_fc_request_lock);
		return;
	}

	if (!g_fc_writer_thread) {
		g_fc_writer_thread = CreateThread(nullptr, 0, fc_writer, nullptr, 0, nullptr);
		if (!g_fc_writer_thread) {
			ReleaseSRWLockExclusive(&g_fc_request_lock);
			return;
		}
	}

	if (g_fc_failed) {
		active = 0;
		g_fc_failed = 0;
	}

	if (!g_cfg.fc_on)
		active = 0;
	else if (edge && focused)
		active = !active;

	g_fc_request.on = active && focused;
	g_fc_request.speed = g_cfg.fc_speed;
	ReleaseSRWLockExclusive(&g_fc_request_lock);
	rr_camera_allow_far(active && focused);
}

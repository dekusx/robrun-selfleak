#ifndef SHARED_HPP
#define SHARED_HPP

#include <windows.h>
#include "game/game.hpp"

extern HWND g_hwnd;
extern int g_sw;
extern int g_sh;
extern int g_nrender;
extern rr_player g_render[RR_MAX_PLAYERS];
extern rr_camera g_rcam;

int game_focused();

extern volatile LONG g_fc_block_keys;
int fc_blocked_key(DWORD vk);
int fc_key(int vk);
void fc_keys_reset();

extern volatile LONG g_quit;
void br_request_exit();

enum { SA_IDLE = 0, SA_AIM = 1, SA_RESTORE = 2, SA_SPIN = 3 };
extern volatile LONG g_sa_mode;
extern volatile LONG64 g_sa_look_bits;
extern volatile LONG g_sa_sim_offset_ms;
extern volatile LONG g_sa_writes;
extern volatile LONG g_sa_fails;
extern volatile LONG g_sa_bound;
extern HANDLE g_sa_writer_thread;
DWORD WINAPI sa_writer(LPVOID unused);
void sa_publish(float yaw, float pitch, LONG mode);

int aa_clear_path(rr_v3 start, rr_v3 end);

struct rr_radar_ent {
	int32_t id;
	float x;
	float y;
	float z;
	float yaw;
	float dist;
	int dead;
	int local;
	int is_friend;
	int is_vehicle;
	char name[RR_NAME_MAX];
	char role[20];
};

int rr_radar_copy(rr_radar_ent* out, int max, unsigned* seq);

#endif

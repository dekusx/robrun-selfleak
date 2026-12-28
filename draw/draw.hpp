#ifndef DRAW_HPP
#define DRAW_HPP

#include "game/game.hpp"

struct rr_cham_diag {
	unsigned fresh;
	unsigned repeated;
	unsigned initial;
	unsigned state;
	unsigned gap;
	unsigned jump;
	unsigned max_gap_ms;
	float max_jump_m;
	unsigned moving_samples;
	unsigned reversals;
	unsigned bone_jumps;
	float max_bone_delta_m;
	unsigned head_spikes;
	unsigned left_spikes;
	unsigned right_spikes;
};

void draw_esp(const rr_player* arr, int n, const rr_camera* cam, int vw, int vh);
void cham_diag_enable();
void cham_diag_sample(const rr_player* player);
rr_cham_diag cham_diag_results();

#endif

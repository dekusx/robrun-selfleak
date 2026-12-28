#ifndef RAPID_HPP
#define RAPID_HPP

#include <cstdint>

struct rr_rapid_clock {
	uint32_t last_sample;
	int active;
};

inline int rr_rapid_sample_due(rr_rapid_clock* clock, uint32_t now, int enabled, int held) {
	if (!enabled || !held) {
		clock->active = 0;
		return 0;
	}

	if (!clock->active || now - clock->last_sample >= 25u) {
		clock->active = 1;
		clock->last_sample = now;
		return 1;
	}

	return 0;
}

#endif

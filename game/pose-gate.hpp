#ifndef POSE_GATE_HPP
#define POSE_GATE_HPP

#include <cmath>
#include <cstring>

struct rr_pose_gate {
	float accepted[4][4];
	float candidate[4][4];
	float accepted_tip[3];
	float candidate_tip[3];
	unsigned first;
	unsigned since;
	int ready;
	int pending;
};

inline float rr_pose_similarity(const float* a, const float* b) {
	float dot = 0.0f;
	float aa = 0.0f;
	float bb = 0.0f;
	for (int i = 0; i < 4; ++i) {
		dot += a[i] * b[i];
		aa += a[i] * a[i];
		bb += b[i] * b[i];
	}

	if (!std::isfinite(dot) || aa < 0.25f || bb < 0.25f)
		return 0.0f;

	return fabsf(dot) / sqrtf(aa * bb);
}

inline int rr_pose_gate_hold(rr_pose_gate* state, const float q[4][4], int joints, const float tip[3], unsigned now, int reset) {
	if (reset)
		memset(state, 0, sizeof(*state));

	if (joints < 1 || joints > 4)
		return state->ready;

	int abrupt = 0;
	int returned = 1;
	int consistent = 1;
	float accepted_distance = 0.0f;
	float candidate_distance = 0.0f;
	for (int i = 0; i < 3; ++i) {
		if (!std::isfinite(tip[i]))
			return state->ready;

		float a = tip[i] - state->accepted_tip[i];
		float b = tip[i] - state->candidate_tip[i];
		accepted_distance += a * a;
		candidate_distance += b * b;
	}

	if (accepted_distance > 0.0009f)
		abrupt = 1;

	if (accepted_distance > 0.000225f)
		returned = 0;

	if (candidate_distance > 0.000225f)
		consistent = 0;

	for (int i = 0; i < joints; ++i) {
		float norm = 0.0f;
		for (int k = 0; k < 4; ++k)
			norm += q[i][k] * q[i][k];

		if (!std::isfinite(norm) || norm < 0.25f || norm > 2.25f)
			return state->ready;

		float similarity = rr_pose_similarity(q[i], state->accepted[i]);
		if (similarity < 0.998630f)
			abrupt = 1;

		if (similarity < 0.999657f)
			returned = 0;

		if (rr_pose_similarity(q[i], state->candidate[i]) < 0.999657f)
			consistent = 0;
	}

	if (state->ready && (abrupt || state->pending) && !returned) {
		if (!state->pending) {
			state->pending = 1;
			state->first = now;
			state->since = now;
			memcpy(state->candidate, q, sizeof(state->candidate));
			memcpy(state->candidate_tip, tip, sizeof(state->candidate_tip));
			return 1;
		}

		if (!consistent) {
			memcpy(state->candidate, q, sizeof(state->candidate));
			memcpy(state->candidate_tip, tip, sizeof(state->candidate_tip));
			state->since = now;
		}

		if (now - state->first < 64 && now - state->since < 48)
			return 1;
	}

	memcpy(state->accepted, q, sizeof(state->accepted));
	state->ready = 1;
	state->pending = 0;
	memcpy(state->accepted_tip, tip, sizeof(state->accepted_tip));
	return 0;
}

#endif

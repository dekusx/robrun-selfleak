#ifndef BODY_JOINTS_HPP
#define BODY_JOINTS_HPP

#include "game/cham-types.hpp"

inline int rr_rig_is_body_joint(int bone) {
	return bone >= 0 && bone < RR_CHAM_BONES &&
		bone != RR_RIG_WEAPONE1_JNT && bone != RR_RIG_MAGAZINE1_JNT &&
		bone != RR_RIG_BAG_JNT && bone != RR_RIG_L_BAG_JNT && bone != RR_RIG_R_BAG_JNT;
}

inline int rr_rig_is_skeleton_joint(int bone) {
	if (!rr_rig_is_body_joint(bone))
		return 0;

	if (bone > RR_RIG_M_HEAD_2_JNT && bone <= RR_RIG_M_TONGUE_3_JNT)
		return 0;

	return 1;
}

#endif

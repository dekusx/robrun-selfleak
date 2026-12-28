#ifndef MATH_HPP
#define MATH_HPP

#include <cmath>
#include <cstring>

struct rr_v3 {
	float x;
	float y;
	float z;
};

struct rr_q4 {
	float x;
	float y;
	float z;
	float w;
};

inline int look_from_dir(rr_v3 dir, float* yaw, float* pitch) {
	float len = sqrtf(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
	if (!(len > 1e-4f) || !yaw || !pitch)
		return 0;

	*yaw = atan2f(dir.x, dir.z);
	float side = -dir.y / len;
	if (side > 1.0f)
		side = 1.0f;

	if (side < -1.0f)
		side = -1.0f;

	*pitch = asinf(side);
	return std::isfinite(*yaw) && std::isfinite(*pitch) && fabsf(*pitch) <= 1.6f;
}

inline void fc_basis(float yaw, float pitch, rr_v3* fwd, rr_v3* right, rr_v3* up) {
	float cp = cosf(pitch);
	float sp = sinf(pitch);
	float sy = sinf(yaw);
	float cy = cosf(yaw);

	fwd->x = sy * cp;
	fwd->y = -sp;
	fwd->z = cy * cp;
	right->x = cy;
	right->y = 0.0f;
	right->z = -sy;

	float rl = sqrtf(right->x * right->x + right->z * right->z);
	if (rl < 1e-4f) {
		right->x = 1.0f;
		right->z = 0.0f;
		rl = 1.0f;
	}

	right->x /= rl;
	right->z /= rl;
	up->x = fwd->y * right->z - fwd->z * right->y;
	up->y = fwd->z * right->x - fwd->x * right->z;
	up->z = fwd->x * right->y - fwd->y * right->x;
}

inline void fc_unity_quat(float yaw, float pitch, rr_q4* q) {
	float cy = cosf(yaw * 0.5f);
	float sy = sinf(yaw * 0.5f);
	float cp = cosf(pitch * 0.5f);
	float sp = sinf(pitch * 0.5f);

	q->x = cy * sp;
	q->y = sy * cp;
	q->z = -sy * sp;
	q->w = cy * cp;
}

inline int quat_from_mat(const float m[3][3], float q[4]) {
	float tr = m[0][0] + m[1][1] + m[2][2];
	float s = 0.0f;

	if (tr > 0.0f) {
		s = sqrtf(tr + 1.0f) * 2.0f;
		q[3] = 0.25f * s;
		q[0] = (m[2][1] - m[1][2]) / s;
		q[1] = (m[0][2] - m[2][0]) / s;
		q[2] = (m[1][0] - m[0][1]) / s;
	} else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
		s = sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
		q[3] = (m[2][1] - m[1][2]) / s;
		q[0] = 0.25f * s;
		q[1] = (m[0][1] + m[1][0]) / s;
		q[2] = (m[0][2] + m[2][0]) / s;
	} else if (m[1][1] > m[2][2]) {
		s = sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
		q[3] = (m[0][2] - m[2][0]) / s;
		q[0] = (m[0][1] + m[1][0]) / s;
		q[1] = 0.25f * s;
		q[2] = (m[1][2] + m[2][1]) / s;
	} else {
		s = sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
		q[3] = (m[1][0] - m[0][1]) / s;
		q[0] = (m[0][2] + m[2][0]) / s;
		q[1] = (m[1][2] + m[2][1]) / s;
		q[2] = 0.25f * s;
	}

	return std::isfinite(q[0]) && std::isfinite(q[1]) && std::isfinite(q[2]) && std::isfinite(q[3]);
}

inline int fc_quat_from_kind(int kind, rr_v3 fwd, rr_v3 right, rr_v3 up, rr_q4* rot) {
	if (kind < 0 || kind > 3 || !rot)
		return 0;

	float m[3][3]{};
	float q[4]{};
	rr_v3 c0 = right;
	rr_v3 c1 = up;
	rr_v3 c2 = fwd;

	if (kind == 1 || kind == 3) {
		c2.x = -fwd.x;
		c2.y = -fwd.y;
		c2.z = -fwd.z;
	}

	for (int col = 0; col < 3; ++col) {
		rr_v3 c = col == 0 ? c0 : (col == 1 ? c1 : c2);
		m[0][col] = c.x;
		m[1][col] = c.y;
		m[2][col] = c.z;
	}

	if (kind >= 2) {
		float t[3][3];
		memcpy(t, m, sizeof(t));
		for (int row = 0; row < 3; ++row) {
			for (int col = 0; col < 3; ++col)
				m[row][col] = t[col][row];
		}
	}

	if (!quat_from_mat(m, q))
		return 0;

	rot->x = q[0];
	rot->y = q[1];
	rot->z = q[2];
	rot->w = q[3];
	return 1;
}

inline int fc_quat_kind(rr_q4 rot, rr_v3 fwd, rr_v3 right, rr_v3 up) {
	for (int kind = 0; kind < 4; ++kind) {
		rr_q4 q{};
		if (!fc_quat_from_kind(kind, fwd, right, up, &q))
			continue;

		float dot = q.x * rot.x + q.y * rot.y + q.z * rot.z + q.w * rot.w;
		if (fabsf(dot) > 0.98f)
			return kind;
	}

	return -1;
}

inline rr_v3 fc_quat_forward(rr_q4 q) {
	rr_v3 f;
	f.x = 2.0f * (q.x * q.z + q.w * q.y);
	f.y = 2.0f * (q.y * q.z - q.w * q.x);
	f.z = 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
	return f;
}

#endif

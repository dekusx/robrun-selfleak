#ifndef LOS_HPP
#define LOS_HPP

#include <cstdint>

#include "game/game.hpp"

enum {
	RR_LOS_UNKNOWN = -1,
	RR_LOS_BLOCKED = 0,
	RR_LOS_CLEAR = 1
};

struct rr_los_node {
	float min[3];
	float max[3];
	int parent;
	int left;
	int right;
	int body;
};

struct rr_los_body {
	int type;
	int tree;
	uint8_t shape;
	uint8_t pad[3];
	int id;
};

struct rr_los_box {
	float width;
	float height;
	float length;
	uint8_t surface;
	uint8_t pad[3];
	int hit;
	float restitution;
	float friction;
	float pos[3];
	float rot[4];
};

struct rr_los_tri {
	float a[3];
	float b[3];
	float c[3];
	uint8_t surface;
	uint8_t pad[3];
	int hit;
	float restitution;
	float friction;
};

struct rr_los_capsule {
	float length;
	float radius;
	uint8_t surface;
	uint8_t pad[3];
	int hit;
	float restitution;
	float friction;
	float pos[3];
	float rot[4];
	float up[3];
};

struct rr_los_hull {
	int hull;
	float pos[3];
	float rot[4];
	uint8_t surface;
	uint8_t pad[3];
	int hit;
	float restitution;
	float friction;
};

struct rr_los_plane {
	float normal[3];
	float distance;
};

struct rr_los_hull_data {
	rr_los_plane* planes;
	int count;
};

struct rr_los_static {
	rr_los_node* nodes;
	int node_count;
	int root;
	rr_los_body* bodies;
	int body_count;
	rr_los_box* boxes;
	int box_count;
	rr_los_tri* triangles;
	int triangle_count;
	rr_los_capsule* capsules;
	int capsule_count;
	rr_los_hull* hulls;
	int hull_count;
	rr_los_hull_data* hull_data;
	int hull_data_count;
};

int rr_los_start();
void rr_los_stop();
int rr_los_check(rr_v3 start, rr_v3 end);

int rr_los_static_trace(const rr_los_static* scene, rr_v3 start, rr_v3 end);
int rr_los_aabb_segment(rr_v3 start, rr_v3 end, const float min[3], const float max[3]);
int rr_los_box_segment(rr_v3 start, rr_v3 end, const rr_los_box* box);
int rr_los_triangle_segment(rr_v3 start, rr_v3 end, const rr_los_tri* triangle);
int rr_los_capsule_segment(rr_v3 start, rr_v3 end, const rr_los_capsule* capsule);
int rr_los_hull_segment(rr_v3 start, rr_v3 end, const rr_los_hull* hull, const rr_los_hull_data* data);

#endif

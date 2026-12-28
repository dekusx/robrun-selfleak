#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "config/config.hpp"
#include "features/visuals/los/los.hpp"
#include "mem/mem.hpp"
#include "sdk/sdk-offsets.hpp"
#include "sdk/sdk.hpp"

#define LOS_LIMIT_NODES  1048576u
#define LOS_LIMIT_SHAPES 1048576u
#define LOS_LIMIT_HULLS  65536u

struct rr_los_capture {
	rr_los_static geometry;
	uint64_t physics_data;
	uint64_t tree_identity;
};

struct rr_los_runtime_body {
	int type;
	uint8_t enabled;
	uint8_t pad0[3];
	int fields[8];
	uint8_t shape;
	uint8_t pad1[3];
	int id;
	float pos[3];
	float rot[4];
	uint8_t tail[128];
};

struct rr_los_grid_item {
	int links;
	float min[3];
	float max[3];
	int body;
	uint8_t used;
	uint8_t pad[3];
	int next;
};

struct rr_los_runtime_box {
	float width;
	float height;
	float length;
	uint8_t surface;
	uint8_t pad[3];
	int hit;
	float restitution;
	float friction;
};

struct rr_los_local_transform {
	float pos[3];
	float rot[4];
};

struct rr_los_terrain {
	float size_x;
	float size_z;
	int nx;
	int nz;
	float* heights;
	float offset_min[3];
	float offset_max[3];
};

struct rr_los_runtime {
	rr_los_node* static_nodes;
	int static_node_count;
	int static_root;
	rr_los_runtime_body* static_bodies;
	int static_body_count;
	rr_los_runtime_box* boxes;
	int box_count;
	int* box_local_ids;
	int box_local_count;
	rr_los_local_transform* locals;
	int local_count;
	rr_los_terrain* terrains;
	int terrain_count;
	rr_los_grid_item* dynamic_items;
	int dynamic_item_count;
	uint8_t* dynamic_active;
	rr_los_runtime_body* dynamic_bodies;
	int dynamic_body_count;
};

static_assert(sizeof(rr_los_node) == 40);
static_assert(sizeof(rr_los_body) == 16);
static_assert(sizeof(rr_los_box) == 56);
static_assert(sizeof(rr_los_tri) == 52);
static_assert(sizeof(rr_los_capsule) == 64);
static_assert(sizeof(rr_los_hull) == 48);
static_assert(sizeof(rr_los_runtime_body) == 204);
static_assert(sizeof(rr_los_grid_item) == 40);
static_assert(sizeof(rr_los_runtime_box) == 28);
static_assert(sizeof(rr_los_local_transform) == 28);

static SRWLOCK g_los_lock = SRWLOCK_INIT;
static rr_los_capture* g_los_static;
static rr_los_runtime* g_los_runtime;
static uint64_t g_los_world_id;
static uint64_t g_los_data_id;
static DWORD g_los_static_time;
static DWORD g_los_runtime_time;
static volatile LONG g_los_running;
static HANDLE g_los_thread;

static rr_v3 vec_sub(rr_v3 a, rr_v3 b) {
	return { a.x - b.x, a.y - b.y, a.z - b.z };
}

static float vec_dot(rr_v3 a, rr_v3 b) {
	return a.x * b.x + a.y * b.y + a.z * b.z;
}

static rr_v3 vec_cross(rr_v3 a, rr_v3 b) {
	return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

static rr_v3 vec_add(rr_v3 a, rr_v3 b) {
	return { a.x + b.x, a.y + b.y, a.z + b.z };
}

static rr_v3 vec_scale(rr_v3 a, float t) {
	return { a.x * t, a.y * t, a.z * t };
}

static float clamp01(float a) {
	return a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
}

static int finite3(rr_v3 a) {
	return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}

static rr_v3 arr_v3(const float v[3]) {
	return { v[0], v[1], v[2] };
}

static int local_point(rr_v3 v, const float position[3], const float rotation[4], rr_v3* out) {
	float x = rotation[0];
	float y = rotation[1];
	float z = rotation[2];
	float w = rotation[3];
	float n = x * x + y * y + z * z + w * w;
	if (!finite3(v) || !finite3(arr_v3(position)) || !std::isfinite(n) || n < 0.25f || n > 2.25f)
		return 0;

	n = 1.0f / sqrtf(n);
	x *= -n;
	y *= -n;
	z *= -n;
	w *= n;
	rr_v3 p = vec_sub(v, arr_v3(position));
	rr_v3 q = { x, y, z };
	rr_v3 t = vec_cross(q, p);
	t.x *= 2.0f;
	t.y *= 2.0f;
	t.z *= 2.0f;
	rr_v3 s = vec_cross(q, t);
	out->x = p.x + w * t.x + s.x;
	out->y = p.y + w * t.y + s.y;
	out->z = p.z + w * t.z + s.z;
	return finite3(*out);
}

int rr_los_aabb_segment(rr_v3 start, rr_v3 end, const float lo[3], const float hi[3]) {
	if (!finite3(start) || !finite3(end))
		return RR_LOS_UNKNOWN;

	float a[3] = { start.x, start.y, start.z };
	float b[3] = { end.x, end.y, end.z };
	float tmin = 0.0f;
	float tmax = 1.0f;

	for (int i = 0; i < 3; ++i) {
		if (!std::isfinite(lo[i]) || !std::isfinite(hi[i]) || lo[i] > hi[i])
			return RR_LOS_UNKNOWN;

		float d = b[i] - a[i];
		if (fabsf(d) < 1e-8f) {
			if (a[i] < lo[i] || a[i] > hi[i])
				return RR_LOS_CLEAR;

			continue;
		}

		float x = (lo[i] - a[i]) / d;
		float y = (hi[i] - a[i]) / d;
		if (x > y) {
			float tmp = x;
			x = y;
			y = tmp;
		}

		if (x > tmin)
			tmin = x;

		if (y < tmax)
			tmax = y;

		if (tmax < tmin)
			return RR_LOS_CLEAR;
	}

	return RR_LOS_BLOCKED;
}

int rr_los_box_segment(rr_v3 start, rr_v3 end, const rr_los_box* box) {
	rr_v3 a;
	rr_v3 b;
	if (!box || !local_point(start, box->pos, box->rot, &a) || !local_point(end, box->pos, box->rot, &b) ||
		!std::isfinite(box->width) || !std::isfinite(box->height) || !std::isfinite(box->length) ||
		box->width <= 0.0f || box->height <= 0.0f || box->length <= 0.0f)
		return RR_LOS_UNKNOWN;

	float lo[3] = { -box->width * 0.5f, -box->height * 0.5f, -box->length * 0.5f };
	float hi[3] = { -lo[0], -lo[1], -lo[2] };
	return rr_los_aabb_segment(a, b, lo, hi);
}

int rr_los_triangle_segment(rr_v3 start, rr_v3 end, const rr_los_tri* t) {
	if (!t || !finite3(start) || !finite3(end) ||
		!finite3(arr_v3(t->a)) || !finite3(arr_v3(t->b)) || !finite3(arr_v3(t->c)))
		return RR_LOS_UNKNOWN;

	rr_v3 d = vec_sub(end, start);
	rr_v3 e1 = vec_sub(arr_v3(t->b), arr_v3(t->a));
	rr_v3 e2 = vec_sub(arr_v3(t->c), arr_v3(t->a));
	rr_v3 h = vec_cross(d, e2);
	float det = vec_dot(e1, h);
	if (fabsf(det) < 1e-8f)
		return RR_LOS_CLEAR;

	float inv = 1.0f / det;
	rr_v3 s = vec_sub(start, arr_v3(t->a));
	float u = inv * vec_dot(s, h);
	if (u < 0.0f || u > 1.0f)
		return RR_LOS_CLEAR;

	rr_v3 q = vec_cross(s, e1);
	float v = inv * vec_dot(d, q);
	if (v < 0.0f || u + v > 1.0f)
		return RR_LOS_CLEAR;

	float tval = inv * vec_dot(e2, q);
	return tval >= 0.0001f && tval <= 0.9999f ? RR_LOS_BLOCKED : RR_LOS_CLEAR;
}

int rr_los_capsule_segment(rr_v3 start, rr_v3 end, const rr_los_capsule* c) {
	if (!c || !finite3(start) || !finite3(end) ||
		!finite3(arr_v3(c->pos)) || !finite3(arr_v3(c->up)) ||
		!std::isfinite(c->length) || !std::isfinite(c->radius) || c->length < 0.0f || c->radius <= 0.0f)
		return RR_LOS_UNKNOWN;

	rr_v3 axis = arr_v3(c->up);
	float axis_length = sqrtf(vec_dot(axis, axis));
	if (axis_length < 0.5f || axis_length > 1.5f)
		return RR_LOS_UNKNOWN;

	axis = vec_scale(axis, c->length / (2.0f * axis_length));
	rr_v3 p = vec_sub(arr_v3(c->pos), axis);
	rr_v3 q = vec_add(arr_v3(c->pos), axis);
	rr_v3 d1 = vec_sub(end, start);
	rr_v3 d2 = vec_sub(q, p);
	rr_v3 r = vec_sub(start, p);
	float a = vec_dot(d1, d1);
	float e = vec_dot(d2, d2);
	float f = vec_dot(d2, r);
	float s = 0.0f;
	float t = 0.0f;
	if (a < 1e-10f)
		return RR_LOS_UNKNOWN;

	if (e < 1e-10f) {
		s = clamp01(-vec_dot(d1, r) / a);
	} else {
		float v = vec_dot(d1, d2);
		float c0 = vec_dot(d1, r);
		float den = a * e - v * v;
		s = fabsf(den) > 1e-10f ? clamp01((v * f - c0 * e) / den) : 0.0f;
		t = (v * s + f) / e;
		if (t < 0.0f) {
			t = 0.0f;
			s = clamp01(-c0 / a);
		} else if (t > 1.0f) {
			t = 1.0f;
			s = clamp01((v - c0) / a);
		}
	}

	rr_v3 near1 = vec_add(start, vec_scale(d1, s));
	rr_v3 near2 = vec_add(p, vec_scale(d2, t));
	rr_v3 diff = vec_sub(near1, near2);
	return vec_dot(diff, diff) <= c->radius * c->radius ? RR_LOS_BLOCKED : RR_LOS_CLEAR;
}

int rr_los_hull_segment(rr_v3 start, rr_v3 end, const rr_los_hull* h, const rr_los_hull_data* hull) {
	rr_v3 a;
	rr_v3 b;
	if (!h || !hull || !hull->planes || hull->count < 4 || hull->count > 1024 ||
		!local_point(start, h->pos, h->rot, &a) || !local_point(end, h->pos, h->rot, &b))
		return RR_LOS_UNKNOWN;

	rr_v3 dir = vec_sub(b, a);
	float lo = 0.0f;
	float hi = 1.0f;

	for (int i = 0; i < hull->count; ++i) {
		const rr_los_plane* p = &hull->planes[i];
		rr_v3 n = arr_v3(p->normal);
		if (!finite3(n) || !std::isfinite(p->distance) || vec_dot(n, n) < 0.01f)
			return RR_LOS_UNKNOWN;

		float num = p->distance - vec_dot(n, a);
		float den = vec_dot(n, dir);
		if (fabsf(den) < 1e-8f) {
			if (num < 0.0f)
				return RR_LOS_CLEAR;

			continue;
		}

		float t = num / den;
		if (den > 0.0f) {
			if (t < hi)
				hi = t;
		} else {
			if (t > lo)
				lo = t;
		}

		if (lo > hi)
			return RR_LOS_CLEAR;
	}

	return hi >= 0.0001f && lo <= 0.9999f ? RR_LOS_BLOCKED : RR_LOS_CLEAR;
}

int rr_los_static_trace(const rr_los_static* s, rr_v3 start, rr_v3 end) {
	if (!s || !s->nodes || !s->bodies || s->root < -1 || s->root >= s->node_count ||
		!finite3(start) || !finite3(end))
		return RR_LOS_UNKNOWN;

	rr_v3 diff = vec_sub(end, start);
	if (vec_dot(diff, diff) < 0.01f)
		return RR_LOS_UNKNOWN;

	if (s->root == -1)
		return RR_LOS_CLEAR;

	int stack[256];
	int n = 0;
	int uncertain = 0;
	int visited = 0;
	stack[n++] = s->root;

	while (n) {
		int index = stack[--n];
		if (index < 0 || index >= s->node_count || ++visited > s->node_count)
			return RR_LOS_UNKNOWN;

		const rr_los_node* node = &s->nodes[index];
		int intersect = rr_los_aabb_segment(start, end, node->min, node->max);
		if (intersect == RR_LOS_UNKNOWN)
			return RR_LOS_UNKNOWN;

		if (intersect == RR_LOS_CLEAR)
			continue;

		if (node->left < 0 && node->right < 0) {
			if (node->body < 0 || node->body >= s->body_count) {
				uncertain = 1;
				continue;
			}

			const rr_los_body* b = &s->bodies[node->body];
			if (b->tree != index) {
				uncertain = 1;
				continue;
			}

			if ((b->type & 32) || (b->type & 128))
				continue;

			int result = RR_LOS_UNKNOWN;
			if (b->shape == 0 && b->id >= 0 && b->id < s->box_count) {
				const rr_los_box* v = &s->boxes[b->id];
				if (v->hit & 64)
					continue;

				result = rr_los_box_segment(start, end, v);
			} else if (b->shape == 1 && b->id >= 0 && b->id < s->triangle_count) {
				const rr_los_tri* v = &s->triangles[b->id];
				if (v->hit & 64)
					continue;

				result = rr_los_triangle_segment(start, end, v);
			} else if (b->shape == 2 && b->id >= 0 && b->id < s->capsule_count) {
				const rr_los_capsule* v = &s->capsules[b->id];
				if (v->hit & 64)
					continue;

				result = rr_los_capsule_segment(start, end, v);
			} else if (b->shape == 3 && b->id >= 0 && b->id < s->hull_count) {
				const rr_los_hull* v = &s->hulls[b->id];
				if (v->hit & 64)
					continue;

				if (v->hull >= 0 && v->hull < s->hull_data_count)
					result = rr_los_hull_segment(start, end, v, &s->hull_data[v->hull]);
			}

			if (result == RR_LOS_BLOCKED)
				return result;

			if (result == RR_LOS_UNKNOWN)
				uncertain = 1;
		} else {
			if (node->left < 0 || node->right < 0 || n > 253)
				return RR_LOS_UNKNOWN;

			stack[n++] = node->left;
			stack[n++] = node->right;
		}
	}

	return uncertain ? RR_LOS_UNKNOWN : RR_LOS_CLEAR;
}

static int read_chunked(uint64_t at, void* out, size_t size) {
	if (!PL(at) || !out || !size)
		return 0;

	for (size_t offset = 0; offset < size;) {
		size_t n = size - offset;
		if (n > 0x10000)
			n = 0x10000;

		if (!rr_read(at + offset, (char*)out + offset, n))
			return 0;

		offset += n;
	}

	return 1;
}

static void* read_array(uint64_t array, size_t stride, unsigned limit, int* count) {
	uint64_t n = 0;
	*count = 0;
	if (!PL(array) || !rr_read(array + U_ARR_LEN, &n, 8) || n > limit || n > SIZE_MAX / stride)
		return nullptr;

	if (n == 0)
		return calloc(1, 1);

	void* p = malloc((size_t)n * stride);
	if (!p)
		return nullptr;

	if (!read_chunked(array + U_ARR_DATA, p, (size_t)n * stride)) {
		free(p);
		return nullptr;
	}

	*count = (int)n;
	return p;
}

static void* read_list_nodes(uint64_t list, size_t stride, unsigned limit, int* count, uint64_t* array_identity) {
	if (!u_is(list, "PhysicsLinkedListData"))
		return nullptr;

	uint64_t array = rr_u64(list + 0x10);
	if (array_identity)
		*array_identity = array;

	return read_array(array, stride, limit, count);
}

static void capture_free(rr_los_capture* c) {
	if (!c)
		return;

	rr_los_static* s = &c->geometry;
	if (s->hull_data) {
		for (int i = 0; i < s->hull_data_count; ++i)
			free(s->hull_data[i].planes);
	}

	free(s->hull_data);
	free(s->hulls);
	free(s->capsules);
	free(s->triangles);
	free(s->boxes);
	free(s->bodies);
	free(s->nodes);
	free(c);
}

static rr_los_capture* capture_static(uint64_t data) {
	if (!u_is(data, "PhysicsData"))
		return nullptr;

	uint64_t tree = rr_u64(data + 0x18);
	uint64_t shapes = rr_u64(data + 0x20);
	uint64_t bodies = rr_u64(data + 0x28);
	if (!u_is(tree, "BVHTreeData") ||
		!u_is(shapes, "PhysicsStaticShapesData"))
		return nullptr;

	rr_los_capture* c = (rr_los_capture*)calloc(1, sizeof(*c));
	if (!c)
		return nullptr;

	rr_los_static* s = &c->geometry;
	c->physics_data = data;
	c->tree_identity = tree;
	uint64_t tree_array = rr_u64(tree + 0x10);
	uint64_t shape_list[5] = { 0 };
	uint64_t shape_array[5] = { 0 };
	uint64_t body_array = 0;
	s->root = rr_i32(tree + 0x18);
	s->nodes = (rr_los_node*)read_array(tree_array, sizeof(*s->nodes), LOS_LIMIT_NODES, &s->node_count);
	s->bodies = (rr_los_body*)read_list_nodes(bodies, sizeof(*s->bodies), LOS_LIMIT_SHAPES, &s->body_count, &body_array);
	for (int i = 0; i < 5; ++i)
		shape_list[i] = rr_u64(shapes + 0x10 + (uint64_t)i * 8);

	s->boxes = (rr_los_box*)read_list_nodes(shape_list[0], sizeof(*s->boxes), LOS_LIMIT_SHAPES, &s->box_count, &shape_array[0]);
	s->triangles = (rr_los_tri*)read_list_nodes(shape_list[1], sizeof(*s->triangles), LOS_LIMIT_SHAPES, &s->triangle_count, &shape_array[1]);
	s->capsules = (rr_los_capsule*)read_list_nodes(shape_list[2], sizeof(*s->capsules), LOS_LIMIT_SHAPES, &s->capsule_count, &shape_array[2]);
	s->hulls = (rr_los_hull*)read_list_nodes(shape_list[3], sizeof(*s->hulls), LOS_LIMIT_SHAPES, &s->hull_count, &shape_array[3]);
	int count = 0;
	unsigned char* raw = (unsigned char*)read_list_nodes(shape_list[4], 96, LOS_LIMIT_HULLS, &count, &shape_array[4]);
	if (!s->nodes || !s->bodies || !s->boxes || !s->triangles || !s->capsules || !s->hulls || !raw ||
		s->root < -1 || s->root >= s->node_count) {
		free(raw);
		capture_free(c);
		return nullptr;
	}

	s->hull_data = (rr_los_hull_data*)calloc(count ? (size_t)count : 1, sizeof(*s->hull_data));
	s->hull_data_count = count;
	if (!s->hull_data) {
		free(raw);
		capture_free(c);
		return nullptr;
	}

	for (int i = 0; i < count; ++i) {
		const unsigned char* h = raw + (size_t)i * 96;
		uint64_t planes = 0;
		int n = 0;
		int faces = 0;
		memcpy(&faces, h + 8, 4);
		memcpy(&planes, h + 0x40, 8);
		memcpy(&n, h + 0x48, 4);
		if (!PL(planes) || n < 4 || n > 1024 || faces != n)
			continue;

		rr_los_plane* p = (rr_los_plane*)malloc((size_t)n * sizeof(*p));
		if (!p)
			continue;

		if (!read_chunked(planes, p, (size_t)n * sizeof(*p))) {
			free(p);
			continue;
		}

		s->hull_data[i].planes = p;
		s->hull_data[i].count = n;
	}

	free(raw);
	if (rr_u64(data + 0x18) != tree || rr_u64(data + 0x20) != shapes || rr_u64(data + 0x28) != bodies ||
		rr_u64(tree + 0x10) != tree_array || rr_i32(tree + 0x18) != s->root || rr_u64(bodies + 0x10) != body_array) {
		capture_free(c);
		return nullptr;
	}

	for (int i = 0; i < 5; ++i) {
		if (rr_u64(shapes + 0x10 + (uint64_t)i * 8) != shape_list[i] ||
			rr_u64(shape_list[i] + 0x10) != shape_array[i]) {
			capture_free(c);
			return nullptr;
		}
	}

	return c;
}

static void runtime_free(rr_los_runtime* r) {
	if (!r)
		return;

	if (r->terrains) {
		for (int i = 0; i < r->terrain_count; ++i)
			free(r->terrains[i].heights);
	}

	free(r->terrains);
	free(r->static_nodes);
	free(r->static_bodies);
	free(r->boxes);
	free(r->box_local_ids);
	free(r->locals);
	free(r->dynamic_items);
	free(r->dynamic_active);
	free(r->dynamic_bodies);
	free(r);
}

static rr_los_runtime* capture_runtime(uint64_t data) {
	if (!u_is(data, "PhysicsData"))
		return nullptr;

	uint64_t tree = rr_u64(data + 0x38);
	uint64_t shapes = rr_u64(data + 0x40);
	uint64_t bodies = rr_u64(data + 0x48);
	uint64_t grid = rr_u64(data + 0x58);
	uint64_t dynbodies = rr_u64(data + 0x68);
	if (!u_is(tree, "BVHTreeData") ||
		!u_is(shapes, "PhysicsShapesData") ||
		!u_is(grid, "PhysicsRegularGridData"))
		return nullptr;

	rr_los_runtime* r = (rr_los_runtime*)calloc(1, sizeof(*r));
	if (!r)
		return nullptr;

	uint64_t tree_array = rr_u64(tree + 0x10);
	uint64_t ba = 0;
	uint64_t da = 0;
	uint64_t ia = 0;
	uint64_t boxa = 0;
	uint64_t localids = 0;
	uint64_t locala = 0;
	uint64_t terraina = 0;
	r->static_root = rr_i32(tree + 0x18);
	r->static_nodes = (rr_los_node*)read_array(tree_array, sizeof(*r->static_nodes), LOS_LIMIT_NODES, &r->static_node_count);
	r->static_bodies = (rr_los_runtime_body*)read_list_nodes(bodies, sizeof(*r->static_bodies), LOS_LIMIT_SHAPES, &r->static_body_count, &ba);
	r->dynamic_bodies = (rr_los_runtime_body*)read_list_nodes(dynbodies, sizeof(*r->dynamic_bodies), LOS_LIMIT_SHAPES, &r->dynamic_body_count, &da);
	uint64_t items = rr_u64(grid + 0x38);
	r->dynamic_items = (rr_los_grid_item*)read_list_nodes(items, sizeof(*r->dynamic_items), LOS_LIMIT_SHAPES, &r->dynamic_item_count, &ia);
	uint64_t itemlinks = PL(items) ? rr_u64(items + 0x18) : 0;
	uint64_t next_array = PL(itemlinks) ? rr_u64(itemlinks + 0x20) : 0;
	int root = PL(itemlinks) ? rr_i32(itemlinks + 0x10) : -1;
	int active_count = PL(itemlinks) ? rr_i32(itemlinks + 0x28) : -1;
	int next_count = 0;
	int* next = (int*)read_array(next_array, sizeof(int), LOS_LIMIT_SHAPES, &next_count);
	int cursor = -1;
	int walked = 0;
	uint64_t boxlist = 0;
	uint64_t locallist = 0;
	uint64_t terrainlist = 0;
	int terrain_count = 0;
	unsigned char* rawterrain = nullptr;
	uint8_t* terrain_needed = nullptr;

	if (!u_is(itemlinks, "PhysicsLinkedListLinksData") || !r->dynamic_items || !next ||
		active_count < 0 || active_count > r->dynamic_item_count || next_count < r->dynamic_item_count) {
		free(next);
		goto fail;
	}

	r->dynamic_active = (uint8_t*)calloc(r->dynamic_item_count ? r->dynamic_item_count : 1, 1);
	if (!r->dynamic_active) {
		free(next);
		goto fail;
	}

	cursor = root;
	walked = 0;
	while (cursor >= 0 && cursor < r->dynamic_item_count && !r->dynamic_active[cursor] && walked <= active_count) {
		r->dynamic_active[cursor] = 1;
		++walked;
		cursor = next[cursor];
	}

	free(next);
	if (cursor != -1 || walked != active_count)
		goto fail;

	boxlist = rr_u64(shapes + 0x20);
	locallist = rr_u64(shapes + 0x60);
	if (!u_is(boxlist, "PhysicsShapeLinkedListData"))
		goto fail;

	boxa = rr_u64(boxlist + 0x10);
	localids = rr_u64(boxlist + 0x18);
	r->boxes = (rr_los_runtime_box*)read_array(boxa, sizeof(*r->boxes), LOS_LIMIT_SHAPES, &r->box_count);
	r->box_local_ids = (int*)read_array(localids, sizeof(int), LOS_LIMIT_SHAPES, &r->box_local_count);
	r->locals = (rr_los_local_transform*)read_list_nodes(locallist, sizeof(*r->locals), LOS_LIMIT_SHAPES, &r->local_count, &locala);
	if (!r->static_nodes || !r->static_bodies)
		goto fail;

	terrainlist = rr_u64(shapes + 0x48);
	rawterrain = (unsigned char*)read_list_nodes(terrainlist, 96, 65536, &terrain_count, &terraina);
	if (!rawterrain)
		goto fail;

	r->terrains = (rr_los_terrain*)calloc(terrain_count ? terrain_count : 1, sizeof(*r->terrains));
	r->terrain_count = terrain_count;
	if (!r->terrains) {
		free(rawterrain);
		goto fail;
	}

	terrain_needed = (uint8_t*)calloc(terrain_count ? terrain_count : 1, 1);
	if (!terrain_needed) {
		free(rawterrain);
		goto fail;
	}

	for (int i = 0; i < r->static_node_count; ++i) {
		rr_los_node* node = &r->static_nodes[i];
		if (node->left >= 0 || node->right >= 0 || node->body < 0 || node->body >= r->static_body_count)
			continue;

		rr_los_runtime_body* b = &r->static_bodies[node->body];
		if (b->enabled && b->fields[1] == i && b->shape == 7 && b->id >= 0 && b->id < terrain_count)
			terrain_needed[b->id] = 1;
	}

	for (int i = 0; i < terrain_count; ++i) {
		if (!terrain_needed[i])
			continue;

		const unsigned char* p = rawterrain + (size_t)i * 96;
		rr_los_terrain* t = &r->terrains[i];
		uint64_t heights = 0;
		int count = 0;
		memcpy(&t->size_x, p, 4);
		memcpy(&t->size_z, p + 4, 4);
		memcpy(&t->nx, p + 8, 4);
		memcpy(&t->nz, p + 12, 4);
		memcpy(&heights, p + 0x18, 8);
		memcpy(t->offset_min, p + 0x40, 12);
		memcpy(t->offset_max, p + 0x4c, 12);
		if (t->nx < 2 || t->nz < 2 || t->nx > 8192 || t->nz > 8192 || (uint64_t)t->nx * t->nz > 16777216u)
			continue;

		t->heights = (float*)read_array(heights, sizeof(float), 16777216u, &count);
		if (count != t->nx * t->nz) {
			free(t->heights);
			t->heights = nullptr;
		}
	}

	free(terrain_needed);
	free(rawterrain);
	if (!r->static_nodes || !r->static_bodies || !r->dynamic_bodies || !r->dynamic_items ||
		!r->boxes || !r->box_local_ids || !r->locals ||
		r->static_root < -1 || r->static_root >= r->static_node_count || r->box_local_count < r->box_count)
		goto fail;

	if (rr_u64(data + 0x38) != tree || rr_u64(data + 0x40) != shapes || rr_u64(data + 0x48) != bodies ||
		rr_u64(data + 0x58) != grid || rr_u64(data + 0x68) != dynbodies || rr_u64(tree + 0x10) != tree_array ||
		rr_i32(tree + 0x18) != r->static_root || rr_u64(bodies + 0x10) != ba || rr_u64(dynbodies + 0x10) != da ||
		rr_u64(grid + 0x38) != items || rr_u64(items + 0x10) != ia || rr_u64(items + 0x18) != itemlinks ||
		rr_u64(itemlinks + 0x20) != next_array || rr_i32(itemlinks + 0x10) != root ||
		rr_i32(itemlinks + 0x28) != active_count || rr_u64(shapes + 0x20) != boxlist ||
		rr_u64(boxlist + 0x10) != boxa || rr_u64(boxlist + 0x18) != localids ||
		rr_u64(shapes + 0x60) != locallist || rr_u64(locallist + 0x10) != locala ||
		rr_u64(shapes + 0x48) != terrainlist || rr_u64(terrainlist + 0x10) != terraina)
		goto fail;

	return r;

fail:
	runtime_free(r);
	return nullptr;
}

static int runtime_box(const rr_los_runtime* r, const rr_los_runtime_body* body, rr_los_box* out) {
	if (body->id < 0 || body->id >= r->box_count || body->id >= r->box_local_count)
		return 0;

	const rr_los_runtime_box* b = &r->boxes[body->id];
	memset(out, 0, sizeof(*out));
	out->width = b->width;
	out->height = b->height;
	out->length = b->length;
	out->hit = b->hit;
	out->surface = b->surface;
	memcpy(out->pos, body->pos, sizeof(out->pos));
	memcpy(out->rot, body->rot, sizeof(out->rot));
	int local = r->box_local_ids[body->id];
	if (local < 0)
		return 1;

	if (local >= r->local_count)
		return 0;

	const rr_los_local_transform* t = &r->locals[local];
	float x = body->rot[0];
	float y = body->rot[1];
	float z = body->rot[2];
	float w = body->rot[3];
	float norm = x * x + y * y + z * z + w * w;
	if (!std::isfinite(norm) || norm < 0.25f || norm > 2.25f)
		return 0;

	norm = 1.0f / sqrtf(norm);
	x *= norm;
	y *= norm;
	z *= norm;
	w *= norm;
	float px = t->pos[0];
	float py = t->pos[1];
	float pz = t->pos[2];
	if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz))
		return 0;

	float tx = 2.0f * (y * pz - z * py);
	float ty = 2.0f * (z * px - x * pz);
	float tz = 2.0f * (x * py - y * px);
	out->pos[0] += px + w * tx + (y * tz - z * ty);
	out->pos[1] += py + w * ty + (z * tx - x * tz);
	out->pos[2] += pz + w * tz + (x * ty - y * tx);
	float a = t->rot[0];
	float bq = t->rot[1];
	float c = t->rot[2];
	float d = t->rot[3];
	out->rot[0] = w * a + x * d + y * c - z * bq;
	out->rot[1] = w * bq - x * c + y * d + z * a;
	out->rot[2] = w * c + x * bq - y * a + z * d;
	out->rot[3] = w * d - x * a - y * bq - z * c;
	return 1;
}

static int body_ignored(const rr_los_runtime_body* b) {
	return !b->enabled || ((b->type & 30) == 4) || (b->type & 32) || (b->type & 128);
}

static int terrain_trace(const rr_los_node* node, const rr_los_runtime_body* b, const rr_los_terrain* t, rr_v3 a, rr_v3 z) {
	if (!t || !t->heights || t->nx < 2 || t->nz < 2 || !std::isfinite(t->size_x) ||
		!std::isfinite(t->size_z) || t->size_x <= 0.0f || t->size_z <= 0.0f)
		return RR_LOS_UNKNOWN;

	float ox = b->pos[0] + t->offset_min[0];
	float oz = b->pos[2] + t->offset_min[2];
	if (!std::isfinite(ox) || !std::isfinite(oz) || fabsf(node->min[0] - ox) > 1.0f ||
		fabsf(node->min[2] - oz) > 1.0f || fabsf(node->max[0] - (ox + t->size_x)) > 1.0f ||
		fabsf(node->max[2] - (oz + t->size_z)) > 1.0f)
		return RR_LOS_UNKNOWN;

	float dx = z.x - a.x;
	float dz = z.z - a.z;
	float dy = z.y - a.y;
	float enter = 0.0f;
	float exit_t = 1.0f;
	float base[2] = { a.x, a.z };
	float dir[2] = { dx, dz };
	float lo[2] = { ox, oz };
	float hi[2] = { ox + t->size_x, oz + t->size_z };

	for (int k = 0; k < 2; ++k) {
		if (fabsf(dir[k]) < 1e-8f) {
			if (base[k] < lo[k] || base[k] > hi[k])
				return RR_LOS_CLEAR;

			continue;
		}

		float u = (lo[k] - base[k]) / dir[k];
		float v = (hi[k] - base[k]) / dir[k];
		if (u > v) {
			float q = u;
			u = v;
			v = q;
		}

		if (u > enter)
			enter = u;

		if (v < exit_t)
			exit_t = v;

		if (enter > exit_t)
			return RR_LOS_CLEAR;
	}

	if (enter < 0.0f)
		enter = 0.0f;

	if (exit_t > 1.0f)
		exit_t = 1.0f;

	if (enter > exit_t)
		return RR_LOS_CLEAR;

	float sx = t->size_x / (float)(t->nx - 1);
	float sz = t->size_z / (float)(t->nz - 1);
	float px = a.x + enter * dx;
	float pz = a.z + enter * dz;
	int ix = (int)floorf((px - ox) / sx);
	int iz = (int)floorf((pz - oz) / sz);
	if (ix < 0)
		ix = 0;

	if (iz < 0)
		iz = 0;

	if (ix >= t->nx - 1)
		ix = t->nx - 2;

	if (iz >= t->nz - 1)
		iz = t->nz - 2;

	int stepx = dx > 0.0f ? 1 : (dx < 0.0f ? -1 : 0);
	int stepz = dz > 0.0f ? 1 : (dz < 0.0f ? -1 : 0);
	float cur = enter;

	for (int steps = 0; steps < t->nx + t->nz + 8 && cur <= exit_t + 1e-6f; ++steps) {
		if (ix < 0 || ix >= t->nx - 1 || iz < 0 || iz >= t->nz - 1)
			return cur >= exit_t - 1e-5f ? RR_LOS_CLEAR : RR_LOS_UNKNOWN;

		float next = exit_t;
		if (stepx) {
			float edge = ox + (float)(stepx > 0 ? ix + 1 : ix) * sx;
			float tt = (edge - a.x) / dx;
			if (tt >= cur - 1e-6f && tt < next)
				next = tt;
		}

		if (stepz) {
			float edge = oz + (float)(stepz > 0 ? iz + 1 : iz) * sz;
			float tt = (edge - a.z) / dz;
			if (tt >= cur - 1e-6f && tt < next)
				next = tt;
		}

		float maxh = -3.4e38f;
		for (int j = 0; j < 2; ++j) {
			for (int i = 0; i < 2; ++i) {
				float h1 = t->heights[(size_t)(iz + j) * t->nx + ix + i];
				float h2 = t->heights[(size_t)(ix + i) * t->nz + iz + j];
				if (!std::isfinite(h1) || !std::isfinite(h2))
					return RR_LOS_UNKNOWN;

				if (h1 > maxh)
					maxh = h1;

				if (h2 > maxh)
					maxh = h2;
			}
		}

		float y0 = a.y + cur * dy;
		float y1 = a.y + next * dy;
		if (!std::isfinite(y0) || !std::isfinite(y1) || fminf(y0, y1) <= b->pos[1] + maxh + 0.1f)
			return RR_LOS_UNKNOWN;

		if (next >= exit_t - 1e-7f)
			return RR_LOS_CLEAR;

		int advance_x = 0;
		int advance_z = 0;
		if (stepx) {
			float edge = ox + (float)(stepx > 0 ? ix + 1 : ix) * sx;
			float tt = (edge - a.x) / dx;
			advance_x = fabsf(tt - next) < 1e-5f;
		}

		if (stepz) {
			float edge = oz + (float)(stepz > 0 ? iz + 1 : iz) * sz;
			float tt = (edge - a.z) / dz;
			advance_z = fabsf(tt - next) < 1e-5f;
		}

		if (!advance_x && !advance_z)
			return RR_LOS_UNKNOWN;

		if (advance_x)
			ix += stepx;

		if (advance_z)
			iz += stepz;

		cur = next;
	}

	return RR_LOS_UNKNOWN;
}

static int runtime_trace(const rr_los_runtime* r, rr_v3 start, rr_v3 end) {
	if (!r || !r->static_nodes || !r->static_bodies || !r->dynamic_items || !r->dynamic_active ||
		!r->dynamic_bodies || r->static_root < -1 || r->static_root >= r->static_node_count)
		return RR_LOS_UNKNOWN;

	if (!finite3(start) || !finite3(end))
		return RR_LOS_UNKNOWN;

	int stack[256];
	int n = 0;
	int visited = 0;
	int uncertain = 0;
	if (r->static_root >= 0)
		stack[n++] = r->static_root;

	while (n) {
		int index = stack[--n];
		if (index < 0 || index >= r->static_node_count || ++visited > r->static_node_count)
			return RR_LOS_UNKNOWN;

		const rr_los_node* node = &r->static_nodes[index];
		int overlap = rr_los_aabb_segment(start, end, node->min, node->max);
		if (overlap == RR_LOS_UNKNOWN)
			return RR_LOS_UNKNOWN;

		if (overlap == RR_LOS_CLEAR)
			continue;

		if (node->left < 0 && node->right < 0) {
			if (node->body < 0 || node->body >= r->static_body_count) {
				uncertain = 1;
				continue;
			}

			const rr_los_runtime_body* b = &r->static_bodies[node->body];
			if (b->fields[1] != index) {
				uncertain = 1;
				continue;
			}

			if (body_ignored(b))
				continue;

			if (b->shape == 2) {
				rr_los_box box;
				if (!runtime_box(r, b, &box)) {
					uncertain = 1;
					continue;
				}

				if (box.hit & 64)
					continue;

				int hit = rr_los_box_segment(start, end, &box);
				if (hit == RR_LOS_BLOCKED)
					return hit;

				if (hit == RR_LOS_UNKNOWN)
					uncertain = 1;
			} else if (b->shape == 7 && b->id >= 0 && b->id < r->terrain_count) {
				int hit = terrain_trace(node, b, &r->terrains[b->id], start, end);
				if (hit == RR_LOS_UNKNOWN)
					uncertain = 1;
			} else {
				uncertain = 1;
			}
		} else {
			if (node->left < 0 || node->right < 0 || n > 253)
				return RR_LOS_UNKNOWN;

			stack[n++] = node->left;
			stack[n++] = node->right;
		}
	}

	for (int i = 0; i < r->dynamic_item_count; ++i) {
		const rr_los_grid_item* item = &r->dynamic_items[i];
		if (!r->dynamic_active[i])
			continue;

		int overlap = rr_los_aabb_segment(start, end, item->min, item->max);
		if (overlap == RR_LOS_UNKNOWN)
			return RR_LOS_UNKNOWN;

		if (overlap == RR_LOS_CLEAR)
			continue;

		if (item->body < 0 || item->body >= r->dynamic_body_count) {
			uncertain = 1;
			continue;
		}

		const rr_los_runtime_body* b = &r->dynamic_bodies[item->body];
		if (b->fields[1] != i) {
			uncertain = 1;
			continue;
		}

		if (!body_ignored(b))
			uncertain = 1;
	}

	return uncertain ? RR_LOS_UNKNOWN : RR_LOS_CLEAR;
}

static void clear_locked() {
	capture_free(g_los_static);
	runtime_free(g_los_runtime);
	g_los_static = nullptr;
	g_los_runtime = nullptr;
	g_los_world_id = 0;
	g_los_data_id = 0;
	g_los_static_time = 0;
	g_los_runtime_time = 0;
}

static int los_source(uint64_t* world_out, uint64_t* data_out) {
	uint64_t world = game_world_addr();
	uint64_t battle = 0;
	uint64_t current_battle = 0;
	game_scene_debug(&battle, nullptr, nullptr);
	if (!PL(world) || !u_is(battle, "BattleEntitiesModel") ||
		rr_u64(battle + RR_OFF_BATTLE_WORLD) != world)
		return 0;

	uint64_t scene = rr_u64(battle + 0x48);
	if (!u_is(scene, "PhysicsSceneModel"))
		return 0;

	uint64_t data = rr_u64(scene + 0x10);
	if (!u_is(data, "PhysicsData"))
		return 0;

	game_scene_debug(&current_battle, nullptr, nullptr);
	if (world != game_world_addr() || battle != current_battle)
		return 0;

	*world_out = world;
	*data_out = data;
	return 1;
}

static DWORD WINAPI los_worker(LPVOID unused) {
	(void)unused;
	DWORD last_static = 0;
	DWORD last_runtime = 0;

	while (InterlockedCompareExchange(&g_los_running, 0, 0)) {
		if (!g_cfg.los_on && !g_cfg.aa_los_on && !g_cfg.sa_los_on) {
			InterlockedExchange((volatile LONG*)&g_cfg.telem_los_state, 0);
			Sleep(100);
			continue;
		}

		uint64_t world = 0;
		uint64_t data = 0;
		if (!los_source(&world, &data)) {
			InterlockedExchange((volatile LONG*)&g_cfg.telem_los_state, 1);
			Sleep(100);
			continue;
		}

		uint64_t current_tree = rr_u64(data + 0x18);
		int current_root = PL(current_tree) ? rr_i32(current_tree + 0x18) : -1;
		rr_los_capture* retired = nullptr;
		AcquireSRWLockExclusive(&g_los_lock);
		if (world != g_los_world_id || data != g_los_data_id) {
			clear_locked();
			g_los_world_id = world;
			g_los_data_id = data;
			last_static = 0;
			last_runtime = 0;
		}

		if (g_los_static && (g_los_static->tree_identity != current_tree || g_los_static->geometry.root != current_root)) {
			retired = g_los_static;
			g_los_static = nullptr;
			g_los_static_time = 0;
			last_static = 0;
		}

		int has_static = g_los_static != nullptr;
		int has_runtime = g_los_runtime != nullptr;
		ReleaseSRWLockExclusive(&g_los_lock);
		capture_free(retired);

		DWORD now = GetTickCount();
		if ((!has_static && (!last_static || now - last_static >= 1000)) || (has_static && now - last_static >= 3000)) {
			last_static = now;
			rr_los_capture* candidate = capture_static(data);
			uint64_t w2 = 0;
			uint64_t d2 = 0;
			if (candidate && los_source(&w2, &d2) && world == w2 && data == d2) {
				AcquireSRWLockExclusive(&g_los_lock);
				if (g_los_world_id == world && g_los_data_id == data) {
					rr_los_capture* old = g_los_static;
					g_los_static = candidate;
					candidate = old;
					g_los_static_time = GetTickCount();
				}

				ReleaseSRWLockExclusive(&g_los_lock);
			}

			capture_free(candidate);
		}

		now = GetTickCount();
		if ((!has_runtime && (!last_runtime || now - last_runtime >= 500)) || (has_runtime && now - last_runtime >= 200)) {
			last_runtime = now;
			rr_los_runtime* candidate = capture_runtime(data);
			uint64_t w2 = 0;
			uint64_t d2 = 0;
			if (candidate && los_source(&w2, &d2) && world == w2 && data == d2) {
				AcquireSRWLockExclusive(&g_los_lock);
				if (g_los_world_id == world && g_los_data_id == data) {
					rr_los_runtime* old = g_los_runtime;
					g_los_runtime = candidate;
					candidate = old;
					g_los_runtime_time = GetTickCount();
				}

				ReleaseSRWLockExclusive(&g_los_lock);
			}

			runtime_free(candidate);
		}

		AcquireSRWLockShared(&g_los_lock);
		now = GetTickCount();
		int ready = g_los_static && g_los_runtime && g_los_world_id == world &&
			now - g_los_static_time < 5000 && now - g_los_runtime_time < 600;
		ReleaseSRWLockShared(&g_los_lock);
		InterlockedExchange((volatile LONG*)&g_cfg.telem_los_state, ready ? 2 : 1);
		Sleep(40);
	}

	AcquireSRWLockExclusive(&g_los_lock);
	clear_locked();
	ReleaseSRWLockExclusive(&g_los_lock);
	return 0;
}

int rr_los_start() {
	if (InterlockedCompareExchange(&g_los_running, 1, 0) != 0)
		return 1;

	g_los_thread = CreateThread(nullptr, 0, los_worker, nullptr, 0, nullptr);
	if (!g_los_thread) {
		InterlockedExchange(&g_los_running, 0);
		return 0;
	}

	return 1;
}

void rr_los_stop() {
	InterlockedExchange(&g_los_running, 0);
	if (g_los_thread) {
		WaitForSingleObject(g_los_thread, 5000);
		CloseHandle(g_los_thread);
		g_los_thread = nullptr;
	}
}

int rr_los_check(rr_v3 start, rr_v3 end) {
	int result = RR_LOS_UNKNOWN;
	AcquireSRWLockShared(&g_los_lock);
	DWORD now = GetTickCount();
	uint64_t world = game_world_addr();
	if (world && world == g_los_world_id && g_los_static && now - g_los_static_time < 5000) {
		int a = rr_los_static_trace(&g_los_static->geometry, start, end);
		if (a == RR_LOS_BLOCKED) {
			result = RR_LOS_BLOCKED;
		} else if (a == RR_LOS_CLEAR) {
			result = RR_LOS_CLEAR;
			if (g_los_runtime && now - g_los_runtime_time < 600 &&
				runtime_trace(g_los_runtime, start, end) == RR_LOS_BLOCKED)
				result = RR_LOS_BLOCKED;
		}
	}

	ReleaseSRWLockShared(&g_los_lock);
	return result;
}

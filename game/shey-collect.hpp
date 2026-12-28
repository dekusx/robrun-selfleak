#ifndef SHEY_COLLECT_HPP
#define SHEY_COLLECT_HPP

#include <cstdint>
#include <cstring>
#include "mem/mem.hpp"
#include "sdk/sdk.hpp"

struct shey_dict_row {
	int32_t hash;
	int32_t next;
	uint64_t key;
	uint64_t value;
};

/* Null field = readable absence; invalid address / failed read = error. */
inline int shey_ptr(uint64_t object, unsigned offset, uint64_t* value) {
	*value = 0;
	return PL(object) && rr_read(object + offset, value, sizeof(*value)) && (*value == 0 || PL(*value));
}

inline int shey_dict(uint64_t dict, int limit, shey_dict_row* rows, int* count) {
	unsigned char header[0x30];
	uint64_t array = 0;
	uint64_t length = 0;
	int32_t used = 0;
	int32_t free_count = 0;
	int32_t version = 0;
	int32_t after = 0;
	int n = 0;
	*count = 0;
	if (!PL(dict) || !rr_read(dict, header, sizeof(header)))
		return 0;

	memcpy(&array, header + 0x18, 8);
	memcpy(&used, header + 0x20, 4);
	memcpy(&free_count, header + 0x28, 4);
	memcpy(&version, header + 0x2C, 4);
	if (used < 0 || used > limit || free_count < 0 || free_count > used)
		return 0;

	if (!used)
		return 1;

	if (!PL(array) || !rr_read(array + 0x18, &length, 8) || length < static_cast<uint64_t>(used))
		return 0;

	size_t bytes = static_cast<size_t>(used) * sizeof(*rows);
	for (size_t off = 0; off < bytes;) {
		size_t chunk = bytes - off;
		if (chunk > 0x10000)
			chunk = 0x10000;

		if (!rr_read(array + 0x20 + off, reinterpret_cast<unsigned char*>(rows) + off, chunk))
			return 0;

		off += chunk;
	}

	if (!rr_read(dict + 0x2C, &after, 4) || after != version)
		return 0;

	for (int i = 0; i < used; ++i) {
		if (rows[i].hash >= 0 && PL(rows[i].value))
			rows[n++] = rows[i];
	}

	*count = n;
	return 1;
}

inline int shey_dict_field(uint64_t object, unsigned offset, int limit, shey_dict_row* rows, int* count) {
	uint64_t dict = 0;
	*count = 0;
	return shey_ptr(object, offset, &dict) && shey_dict(dict, limit, rows, count);
}

inline int shey_bool(uint64_t data, int* value) {
	uint8_t raw = 0;
	if (!u_is(data, "BoolData") || !rr_read(data + 0x18, &raw, 1) || raw > 1)
		return 0;

	*value = raw;
	return 1;
}

inline int shey_model_bool(uint64_t object, unsigned offset, int* value) {
	uint64_t model = 0;
	uint64_t data = 0;
	return shey_ptr(object, offset, &model) && shey_ptr(model, 0x10, &data) && shey_bool(data, value);
}

/* DescriptionModel<T>.Value is at +0x10 in the instantiated reference type. */
inline int shey_installed(uint64_t object, unsigned offset, int* installed) {
	uint64_t holder = 0;
	uint64_t desc = 0;
	*installed = 0;
	if (!shey_ptr(object, offset, &holder))
		return 0;

	if (!holder)
		return 1;

	if (!shey_ptr(holder, 0x10, &desc))
		return 0;

	*installed = desc != 0;
	return 1;
}

#endif

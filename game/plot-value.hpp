#ifndef PLOT_VALUE_HPP
#define PLOT_VALUE_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>

#define RR_PLOT_MAX_STRUCTS  18
#define RR_PLOT_MAX_INFOS    32
#define RR_PLOT_MAX_DECODERS 6
#define RR_PLOT_NAME_MAX     24
#define RR_PLOT_OWNER_MAX    56

enum { RR_PLOT_MAIN = 0, RR_PLOT_WALL = 1, RR_PLOT_OUTBUILDING = 2 };

struct rr_plot_struct {
	int kind;
	char name[RR_PLOT_NAME_MAX];
	int defense_points;
	int raided;
	int defense_empty;
	int raid_known;
	int defense_empty_known;
	int storages;
	int storages_stocked;
	int containers;
	int containers_stocked;
	int containers_known;
	int racks;
	int rack_cargo;
	long long rack_value;
	int bench_cargo;
	long long bench_value;
};

struct rr_plot_info {
	int32_t id;
	float x;
	float y;
	float z;
	char owner[RR_PLOT_OWNER_MAX];
	int known;
	int has_laundry;
	int dirty;
	int clean;
	int laundering;
	int laundering_known;
	char laundry_diag[40];
	int raid_known;
	int raided;
	int64_t raid_lock_ts;
	uint32_t structures_at;
	int nstructs;
	rr_plot_struct structs[RR_PLOT_MAX_STRUCTS];
};

struct rr_plot_totals {
	long long cash;
	long long cargo;
	long long total;
	int cargo_count;
	int storages;
	int storages_stocked;
	int containers;
	int containers_stocked;
};

inline void rr_plot_totals_compute(const rr_plot_info* info, rr_plot_totals* out) {
	int n = info->nstructs;
	memset(out, 0, sizeof(*out));
	if (n > RR_PLOT_MAX_STRUCTS)
		n = RR_PLOT_MAX_STRUCTS;

	if (info->has_laundry) {
		if (info->dirty > 0)
			out->cash += info->dirty;

		if (info->clean > 0)
			out->cash += info->clean;
	}

	for (int i = 0; i < n; ++i) {
		const rr_plot_struct* s = &info->structs[i];
		out->cargo += s->rack_value + s->bench_value;
		out->cargo_count += s->rack_cargo + s->bench_cargo;
		out->containers += s->containers;
		out->containers_stocked += s->containers_stocked;
		out->storages += s->storages;
		out->storages_stocked += s->storages_stocked;
	}

	out->total = out->cash + out->cargo;
}

inline int rr_decoders_needed(int defense_points, int decoder_points) {
	if (defense_points < 0 || decoder_points <= 0)
		return -1;

	return (defense_points + decoder_points - 1) / decoder_points;
}

inline void rr_fmt_money(char* out, size_t n, long long value) {
	char digits[24];
	int k = 0;
	size_t o = 0;
	unsigned long long v = value < 0 ? static_cast<unsigned long long>(-(value + 1)) + 1ULL : static_cast<unsigned long long>(value);
	if (!out || !n)
		return;

	do {
		digits[k++] = static_cast<char>('0' + static_cast<int>(v % 10ULL));
		v /= 10ULL;
	} while (v && k < 23);

	if (value < 0 && o + 1 < n)
		out[o++] = '-';

	if (o + 1 < n)
		out[o++] = '$';

	while (k > 0 && o + 1 < n) {
		out[o++] = digits[--k];
		int group = k % 3;
		if (k && !group && o + 1 < n)
			out[o++] = ',';
	}

	out[o] = 0;
}

#endif

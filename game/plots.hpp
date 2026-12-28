#ifndef PLOTS_HPP
#define PLOTS_HPP

#include <windows.h>
#include <cstdio>
#include <cstring>
#include "game/plot-value.hpp"
#include "game/shey-collect.hpp"
#include "game/shey-price.hpp"

struct shey_plot_cache {
	uint64_t plot;
	uint64_t main;
	uint64_t owner;
	DWORD structures_at;
	DWORD retry_at;
	DWORD laundry_at;
	DWORD raid_at;
	int have_structures;
	int have_laundry;
	int have_raid;
	rr_plot_info info;
};

static shey_plot_cache g_shey_plot_cache[256];
static uint64_t g_shey_plot_cache_world = 0;

inline void rr_plot_reset() {
	memset(g_shey_plot_cache, 0, sizeof(g_shey_plot_cache));
	g_shey_plot_cache_world = 0;
}

inline int shey_defense(uint64_t model, unsigned field) {
	uint64_t defense = 0;
	uint64_t holder = 0;
	uint64_t location = 0;
	int32_t points = 0;
	if (!shey_ptr(model, field, &defense) || !u_is(defense, "DefenseBlockPublicModel") || !shey_ptr(defense, 0x10, &holder) || !shey_ptr(holder, 0x10, &location) || !u_is(location, "LocationDefenseBlockDescription"))
		return -1;

	uint64_t desc = rr_shey_direct_func(location, 0x40, "DefenseBlockDescription");
	if (!desc || !rr_read(desc + 0x20, &points, 4) || static_cast<uint32_t>(points) > 1000u)
		return -1;

	return points;
}

inline int shey_cargo_value(uint64_t cargo, int* value) {
	*value = -1;
	if (!cargo)
		return 1;

	if (u_is(cargo, "CargoData")) {
		uint64_t reference = 0;
		if (!shey_ptr(cargo, 0x20, &reference))
			return 0;

		if (!reference)
			return 1;

		if (!shey_ptr(reference, 0x18, &cargo))
			return 0;

		if (!cargo)
			return 1;
	}

	int32_t reward = 0;
	if (!u_is(cargo, "CargoDescription") || !rr_read(cargo + 0x34, &reward, 4) || static_cast<uint32_t>(reward) > 100000000u)
		return 0;

	*value = reward;
	return 1;
}

inline int shey_cargo_reference(uint64_t reference, int* count, long long* total) {
	uint64_t cargo = 0;
	int value = -1;
	if (reference && !shey_ptr(reference, 0x18, &cargo))
		return 0;

	if (!shey_cargo_value(cargo, &value))
		return 0;

	if (value >= 0) {
		++(*count);
		*total += value;
	}

	return 1;
}

inline int shey_rack_cargo(uint64_t inventory, int* count, long long* total) {
	shey_dict_row rows[64];
	int n = 0;
	if (!shey_dict_field(inventory, 0x10, 64, rows, &n))
		return 0;

	for (int i = 0; i < n; ++i) {
		uint64_t cargo = 0;
		int value = -1;
		if (!u_is(rows[i].value, "CargoInventorySlotModel") || !shey_ptr(rows[i].value, 0x10, &cargo) || !shey_cargo_value(cargo, &value))
			return 0;

		if (value >= 0) {
			++(*count);
			*total += value;
		}
	}

	return 1;
}

inline int shey_workbenches(uint64_t structure, unsigned field, int kind, int* count, long long* total) {
	static const char* const classes[] = {
		"CargoOpenWorkbenchModel",
		"CargoExchangeWorkbenchModel",
		"CargoProductionWorkbenchModel",
		"CargoChargeWorkbenchModel"
	};
	static const char* const slot_classes[] = {
		"CargoOpenWorkbenchSlotModel",
		"CargoExchangeWorkbenchSlotModel",
		"CargoProductionWorkbenchResultCargoSlotModel"
	};
	static const unsigned slot_fields[] = { 0x28, 0x40, 0x60, 0x40 };

	shey_dict_row benches[64];
	shey_dict_row slots[64];
	uint64_t dict = 0;
	if (!shey_ptr(structure, field, &dict))
		return 0;

	/* Production has a direct dictionary; the other groups are model wrappers. */
	if (kind != 2 && !shey_ptr(dict, 0x10, &dict))
		return 0;

	int n = 0;
	if (!shey_dict(dict, 64, benches, &n))
		return 0;

	for (int i = 0; i < n; ++i) {
		uint64_t bench = benches[i].value;
		uint64_t wrapper = 0;
		if (!u_is(bench, classes[kind]) || !shey_ptr(bench, slot_fields[kind], &wrapper))
			return 0;

		if (kind == 3) {
			if (!shey_rack_cargo(wrapper, count, total))
				return 0;

			continue;
		}

		int m = 0;
		if (!shey_dict_field(wrapper, 0x10, 64, slots, &m))
			return 0;

		for (int j = 0; j < m; ++j) {
			uint64_t holder = 0;
			uint64_t reference = 0;
			if (!u_is(slots[j].value, slot_classes[kind]) || !shey_ptr(slots[j].value, kind == 2 ? 0x18 : 0x10, &holder))
				return 0;

			if (holder && !shey_ptr(holder, kind == 2 ? 0x10 : 0x20, &reference))
				return 0;

			if (!shey_cargo_reference(reference, count, total))
				return 0;
		}
	}

	return 1;
}

inline int shey_table_cargo(uint64_t structure, int outbuilding, rr_plot_struct* s) {
	uint64_t table = 0;
	uint64_t reward = 0;
	uint64_t reference = 0;
	if (!shey_ptr(structure, 0x30, &table) || !u_is(table, "CollectionTableModel") || !shey_ptr(table, 0x30, &reward) || !u_is(reward, "CollectionTableRewardModel") || !shey_ptr(reward, 0x10, &reference) || !shey_cargo_reference(reference, &s->bench_cargo, &s->bench_value))
		return 0;

	return shey_workbenches(structure, outbuilding ? 0xB0 : 0xC0, 0, &s->bench_cargo, &s->bench_value) && shey_workbenches(structure, outbuilding ? 0xB8 : 0xC8, 1, &s->bench_cargo, &s->bench_value) && (!outbuilding || (shey_workbenches(structure, 0xC8, 2, &s->bench_cargo, &s->bench_value) && shey_workbenches(structure, 0xD0, 3, &s->bench_cargo, &s->bench_value)));
}

inline int shey_structure(uint64_t model, int kind, rr_plot_struct* s) {
	shey_dict_row rows[64];
	int n = 0;
	int installed = 0;
	int empty = 0;
	uint64_t inventory = 0;
	uint64_t defense = 0;
	int outbuilding = kind == RR_PLOT_OUTBUILDING;

	memset(s, 0, sizeof(*s));
	s->kind = kind;
	snprintf(s->name, sizeof(s->name), "%s", outbuilding ? "Outbuilding" : (kind == RR_PLOT_WALL ? "Wall" : "House"));
	s->defense_points = shey_defense(model, outbuilding ? 0x98 : (kind == RR_PLOT_WALL ? 0x58 : 0xA8));
	if (shey_ptr(model, outbuilding ? 0x98 : (kind == RR_PLOT_WALL ? 0x58 : 0xA8), &defense)) {
		s->raid_known = shey_model_bool(defense, 0x20, &s->raided);
		s->defense_empty_known = shey_model_bool(defense, 0x28, &s->defense_empty);
	}

	if (kind == RR_PLOT_WALL)
		return 1;

	if (!shey_dict_field(model, outbuilding ? 0x50 : 0x40, 64, rows, &n))
		return 0;

	for (int i = 0; i < n; ++i) {
		if (!u_is(rows[i].value, "StorageBoxModel") || !shey_installed(rows[i].value, 0x20, &installed))
			return 0;

		if (!installed)
			continue;

		if (!shey_model_bool(rows[i].value, 0x38, &empty))
			return 0;

		++s->storages;
		if (!empty)
			++s->storages_stocked;
	}

	if (!outbuilding) {
		s->containers_known = shey_dict_field(model, 0x90, 64, rows, &n);
		if (s->containers_known) {
			for (int i = 0; i < n; ++i) {
				if (!u_is(rows[i].value, "PlotContainerModel") || !shey_model_bool(rows[i].value, 0x40, &empty)) {
					s->containers_known = 0;
					break;
				}

				++s->containers;
				if (!empty)
					++s->containers_stocked;
			}
		}

		if (!s->containers_known) {
			s->containers = 0;
			s->containers_stocked = 0;
		}
	}

	if (!shey_dict_field(model, outbuilding ? 0x60 : 0x50, 64, rows, &n))
		return 0;

	for (int i = 0; i < n; ++i) {
		if (!u_is(rows[i].value, "ShelvingModel") || !shey_installed(rows[i].value, 0x18, &installed))
			return 0;

		if (!installed)
			continue;

		++s->racks;
		if (!shey_ptr(rows[i].value, 0x20, &inventory) || !shey_rack_cargo(inventory, &s->rack_cargo, &s->rack_value))
			return 0;
	}

	return shey_table_cargo(model, outbuilding, s);
}

inline int shey_plot_structures(uint64_t plot, uint64_t main, rr_plot_info* out) {
	shey_dict_row rows[16];
	uint64_t wall = 0;
	int n = 0;
	int installed = 0;
	out->nstructs = 0;
	if (!u_is(main, "MainBuildingModel") || !shey_structure(main, RR_PLOT_MAIN, &out->structs[0]))
		return 0;

	out->nstructs = 1;
	if (!shey_ptr(plot, 0x68, &wall))
		return 0;

	if (wall) {
		if (!shey_installed(wall, 0x10, &installed))
			return 0;

		if (installed) {
			if (!u_is(wall, "CompoundWallModel") || !shey_structure(wall, RR_PLOT_WALL, &out->structs[out->nstructs]))
				return 0;

			++out->nstructs;
		}
	}

	if (!shey_dict_field(plot, 0x78, 16, rows, &n))
		return 0;

	for (int i = 0; i < n; ++i) {
		if (!u_is(rows[i].value, "OutbuildingModel") || !shey_installed(rows[i].value, 0x10, &installed))
			return 0;

		if (!installed)
			continue;

		if (out->nstructs >= RR_PLOT_MAX_STRUCTS)
			return 0;

		rr_plot_struct* s = &out->structs[out->nstructs];
		if (!shey_structure(rows[i].value, RR_PLOT_OUTBUILDING, s))
			return 0;

		snprintf(s->name, sizeof(s->name), "Outbuilding %d", i + 1);
		++out->nstructs;
	}

	return 1;
}

inline int shey_laundry(uint64_t main, rr_plot_info* out) {
	uint64_t model = 0;
	uint64_t data = 0;
	uint64_t dirty = 0;
	uint64_t clean = 0;
	uint64_t active = 0;
	int32_t d = 0;
	int32_t c = 0;
	if (!shey_ptr(main, 0x60, &model) || !u_is(model, "MoneyWorkbenchModel") || !shey_ptr(model, 0x10, &data) || !u_is(data, "MoneyWorkbenchData") || !shey_ptr(data, 0x20, &dirty) || !shey_ptr(data, 0x28, &clean) || !u_is(dirty, "CashAmountData") || !u_is(clean, "CashAmountData") || !rr_read(dirty + 0x18, &d, 4) || !rr_read(clean + 0x18, &c, 4) || d < 0 || c < 0)
		return 0;

	out->dirty = d;
	out->clean = c;
	out->has_laundry = 1;
	out->laundering = 0;
	out->laundering_known = 0;
	if (shey_ptr(data, 0x38, &active))
		out->laundering_known = shey_bool(active, &out->laundering);

	return 1;
}

inline int shey_raid(uint64_t plot_data, rr_plot_info* out) {
	uint64_t main = 0;
	uint64_t raided = 0;
	uint64_t timestamp = 0;
	int value = 0;
	int64_t ts = 0;
	if (!shey_ptr(plot_data, 0x58, &main) || !u_is(main, "MainBuildingData") || !shey_ptr(main, 0x88, &raided) || !shey_bool(raided, &value) || !shey_ptr(main, 0x80, &timestamp) || !u_is(timestamp, "TimestampData") || !rr_read(timestamp + 0x18, &ts, 8))
		return 0;

	out->raid_known = 1;
	out->raided = value;
	out->raid_lock_ts = ts;
	return 1;
}

inline int shey_plot_read(uint64_t world, uint64_t plot, DWORD now, rr_plot_info* out) {
	uint64_t data = 0;
	uint64_t main = 0;
	uint64_t owner_data = 0;
	uint64_t owner = 0;
	if (g_shey_plot_cache_world != world) {
		rr_plot_reset();
		g_shey_plot_cache_world = world;
	}

	if (!u_is(plot, "PlotModel") || !shey_ptr(plot, 0x10, &data) || !u_is(data, "PlotData") || !shey_ptr(plot, 0x58, &main) || !shey_ptr(data, 0x28, &owner_data) || !u_is(owner_data, "PublicIdData") || !rr_read(owner_data + 0x18, &owner, 8))
		return 0;

	shey_plot_cache* c = nullptr;
	for (int i = 0; i < 256; ++i) {
		if (g_shey_plot_cache[i].plot == plot) {
			c = &g_shey_plot_cache[i];
			break;
		}
	}

	if (!c) {
		for (int i = 0; i < 256; ++i) {
			if (!g_shey_plot_cache[i].plot) {
				c = &g_shey_plot_cache[i];
				break;
			}
		}
	}

	if (!c)
		c = &g_shey_plot_cache[(plot >> 4) % 256];

	if (c->plot != plot || c->main != main || c->owner != owner) {
		memset(c, 0, sizeof(*c));
		c->plot = plot;
		c->main = main;
		c->owner = owner;
	}

	rr_plot_info fresh{};
	if (shey_laundry(main, &fresh)) {
		c->info.has_laundry = 1;
		c->info.dirty = fresh.dirty;
		c->info.clean = fresh.clean;
		c->info.laundering = fresh.laundering;
		c->info.laundering_known = fresh.laundering_known;
		c->laundry_at = now;
		c->have_laundry = 1;
	}

	if (c->have_laundry && static_cast<DWORD>(now - c->laundry_at) < 1000) {
		out->has_laundry = 1;
		out->dirty = c->info.dirty;
		out->clean = c->info.clean;
		out->laundering = c->info.laundering;
		out->laundering_known = c->info.laundering_known;
	} else {
		snprintf(out->laundry_diag, sizeof(out->laundry_diag), "laundry unavailable");
	}

	if (shey_raid(data, &fresh)) {
		c->info.raided = fresh.raided;
		c->info.raid_lock_ts = fresh.raid_lock_ts;
		c->raid_at = now;
		c->have_raid = 1;
	}

	if (c->have_raid && static_cast<DWORD>(now - c->raid_at) < 1000) {
		out->raid_known = 1;
		out->raided = c->info.raided;
		out->raid_lock_ts = c->info.raid_lock_ts;
	}

	if ((!c->have_structures || static_cast<DWORD>(now - c->structures_at) >= 1000) && (!c->retry_at || static_cast<DWORD>(now - c->retry_at) >= 200)) {
		c->retry_at = now;
		if (shey_plot_structures(plot, main, &fresh)) {
			if (!fresh.structs[0].containers_known && c->have_structures) {
				fresh.structs[0].containers = c->info.structs[0].containers;
				fresh.structs[0].containers_stocked = c->info.structs[0].containers_stocked;
			}

			c->info.nstructs = fresh.nstructs;
			memcpy(c->info.structs, fresh.structs, sizeof(fresh.structs));
			c->structures_at = now;
			c->have_structures = 1;
		}
	}

	if (c->have_structures) {
		out->nstructs = c->info.nstructs;
		memcpy(out->structs, c->info.structs, sizeof(out->structs));
		out->structures_at = c->structures_at;
		if (out->raid_known) {
			out->structs[0].raided = out->raided;
			out->structs[0].raid_known = 1;
		}
	}

	out->known = c->have_structures || out->has_laundry;
	return 1;
}

inline int rr_plot_decoders(uint64_t references, int* points, int max) {
	static const int tiers[3] = { 1, 3, 5 };
	int n = max < 3 ? max : 3;
	(void)references;
	if (!points || n <= 0)
		return 0;

	for (int i = 0; i < n; ++i)
		points[i] = tiers[i];

	return n;
}

#endif

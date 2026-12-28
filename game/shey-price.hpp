#ifndef SHEY_PRICE_HPP
#define SHEY_PRICE_HPP

#include <climits>
#include <cmath>
#include <cstdint>
#include "mem/mem.hpp"
#include "sdk/sdk.hpp"

inline uint64_t rr_shey_direct_func(uint64_t object, unsigned off, const char* result_class) {
	if (!PL(object))
		return 0;

	uint64_t fn = rr_u64(object + off);
	if (!PL(fn))
		return 0;

	uint64_t target = rr_u64(fn + 0x20);
	if (!PL(target))
		return 0;

	uint64_t value = rr_u64(target + 0x10);
	return u_is(value, result_class) ? value : 0;
}

inline int rr_shey_item_price(uint64_t item) {
	uint8_t type = 0;
	uint8_t sellable = 0;
	uint64_t modifier = 0;
	int32_t base = 0;

	if (!u_is(item, "InventoryItemDescription") || !rr_read(item + 0x95, &sellable, 1) || sellable != 1 || !rr_read(item + 0x20, &type, 1))
		return -1;

	if (type == 0) {
		uint64_t fn = rr_u64(item + 0x68);
		if (!PL(fn))
			return -1;

		uint64_t target = rr_u64(fn + 0x20);
		if (!PL(target))
			return -1;

		uint64_t ammo = rr_u64(target + 0x38);
		if (!u_is(ammo, "AmmoDescription") || !rr_read(ammo + 0x20, &base, sizeof(base)))
			return -1;

		modifier = rr_shey_direct_func(ammo, 0x28, "InventoryItemSellPriceModifier");
	} else {
		uint64_t fn = rr_u64(item + 0x78);
		uint64_t sell = rr_u64(item + 0x88);
		if (!PL(fn) || !PL(sell))
			return -1;

		uint64_t target = rr_u64(fn + 0x20);
		if (!PL(target) || rr_u64(sell + 0x20) != target || rr_u64(target + 0x10) != item || !rr_read(target + 0x18, &base, sizeof(base)))
			return -1;

		modifier = rr_shey_direct_func(item, 0x80, "InventoryItemSellPriceModifier");
	}

	float factor = 0.0f;
	if (static_cast<uint32_t>(base) > 1000000000u || !PL(modifier) || !rr_read(modifier + 0x20, &factor, sizeof(factor)) || !std::isfinite(factor) || factor < 0.0f || factor > 10.0f)
		return -1;

	float product = static_cast<float>(base) * factor;
	if (!std::isfinite(product) || product > 2147483648.0f)
		return -1;

	float rounded = rintf(product);
	if (rounded >= 2147483648.0f)
		return INT32_MIN;

	return static_cast<int32_t>(rounded);
}

#endif

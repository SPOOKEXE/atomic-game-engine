#include "resources/TextureResidencyPlan.hpp"

#include <algorithm>
#include <numeric>

namespace engine::render::detail {
	size_t PlanResidency(std::span<ResidencyItem> items, size_t fixed, size_t budget) {
		// A chain and the one that replaces it are both held for a while, and the coarser is a
		// quarter of the finer. Bringing in what is asked for does not move the reserve.
		size_t reserve = 0, total = fixed;
		for (ResidencyItem &item : items) {
			item.Wanted = std::min(item.Wanted, item.Tail);
			item.Soon = std::min(item.Soon, item.Wanted);
			item.Target = item.Asked ? std::min(item.Soon, item.Resident) : item.Wanted;
			reserve = std::max(reserve, item.ChainBytes[item.Target] / 4);
			total += item.ChainBytes[item.Target];
		}
		budget -= std::min(budget, reserve);
		if (total <= budget) return total;

		std::vector<uint32_t> order(items.size());
		std::iota(order.begin(), order.end(), 0u);
		std::stable_sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
			return items[a].Priority < items[b].Priority;
		});
		const auto coarsen = [&](ResidencyItem &item, uint32_t level) {
			total -= item.ChainBytes[item.Target] - item.ChainBytes[level];
			item.Target = level;
		};
		for (const auto keep : {&ResidencyItem::Soon, &ResidencyItem::Wanted})
			for (const uint32_t index : order) {
				if (total <= budget) return total;
				if (items[index].Target < items[index].*keep) coarsen(items[index], items[index].*keep);
			}
		for (const auto limit : {&ResidencyItem::Base, &ResidencyItem::Tail})
			for (bool moved = true; moved && total > budget;) {
				moved = false;
				for (const uint32_t index : order) {
					if (total <= budget) return total;
					if (items[index].Target >= items[index].*limit) continue;
					coarsen(items[index], items[index].Target + 1);
					moved = true;
				}
			}
		return total;
	}
}

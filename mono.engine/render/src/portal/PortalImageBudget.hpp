#pragma once

#include <algorithm>
#include <cstdint>
#include <span>

namespace engine::render {
	// One nested image's requested allocation.
	struct PortalChildBudget {
		uint64_t Pixels = 0;
	};
	struct PortalChildExtentFit {
		uint32_t MaximumExtent = 0;
		uint32_t Width = 0;
		uint32_t Height = 0;
		uint64_t Pixels = 0;
	};

	// Fits a child image into its fair slice, preserving aspect within pixel rounding.
	inline bool FitPortalChildExtent(
		uint32_t width,
		uint32_t height,
		uint64_t pixelBudget,
		uint32_t pixelMultiplier,
		PortalChildExtentFit &fit
	) {
		if (width == 0 || height == 0 || pixelMultiplier == 0 || pixelBudget < pixelMultiplier) return false;
		const uint32_t longest = std::max(width, height);
		uint32_t lower = 1;
		uint32_t upper = longest;
		uint32_t accepted = 0;
		while (lower <= upper) {
			const uint32_t extent = lower + (upper - lower) / 2;
			const uint32_t fittedWidth = std::max(1u, uint32_t(uint64_t(width) * extent / longest));
			const uint32_t fittedHeight = std::max(1u, uint32_t(uint64_t(height) * extent / longest));
			const uint64_t pixels = uint64_t(fittedWidth) * fittedHeight * pixelMultiplier;
			if (pixels <= pixelBudget) {
				accepted = extent;
				lower = extent + 1;
			} else {
				upper = extent - 1;
			}
		}
		if (accepted == 0) return false;
		fit.MaximumExtent = accepted;
		fit.Width = std::max(1u, uint32_t(uint64_t(width) * accepted / longest));
		fit.Height = std::max(1u, uint32_t(uint64_t(height) * accepted / longest));
		fit.Pixels = uint64_t(fit.Width) * fit.Height * pixelMultiplier;
		return true;
	}

	// Plans one equal child allowance, matching the runtime's recursive limit.
	// Refuses when the largest child does not fit its fair share.
	inline bool PlanPortalChildBudgets(
		std::span<const PortalChildBudget> children,
		uint64_t availablePixels,
		bool hasLocalSurface,
		uint32_t &childBudget,
		uint64_t &localPixels
	) {
		const size_t admitted = children.size();
		uint64_t largest = 0;
		for (const auto &child : children)
			largest = std::max(largest, child.Pixels);
		const size_t localShares = hasLocalSurface ? 1 : 0;
		if (admitted != 0 && largest > availablePixels / (admitted + localShares)) return false;
		childBudget = admitted == 0 ? 0 : uint32_t(availablePixels / (admitted + localShares));
		localPixels = availablePixels - uint64_t(childBudget) * admitted;
		return true;
	}
}

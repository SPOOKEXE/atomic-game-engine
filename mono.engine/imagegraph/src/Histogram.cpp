#include <engine/core/Profiling.hpp>
#include <engine/imagegraph/Histogram.hpp>

#include <algorithm>

namespace engine::imagegraph {
	Histogram Measure(const Image &image) {
		Histogram histogram;
		if (image.Format != OutputFormat::RGBA8 || !image.IsValid()) return histogram;
		ENGINE_PROFILE_CAT("image graph histogram", core::ProfileCategory::Images);
		for (size_t pixel = 0; pixel + 4 <= image.Pixels.size(); pixel += 4) {
			if (image.Pixels[pixel + 3] == std::byte{0}) continue;
			for (size_t channel = 0; channel < 4; ++channel)
				++histogram.Bins[channel][static_cast<uint8_t>(image.Pixels[pixel + channel])];
			++histogram.Pixels;
		}
		return histogram;
	}

	std::array<double, 2> LevelsRange(const Histogram &histogram, double clip) {
		const uint64_t skip =
			static_cast<uint64_t>(std::clamp(clip, 0.0, 0.49) * static_cast<double>(histogram.Pixels));
		size_t low = 255, high = 0;
		if (histogram.Pixels == 0) return {0, 1};
		for (size_t channel = 0; channel < 3; ++channel) {
			const auto &bins = histogram.Bins[channel];
			size_t first = 0, last = 255;
			for (uint64_t seen = bins[first]; seen <= skip; seen += bins[first])
				++first;
			for (uint64_t seen = bins[last]; seen <= skip; seen += bins[last])
				--last;
			low = std::min(low, first);
			high = std::max(high, last);
		}
		if (low >= high) return {0, 1};
		return {static_cast<double>(low) / 255.0, static_cast<double>(high) / 255.0};
	}
}

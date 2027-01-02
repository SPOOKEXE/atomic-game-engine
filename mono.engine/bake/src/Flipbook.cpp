#include <engine/bake/Flipbook.hpp>

#include <cmath>
#include <utility>
#include <vector>

namespace engine::bake {

	bool RetimeFlipbook(assets::TextureData &texture, float rate, std::string &failure) {
		if (texture.FlipbookFrameDurations.empty()) {
			// A rate on a still image is a number nothing reads.
			if (rate > 0.0f && texture.IsFlipbook()) texture.FlipbookFrameRate = rate;
			return true;
		}
		if (!std::isfinite(rate) || rate <= 0.0f) {
			failure = "a flipbook needs a finite positive rate";
			return false;
		}
		const std::vector<float> &durations = texture.FlipbookFrameDurations;
		double total = 0.0;
		for (const float duration : durations)
			total += duration;
		const double scale = static_cast<double>(durations.size()) / rate / total;
		std::vector<float> retimed;
		retimed.reserve(durations.size());
		// A runtime adds these up in single precision, so each step must still
		// move the clock.
		float end = 0.0f;
		for (const float duration : durations) {
			const float changed = static_cast<float>(duration * scale);
			const float next = end + changed;
			if (!std::isfinite(changed) || changed <= 0.0f || !std::isfinite(next) || next <= end) {
				failure = "the new rate loses a frame duration";
				return false;
			}
			retimed.push_back(changed);
			end = next;
		}
		texture.FlipbookFrameDurations = std::move(retimed);
		return true;
	}

	bool MarkFlipbook(
		assets::TextureData &texture, uint8_t side, uint16_t frames, float rate, std::string &failure
	) {
		// Static atlas metadata only means something for the texture a particle
		// shader samples. A mask has no alpha to keep, and an existing flipbook
		// has facts of its own that must not be erased.
		const uint32_t cells = static_cast<uint32_t>(side) * side;
		const bool powerOfTwoSide = side == 1 || side == 2 || side == 4 || side == 8 || side == 16;
		if (texture.Format != assets::TextureFormat::RGBA8 || texture.IsFlipbook() || !powerOfTwoSide ||
			frames == 0 || frames > cells || !std::isfinite(rate) || rate <= 0.0f || rate >= 1000.0f ||
			texture.Width % side != 0 || texture.Height % side != 0) {
			failure = "it is not a valid static RGBA flipbook atlas";
			return false;
		}
		texture.FlipbookSide = side;
		texture.FlipbookFrames = frames;
		texture.FlipbookFrameRate = rate;
		return true;
	}
}

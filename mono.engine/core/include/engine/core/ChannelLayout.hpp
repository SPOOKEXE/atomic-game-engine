#pragma once

// Which of an image's four channels repeat each other or never change.
//
// Most masks, noises and heights carry one value copied into red, green and blue with an
// opaque alpha. Such an image needs one stored channel, not four. The layout says where each
// channel comes from, so a store can keep the distinct ones and a sampler can rebuild the rest.
//
//     const core::ChannelLayout grey = core::ChannelLayout::Grey();
//     grey.Components();          // 1
//     grey.Source(0);             // the stored component is read from red
//
// @tier L1 · shared

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace engine::core {

	// Where red, green, blue and alpha are read from.
	struct ChannelLayout {
		// The channel is zero everywhere.
		static constexpr int8_t ZERO = -1;
		// The channel is one everywhere.
		static constexpr int8_t ONE = -2;

		// Stored component of each channel, or ZERO or ONE. Components are numbered in the
		// order the channels first use them.
		std::array<int8_t, 4> From{0, 1, 2, 3};

		// Compares the four channels.
		bool operator==(const ChannelLayout &) const = default;

		// One value in red, green and blue, alpha one.
		static constexpr ChannelLayout Grey() {
			return {{0, 0, 0, ONE}};
		}

		// One value in red, the other colours zero, alpha one: what a one-channel format samples as.
		static constexpr ChannelLayout Red() {
			return {{0, ZERO, ZERO, ONE}};
		}

		// Builds a layout from one tag per channel: equal tags share a component. ZERO and ONE
		// keep their meaning, and any other value is a tag.
		template <class Tag> static constexpr ChannelLayout FromTags(const std::array<Tag, 4> &tags) {
			ChannelLayout layout;
			int8_t next = 0;
			for (size_t channel = 0; channel < 4; ++channel) {
				if (tags[channel] == Tag(ZERO) || tags[channel] == Tag(ONE)) {
					layout.From[channel] = static_cast<int8_t>(tags[channel]);
					continue;
				}
				const size_t first = static_cast<size_t>(
					std::find(tags.begin(), tags.begin() + channel, tags[channel]) - tags.begin()
				);
				layout.From[channel] = first < channel ? layout.From[first] : next++;
			}
			return layout;
		}

		// How many components an image with this layout stores, zero for a constant image.
		constexpr uint32_t Components() const {
			return static_cast<uint32_t>(std::max<int>(*std::max_element(From.begin(), From.end()) + 1, 0));
		}

		// The first channel that reads a stored component, or the component itself when none does.
		constexpr uint32_t Source(uint32_t component) const {
			for (uint32_t channel = 0; channel < 4; ++channel)
				if (From[channel] == static_cast<int8_t>(component)) return channel;
			return component;
		}

		// Whether an image of layout `other` can be stored in this layout without losing a value.
		constexpr bool Holds(const ChannelLayout &other) const {
			for (size_t channel = 0; channel < 4; ++channel) {
				if (From[channel] < 0 && other.From[channel] != From[channel]) return false;
				for (size_t earlier = 0; earlier < channel; ++earlier)
					if (From[channel] >= 0 && From[channel] == From[earlier] &&
						other.From[channel] != other.From[earlier])
						return false;
			}
			return true;
		}
	};
}

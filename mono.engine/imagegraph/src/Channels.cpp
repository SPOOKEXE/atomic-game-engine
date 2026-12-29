#include <engine/core/Profiling.hpp>
#include <engine/imagegraph/Channels.hpp>

#include <algorithm>
#include <cmath>

namespace engine::imagegraph {
	namespace {
		using core::ChannelLayout;
		constexpr int8_t ZERO = ChannelLayout::ZERO, ONE = ChannelLayout::ONE;
		// Tags of the four channels. Two channels with one tag hold the same value in every pixel.
		using Tags = std::array<int, 4>;

		bool Constant(int tag) {
			return tag < 0;
		}
		// Resampling weights colour by alpha, so a colour channel that is one everywhere becomes
		// zero where the result is clear. Red, green and blue stay equal where they were equal.
		Tags Weighted(const Tags &input, bool opaque) {
			if (opaque) return input;
			Tags tags = input;
			for (size_t channel = 0; channel < 3; ++channel)
				if (tags[channel] == ONE) tags[channel] = 100;
			// Alpha is not weighted, so it no longer equals a colour channel it matched.
			tags[3] = 101;
			return tags;
		}
		double Apply(MathOperation operation, double a, double b) {
			switch (operation) {
			case MathOperation::Add:
				return a + b;
			case MathOperation::Subtract:
				return a - b;
			case MathOperation::Multiply:
				return a * b;
			case MathOperation::Divide:
				return b == 0 ? 0 : a / b;
			case MathOperation::Minimum:
				return std::min(a, b);
			case MathOperation::Maximum:
				return std::max(a, b);
			case MathOperation::Power:
				return std::pow(std::max(a, 0.0), b);
			}
			return a;
		}
		Tags MathTags(const Math &node, const Tags &a, const Tags *b) {
			Tags tags = a;
			for (size_t channel = 0; channel < 4; ++channel) {
				if ((node.Channels & (1u << channel)) == 0) continue;
				const double value = node.Value[channel];
				if (Constant(a[channel]) && (b == nullptr || Constant((*b)[channel]))) {
					const double left = a[channel] == ONE ? 1 : 0;
					const double right = b == nullptr ? value : (*b)[channel] == ONE ? 1 : 0;
					const double result = Apply(node.Operation, left, right);
					if (result <= 0 || result >= 1) {
						tags[channel] = result <= 0 ? ZERO : ONE;
						continue;
					}
				}
				// Equal operands give equal results; the first channel that has them names the tag.
				size_t first = 0;
				while (first < channel &&
					   ((node.Channels & (1u << first)) == 0 || a[first] != a[channel] ||
						(b == nullptr ? node.Value[first] != value : (*b)[first] != (*b)[channel])))
					++first;
				tags[channel] = 100 + static_cast<int>(first);
			}
			return tags;
		}
		Tags RampTags(const Ramp &node) {
			Tags tags{};
			for (size_t channel = 0; channel < 4; ++channel) {
				const auto same = [&](size_t other) {
					return std::all_of(node.Stops.begin(), node.Stops.end(), [&](const RampStop &stop) {
						return stop.Colour[channel] == stop.Colour[other];
					});
				};
				const auto only = [&](uint8_t value) {
					return std::all_of(node.Stops.begin(), node.Stops.end(), [&](const RampStop &stop) {
						return stop.Colour[channel] == value;
					});
				};
				size_t first = 0;
				while (first < channel && !same(first))
					++first;
				tags[channel] = only(0) ? ZERO : only(255) ? ONE : static_cast<int>(first);
			}
			return tags;
		}
		// Blending writes clear pixels where neither input covers, and nothing is clear over an
		// opaque background.
		Tags BlendTags(const Blend &node, const Tags &back, const Tags &front, bool masked) {
			const bool opaque = back[3] == ONE || (front[3] == ONE && node.Opacity >= 1 && !masked);
			Tags tags{0, 1, 2, opaque ? ONE : 3};
			for (size_t channel = 0; channel < 3; ++channel) {
				for (size_t earlier = 0; earlier < channel; ++earlier)
					if (back[earlier] == back[channel] && front[earlier] == front[channel]) {
						tags[channel] = tags[earlier];
						break;
					}
				if (back[channel] == ZERO && front[channel] == ZERO) tags[channel] = ZERO;
			}
			return tags;
		}

		Tags NodeTags(const Operation &operation, std::span<const Tags> inputs) {
			const Tags grey{0, 0, 0, ONE}, all{0, 1, 2, 3};
			return std::visit(
				[&](const auto &node) -> Tags {
					using T = std::decay_t<decltype(node)>;
					if constexpr (std::is_same_v<T, Solid>) {
						Tags tags{};
						for (size_t channel = 0; channel < 4; ++channel)
							tags[channel] = node.Colour[channel] == 0	  ? int(ZERO)
											: node.Colour[channel] == 255 ? int(ONE)
																		  : int(node.Colour[channel]);
						return tags;
					} else if constexpr (std::is_same_v<T, Noise> || std::is_same_v<T, Voronoi> ||
										 std::is_same_v<T, Gradient> || std::is_same_v<T, Wave> ||
										 std::is_same_v<T, Phasor>)
						return grey;
					else if constexpr (std::is_same_v<T, Polar>)
						return {0, 1, ZERO, ONE};
					else if constexpr (std::is_same_v<T, Ramp>)
						return RampTags(node);
					else if constexpr (std::is_same_v<T, Flip>)
						return inputs[0];
					else if constexpr (std::is_same_v<T, Resize> || std::is_same_v<T, Blur> ||
									   std::is_same_v<T, Warp>)
						return Weighted(inputs[0], inputs[0][3] == ONE);
					else if constexpr (std::is_same_v<T, Crop> || std::is_same_v<T, Transform>)
						return Weighted(inputs[0], false);
					else if constexpr (std::is_same_v<T, Lookup>)
						return Weighted(
							inputs[0],
							inputs[0][3] == ONE && inputs[1][3] == ONE && node.Wrap != LookupWrap::Transparent
						);
					else if constexpr (std::is_same_v<T, Blend>)
						return BlendTags(node, inputs[0], inputs[1], inputs.size() == 3);
					else if constexpr (std::is_same_v<T, Math>)
						return MathTags(node, inputs[0], inputs.size() == 2 ? &inputs[1] : nullptr);
					else if constexpr (std::is_same_v<T, Levels> || std::is_same_v<T, Invert> ||
									   std::is_same_v<T, Curves>) {
						Tags tags = inputs[0];
						for (size_t channel = 0; channel < 4; ++channel) {
							if ((node.Channels & (1u << channel)) == 0) continue;
							if constexpr (std::is_same_v<T, Invert>)
								if (Constant(tags[channel])) {
									tags[channel] = tags[channel] == ZERO ? ONE : ZERO;
									continue;
								}
							// One function on every selected channel keeps equal channels equal.
							tags[channel] += 100;
						}
						return tags;
					} else if constexpr (std::is_same_v<T, Channels>) {
						Tags tags{};
						for (size_t channel = 0; channel < 4; ++channel) {
							const auto &pick = node.Picks[channel];
							if (pick.Input < 0) {
								tags[channel] = pick.Input == -1 ? ZERO : ONE;
								continue;
							}
							const int tag = inputs[size_t(pick.Input)][pick.Channel];
							tags[channel] = Constant(tag) ? tag : pick.Input * 4 + tag;
						}
						return tags;
					} else if constexpr (std::is_same_v<T, Reduce>) {
						if (node.Map == ReduceMap::Data) return inputs[0];
						if (node.Map == ReduceMap::Colour) return Weighted(inputs[0], inputs[0][3] == ONE);
						if (node.Map == ReduceMap::Roughness) {
							Tags tags = inputs[0];
							for (size_t channel = 0; channel < 4; ++channel)
								if (node.Channels & (1u << channel)) tags[channel] += 100;
							return tags;
						}
						return {0, 1, 2, inputs[0][3] == ONE && node.Map == ReduceMap::Normal ? int(ONE) : 3};
					} else if constexpr (std::is_same_v<T, NormalBlend>)
						return {0, 1, 2, inputs[0][3] == ONE ? int(ONE) : 3};
					else if constexpr (std::is_same_v<T, Project>)
						return Weighted(inputs[0], false);
					else if constexpr (std::is_same_v<T, NormalMap>)
						return {0, 1, 2, ONE};
					else if constexpr (std::is_same_v<T, MeshAttribute> || std::is_same_v<T, MeshMap>) {
						const auto tile = MeshTileLayout(node);
						return {tile.From[0], tile.From[1], tile.From[2], tile.From[3]};
					} else
						return all;
				},
				operation
			);
		}
	}

	ChannelLayout MeshTileLayout(const Operation &operation) {
		if (const auto *map = std::get_if<MeshMap>(&operation)) {
			if (map->Map == MeshMapKind::Position || map->Map == MeshMapKind::Normal ||
				map->Map == MeshMapKind::Id)
				return {};
			return {{0, 0, 0, 1}};
		}
		// One component fills red, green and blue; alpha is the coverage.
		const auto *attribute = std::get_if<MeshAttribute>(&operation);
		if (attribute == nullptr || attribute->Components.empty()) return {};
		if (attribute->Components.size() == 1) return {{0, 0, 0, 1}};
		const auto &components = attribute->Components;
		Tags tags{components[0], components[1], components.size() > 2 ? int(components[2]) : int(ZERO), 3};
		return ChannelLayout::FromTags(tags);
	}

	void ChannelLayouts(
		const Document &document,
		const Plan &plan,
		std::span<const ChannelLayout> sources,
		std::vector<ChannelLayout> &out
	) {
		ENGINE_PROFILE("imagegraph channel layouts");
		out.assign(document.Nodes.size(), {});
		for (const size_t index : plan.Order) {
			const auto &node = document.Nodes[index];
			if (std::holds_alternative<Source>(node.Value)) {
				if (index < sources.size()) out[index] = sources[index];
				continue;
			}
			std::array<Tags, Limits::MaximumInputs> inputs{};
			const auto &upstream = plan.Inputs[index];
			for (size_t input = 0; input < upstream.size(); ++input)
				for (size_t channel = 0; channel < 4; ++channel)
					inputs[input][channel] = out[upstream[input]].From[channel];
			out[index] =
				ChannelLayout::FromTags(NodeTags(node.Value, std::span(inputs).first(upstream.size())));
		}
	}
}

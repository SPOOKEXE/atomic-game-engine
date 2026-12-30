#pragma once

#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <span>
#include <string_view>
#include <vector>

namespace engine::imagegraph::detail {
	// Intermediate bytes per pixel for a document's precision.
	inline size_t StorageBytes(Precision precision) {
		return precision == Precision::Wide ? 8 : 4;
	}
	// Cells round a pixel's own that may hold a copy that covers it.
	inline int64_t ScatterReach(const Scatter &node) {
		return int64_t(std::ceil(0.5 * std::hypot(node.SizeX, node.SizeY)));
	}
	// Declared work per output pixel, checked against Limits::MaximumPixelWork.
	inline uint64_t WorkPerPixel(const Operation &operation) {
		return std::visit(
			[](const auto &value) -> uint64_t {
				using T = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<T, Blend>) return 2;
				if constexpr (std::is_same_v<T, Resize> || std::is_same_v<T, Transform> ||
							  std::is_same_v<T, Warp> || std::is_same_v<T, imagegraph::Lookup>)
					return value.Filter == Sampling::Bilinear ? 4 : 1;
				if constexpr (std::is_same_v<T, Project>)
					return (value.Filter == Sampling::Bilinear ? 4 : 1) *
						   (value.Shape == ProjectionShape::Box ? 3 : 1);
				if constexpr (std::is_same_v<T, Reduce>) return uint64_t(1) << (2 * value.Levels);
				if constexpr (std::is_same_v<T, Noise>)
					return uint64_t(value.Octaves) *
						   (value.Type == NoiseType::Gabor ? 9 * uint64_t(value.Impulses) : 4);
				if constexpr (std::is_same_v<T, Voronoi>)
					return value.Feature == VoronoiFeature::Edge ? 34 : 9;
				if constexpr (std::is_same_v<T, Wave>)
					return value.Distortion != 0 ? 1 + uint64_t(value.Detail) * 4 : 1;
				// Each wave, and the noise that turns it.
				if constexpr (std::is_same_v<T, Phasor>) return 9 * uint64_t(value.Impulses) * 5;
				if constexpr (std::is_same_v<T, Blur>) return 2 * (2 * uint64_t(std::ceil(value.Radius)) + 1);
				if constexpr (std::is_same_v<T, NormalMap>) return 4;
				// What the GPU looks at round a pixel, four stamp pixels for a copy that covers it.
				if constexpr (std::is_same_v<T, Scatter>) {
					const uint64_t across = 2 * uint64_t(ScatterReach(value)) + 1;
					return across * across * value.Copies + 4;
				}
				if constexpr (std::is_same_v<T, MeshAttribute> || std::is_same_v<T, MeshMap>)
					return 1 + uint64_t(value.Padding);
				return 1;
			},
			operation
		);
	}
	// Which input supplies a non-generator's extent: image.lookup takes its Vector input's
	// and image.project its Position input's.
	inline size_t ExtentInput(const Operation &operation) {
		return std::holds_alternative<imagegraph::Lookup>(operation) ||
					   std::holds_alternative<Project>(operation)
				   ? 1
				   : 0;
	}
	// Generators and resampling operations declare their extent; the rest take the first input's.
	inline ImageExtent Extent(const Operation &operation, const ImageExtent &input, size_t bytesPerPixel) {
		return std::visit(
			[&](const auto &value) -> ImageExtent {
				using T = std::decay_t<decltype(value)>;
				if constexpr (std::is_same_v<T, Solid> || std::is_same_v<T, Resize> ||
							  std::is_same_v<T, Crop> || std::is_same_v<T, Transform> ||
							  std::is_same_v<T, Noise> || std::is_same_v<T, Voronoi> ||
							  std::is_same_v<T, Gradient> || std::is_same_v<T, Wave> ||
							  std::is_same_v<T, MeshAttribute> || std::is_same_v<T, MeshCapsules> ||
							  std::is_same_v<T, MeshMap> || std::is_same_v<T, Scatter> ||
							  std::is_same_v<T, Phasor> || std::is_same_v<T, Polar>)
					return {value.Width, value.Height, size_t(value.Width) * value.Height * bytesPerPixel};
				else if constexpr (std::is_same_v<T, Reduce>) {
					const uint32_t width = std::max(input.Width >> value.Levels, 1u),
								   height = std::max(input.Height >> value.Levels, 1u);
					return {width, height, size_t(width) * height * bytesPerPixel};
				} else
					return {input.Width, input.Height, size_t(input.Width) * input.Height * bytesPerPixel};
			},
			operation
		);
	}
	// Whether the input in `slot` must share the canvas of the input that gives the extent.
	inline bool MatchingInput(const Operation &operation, size_t slot) {
		if (std::holds_alternative<Project>(operation)) return slot > 0;
		return std::holds_alternative<Blend>(operation) || std::holds_alternative<Math>(operation) ||
			   std::holds_alternative<Channels>(operation) || std::holds_alternative<Warp>(operation) ||
			   std::holds_alternative<NormalBlend>(operation) || std::holds_alternative<Reduce>(operation);
	}
	// A depth-first order over the nodes `targets` reach that keeps few images live:
	// at each node the input whose subtree peaks highest above what it leaves runs first.
	inline std::vector<size_t>
	LiveOrder(const Plan &plan, std::span<const size_t> targets, const std::vector<ImageExtent> &extents) {
		std::vector<uint64_t> peak(extents.size());
		std::vector<uint8_t> needed(extents.size());
		std::vector<std::vector<size_t>> inputs(extents.size());
		for (const size_t target : targets)
			needed[target] = 1;
		for (auto node = plan.Order.rbegin(); node != plan.Order.rend(); ++node)
			if (needed[*node])
				for (const size_t input : plan.Inputs[*node])
					needed[input] = 1;
		for (const size_t node : plan.Order) {
			if (!needed[node]) continue;
			inputs[node] = plan.Inputs[node];
			std::stable_sort(inputs[node].begin(), inputs[node].end(), [&](size_t a, size_t b) {
				return peak[a] - extents[a].Bytes > peak[b] - extents[b].Bytes;
			});
			uint64_t held = 0;
			for (const size_t input : inputs[node]) {
				peak[node] = std::max(peak[node], held + peak[input]);
				held += extents[input].Bytes;
			}
			peak[node] = std::max(peak[node], held + extents[node].Bytes);
		}
		std::vector<size_t> order;
		std::vector<uint8_t> visited(extents.size());
		const std::function<void(size_t)> visit = [&](size_t node) {
			if (visited[node]) return;
			visited[node] = 1;
			for (const size_t input : inputs[node])
				visit(input);
			order.push_back(node);
		};
		for (const size_t target : targets)
			visit(target);
		return order;
	}
	// Readers of each node inside `order`, counting one per connected input.
	inline std::vector<uint32_t> Readers(const Plan &plan, const std::vector<size_t> &order) {
		std::vector<uint32_t> readers(plan.Inputs.size());
		for (const size_t node : order)
			for (const size_t input : plan.Inputs[node])
				++readers[input];
		return readers;
	}
	// Peak bytes when `order` runs and each image is freed after its last reader.
	inline uint64_t
	LiveBytes(const Plan &plan, const std::vector<size_t> &order, const std::vector<ImageExtent> &extents) {
		std::vector<uint32_t> readers = Readers(plan, order);
		uint64_t live = 0, peak = 0;
		for (const size_t node : order) {
			live += extents[node].Bytes;
			peak = std::max(peak, live);
			for (const size_t input : plan.Inputs[node])
				if (--readers[input] == 0) live -= extents[input].Bytes;
		}
		return peak;
	}
	// Prepare for several outputs at once: Order covers all of them, Target and Output are the
	// first one's. Refusal preserves out.
	bool PrepareOutputs(
		const Document &,
		const Plan &,
		std::span<const std::string_view> outputs,
		std::span<const SourceExtent>,
		ExecutionPlan &out,
		Diagnostic &
	);
}

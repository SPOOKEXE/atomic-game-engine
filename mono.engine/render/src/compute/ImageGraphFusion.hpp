#pragma once

// Draws many image graph nodes in one dispatch.
//
// The one-node shader writes every node into an image that the next node reads. Most nodes
// look at their own pixel alone, so a run of them can be one shader that keeps the values in
// registers. What reads elsewhere in an image (a warp, a lookup, a normal) needs that image
// finished, so a graph becomes a few passes and not one.
//
// A shader holds the graph's structure: kinds, options, sizes, stored channels. Values, seeds,
// colours and stops come from a uniform block, so a moving input never compiles anything.
//
//     ImageGraphFusionInput input{order, inputs, numbers, images, kept, wide};
//     const auto passes = FuseImageGraph(input);           // once a structure
//     PackImageGraphNumbers(passes[0], numbers, values);   // each time it is drawn
//
// Nothing here touches a device. Private to `render`.
//
// @tier L12 · client

#include "compute/ImageGraphGpu.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::render {
	// What is drawn. All but `Order` are indexed by document node.
	struct ImageGraphFusionInput {
		// The nodes to draw, each after those it reads.
		std::span<const size_t> Order;
		std::span<const std::vector<size_t>> Inputs;
		std::span<const ImageGraphGpuUniforms> Numbers;
		// The image of each node here and of each one these read.
		std::span<const ImageGraphGpuImage> Images;
		// Nodes whose image something reads later. The graph's target is one.
		std::span<const uint8_t> Kept;
		// The document keeps 16 bits a channel.
		bool Wide = false;
	};

	// What a pass may hold. SDL binds this many images, and a driver shows this much of a block.
	struct ImageGraphFusionLimits {
		static constexpr size_t NODES = 48;
		static constexpr size_t READS = 16;
		static constexpr size_t WRITES = 8;
		static constexpr size_t NUMBERS = 4096 / 16;
	};

	// Equal for two inputs that get the same passes, whatever their numbers are.
	uint64_t ImageGraphFusionKey(const ImageGraphFusionInput &input);

	// Cuts the nodes into passes, in the order to draw them, with their shaders.
	std::vector<ImageGraphFusedPass> FuseImageGraph(const ImageGraphFusionInput &input);

	// The uniform block of a pass that has a source.
	void PackImageGraphNumbers(
		const ImageGraphFusedPass &pass,
		std::span<const ImageGraphGpuUniforms> numbers,
		std::vector<std::array<uint32_t, 4>> &out
	);

	// Whether a kind is left to the one-node shader: it reads whole areas, or takes two passes.
	bool DrawsAlone(const ImageGraphGpuUniforms &numbers);
}

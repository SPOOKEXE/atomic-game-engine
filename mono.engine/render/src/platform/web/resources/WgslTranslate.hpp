#pragma once

// SPIR-V made fit for a WGSL writer.
//
// WebGPU takes no other language than WGSL, and SDL's WebGPU backend numbers bindings its own
// way. The words the engine compiles for Vulkan differ in both, so they pass here first and
// `mono.browserclient/wgsl` turns the result into text.
//
// Nothing here needs a browser. Only a browser build has a use for it.
//
// @tier L12 · client

#include <engine/render/resources/ShaderCompiler.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::render {
	// Splits combined samplers, numbers the bindings as SDL documents for WGSL, and rewrites the
	// instructions a WGSL writer refuses.
	//
	// @param samplers How many combined samplers the pipeline binds for this stage.
	// @param error Why nothing came back. Untouched on success.
	// @return Empty for words that cannot be rewritten.
	// @threadsafe
	std::vector<uint32_t>
	PrepareForWgsl(std::span<const uint32_t> words, ShaderStage stage, uint32_t samplers, std::string &error);
}

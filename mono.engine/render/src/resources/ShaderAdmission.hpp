#pragma once

// What a shader module has to prove before it reaches the driver.
//
// A driver compiles SPIR-V on the promise that it is valid and that it reads only
// what the pipeline binds, and it checks neither. A game writes shaders and a
// content origin serves compiled ones, so both are checked here.

#include <engine/render/resources/ShaderCompiler.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace engine::render {

	// How many of each input a pipeline binds for one stage, as SDL's shader and
	// compute pipeline descriptions count them.
	struct ShaderSlots {
		uint32_t Samplers = 0;
		uint32_t ReadBuffers = 0;
		uint32_t WriteTextures = 0;
		uint32_t Uniforms = 0;
	};

	// Whether compiled words from outside the process are a module a driver may be
	// given: valid by the specification, with `entryPoint` as its one entry point
	// for `stage`, and asking for no device extension.
	//
	// @return why not, or nothing when it is admitted.
	std::optional<std::string>
	AdmitShaderModule(std::span<const uint32_t> spirv, ShaderStage stage, std::string_view entryPoint);

	// Whether every resource the module uses is one the pipeline binds, at the
	// set and slot SDL gives it. Takes valid words: compiled here, or admitted.
	//
	// @return why not, or nothing when it is admitted.
	std::optional<std::string> AdmitShaderBindings(std::span<const uint32_t> spirv, const ShaderSlots &slots);

	// `AdmitShaderBindings`, with a refusal logged against the shader's name.
	//
	// @return whether the module was admitted.
	bool
	ReachesOnlyItsSlots(std::string_view name, std::span<const uint32_t> spirv, const ShaderSlots &slots);
}

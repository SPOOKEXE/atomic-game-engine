#pragma once

// Checks compiled shader words before a driver or a reflector is given them.
//
// @tier L12 · client

#include <engine/render/resources/ShaderCompiler.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace engine::render {
	// What a pipeline binds for one shader stage. The device object is created with
	// the same counts, and a module that reads past them reads nothing it was given.
	struct ShaderSlots {
		uint32_t Samplers = 0;
		uint32_t StorageBuffers = 0;
		uint32_t Uniforms = 0;
		// Written images, which only a compute stage has.
		uint32_t WrittenImages = 0;
	};

	// Why words that came from outside are not one valid Vulkan 1.0 module of `stage`
	// with `entryPoint` as its only entry point, or ask for a device extension, or
	// nothing.
	//
	// Files on disk are checked like those from a server: a downloaded game is files on
	// disk. A baked program of 54 KB takes about 12 ms of processor time, so a module that
	// passed is remembered by its hash until the process ends. What `ShaderPrograms` keeps
	// on disk was checked before it was written and is not checked again.
	//
	// @threadsafe
	std::optional<std::string> AdmitShaderModule(
		std::span<const uint32_t> spirv, ShaderStage stage, std::string_view entryPoint = "main"
	);

	// Why a valid module reads something the draw or dispatch does not bind, or nothing.
	// Source is as free to declare a slot as a compiled module is, so both are checked.
	std::optional<std::string>
	AdmitShaderSlots(std::span<const uint32_t> spirv, ShaderStage stage, const ShaderSlots &slots);
}

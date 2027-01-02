#pragma once

// Which programs one assembled shader is, for whoever compiles or bakes it.

#include <engine/assets/ContentHash.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
	// Every compile one assembled `ShaderScript` needs.
	struct CompiledAssembly {
		ShaderCompilation Forward;
		ShaderCompilation GBuffer;
		ShaderCompilation Bake;
		// `ContentPrograms[index]` lands at `Content[index - 1]`.
		std::array<ShaderCompilation, CONTENT_PROGRAM_COUNT - 1> Content;
		std::array<ShaderCompilation, VERTEX_STAGE_COUNT> Vertex;
	};

	// One compile of one script; `Out` points into its `CompiledAssembly`.
	struct CompileTask {
		std::string_view Source;
		ShaderStage Stage = ShaderStage::Fragment;
		std::string_view Name;
		ShaderCompilation *Out = nullptr;
	};

	// Appends the compiles `assembled` needs. An assembly error needs none.
	void PlanCompiles(
		const ShaderAssembly &assembled,
		std::string_view name,
		CompiledAssembly &out,
		std::vector<CompileTask> &tasks
	);

	// What a baked program is filed under: its stage and the whole GLSL it was
	// compiled from.
	std::string ProgramKey(ShaderStage stage, std::string_view source);
}

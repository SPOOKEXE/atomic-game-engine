#pragma once

// Where the engine's built-in shaders are, once they have been staged.
//
// The GLSL lives in this module's `shaders/` directory and ships as it is, under
// `<assets>/shaders/resources/`. The build compiles all of it as a check, and
// `engine::render::MakeBuiltInShader` compiles it again on the machine that draws with it.
// Nothing here opens a file or talks to a device: this is the one place that knows the name
// the build stages under, so that a consumer spells a shader's file name and nothing else.
//
// @tier L11 - client

#include <filesystem>
#include <string_view>

namespace engine::resources {

	// The name the build stages this module's shaders under.
	//
	// Spelled once. `_mono_add_shaders` derives the staged directory from the
	// module name, so a rename of the module is a rename of a runtime path, and
	// a second spelling of it would be the one that was not changed with it.
	inline constexpr std::string_view SHADER_MODULE = "resources";

	// What a device takes a shader as.
	enum class ShaderForm {
		// SPIR-V, for SDL's Vulkan backend.
		SpirV,

		// Metal Shading Language, for SDL's Metal backend. Translated from the
		// SPIR-V by `engine::msl`.
		Msl,
	};

	// The staged GLSL of a built-in.
	//
	// @param name The file name, such as `opaque.vert`.
	// @return `<assets>/shaders/resources/<name>`. Not checked for existence - a missing
	//         built-in is a build that did not stage, and the caller that opens it is the
	//         one that can say what it wanted. Empty for a name that holds a separator, a
	//         drive or a NUL.
	std::filesystem::path Shader(std::string_view name);

	// What the build gave the compiler beside the text, one a line: `define NAME VALUE` for
	// every shader, and `optimise <file>` for each one built with the optimiser.
	std::filesystem::path ShaderSettings();
}

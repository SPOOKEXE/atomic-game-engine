#pragma once

// The engine's own shaders, compiled from the GLSL that ships with a program.
//
// The build compiles every one of them as well, so a shader that does not compile fails the
// build and not the frame. What ships is the text: `resources::Shader` names the file, and
// `ShaderPrograms` keeps the words, so each is compiled once on a machine.
//
// The text and the effort are what `glslc` was given, and so are the words that come out.
// `engine.render.builtinshaders` holds the two to each other.
//
// @tier L12 · client

#include <engine/render/resources/ShaderCompiler.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
	// One built-in as the compiler takes it: its includes pasted in and the build's defines set.
	struct BuiltInText {
		std::string Source;
		ShaderStage Stage = ShaderStage::Fragment;
		ShaderEffort Effort = ShaderEffort::None;

		// Why there is no text. Empty when there is one.
		std::string Error;
	};

	// @param name The GLSL file name, such as `opaque.vert`.
	BuiltInText ReadBuiltInShader(std::string_view name);

	// The program of a built-in. A name that ships with no program, or a text that does not
	// compile, answers a failed one that says why.
	//
	// @return Never null.
	// @threadsafe
	std::shared_ptr<const ShaderCompilation> MakeBuiltInShader(std::string_view name);

	// The same as the bytes SDL takes. Reports a failure and answers nothing for it.
	//
	// @threadsafe
	std::vector<uint8_t> BuiltInShaderCode(std::string_view name);
}

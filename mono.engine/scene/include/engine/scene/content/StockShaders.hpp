#pragma once

// The surface shaders the engine ships as source, named `engine.Burn` and so on.
//
// `Material.Shader` selects one by name in any world, and `ShaderTextOf` answers
// with this text when the world holds nothing of that name. They are ordinary
// authored surfaces, so `SetMaterialParameter` sets their `#pragma parameter`
// values and a `ShaderScript` of the same name replaces one.
//
// The files are `mono.engine/scene/shaders/<name>.glsl`, embedded at build time.
// They live here and not beside the renderer's own shaders because a server reads
// their parameters.
//
// @tier L7 · shared
// @since v0.27

#include <optional>
#include <span>
#include <string_view>

namespace engine::scene {

	// One shipped shader file: its file name and its text.
	struct StockShaderFile {
		std::string_view File;
		std::string_view Source;

		// The name a `Material` selects it with: the file name without `.glsl`.
		constexpr std::string_view Name() const {
			return File.substr(0, File.rfind('.'));
		}
	};

	// Every shipped surface shader, sorted by name. Defined in a source the build
	// generates.
	std::span<const StockShaderFile> StockShaderFiles();

	// The text of the shipped surface shader of that name, or nothing.
	std::optional<std::string_view> StockSurfaceShader(std::string_view name);
}

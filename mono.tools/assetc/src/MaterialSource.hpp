#pragma once

// A `.mat` source read into its keys, and the checks that say whether the
// shader it picks can use them.

#include <engine/assets/Material.hpp>

#include <assetc/Bake.hpp>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace assetc {

	// One `key = value` line at a time, `#` to end of line is a comment.
	//
	// A key this version does not know is a warning and not a failure, so a
	// material written for a newer engine still bakes on an older one.
	struct MaterialSource {
		std::string Colour;
		std::string Normal;
		std::string Roughness;
		std::string Occlusion;
		std::string Height;
		std::string PackedPbr;
		std::string PackedRoughness;
		std::string PackedOcclusion;
		std::string PackedHeight;
		std::string PackedMetalness;
		std::string Emissive;
		std::string Metalness;
		std::string Scatter;

		// The authored surface shader, and what its `#pragma texture` and
		// `#pragma parameter` lines are given: `texture.mask = mask.png` and
		// `parameter.tint = 1, 0.4, 0.2`.
		std::string Shader;
		std::vector<std::pair<std::string, std::string>> Textures;
		std::vector<std::pair<std::string, std::string>> Parameters;

		// Scalars by key: `specular`, `transmission`, `ior`, `thickness`, `scattering`, `sparkle`,
		// `sparkle_grains`.
		std::vector<std::pair<std::string, std::string>> Factors;

		// `whole_maps = true`: no number map of this material is made smaller by
		// `Settings::MapShrink`. For a map whose channels hold something a shader
		// or a system of its own reads, such as slopes or the length of fur.
		bool WholeMaps = false;

		std::vector<std::string> Unknown;
	};

	MaterialSource ReadMaterialSource(std::span<const std::byte> bytes);

	// The source text of a surface shader, or nothing when nobody here has it.
	using ShaderText = std::function<std::optional<std::string>(std::string_view name)>;

	// Fills the shader, its parameters and the scalars of a material, and says
	// what does not fit. Texture slots are left to the caller, which owns names:
	// `slots` gets the `texture.*` value for each of the shader's two slots.
	//
	// @param file The `.mat`, for the notes.
	// @return False when a key the author wrote cannot reach the shader.
	bool ConvertShaderKeys(
		const MaterialSource &source,
		const std::string &file,
		const ShaderText &shader,
		engine::assets::MaterialData &out,
		std::string (&slots)[2],
		std::vector<Note> &notes
	);
}

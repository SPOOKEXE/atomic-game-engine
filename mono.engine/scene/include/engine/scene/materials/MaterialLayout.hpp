#pragma once

// The names a shader gives a part's material values.
//
//   #pragma parameter vec3 tint = 1, 0.4, 0.2
//   #pragma parameter float wetness = 0
//   #pragma texture thickness
//   #pragma shells 24 height
//   #pragma points size world
//
// Values live on the part as sixteen floats and two textures
// (`SurfaceAppearance`), so they save, replicate and batch without knowing what
// they mean; a layout is how a script and a shader agree on which is which.
// Parameters fill the floats in declaration order and never cross a group of
// four.
//
// @tier L7 · shared

#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::scene {
	struct SurfaceAppearance;

	inline constexpr size_t MAX_MATERIAL_FLOATS = 16;
	inline constexpr size_t MAX_MATERIAL_TEXTURES = 2;
	// Most named images one pass reads.
	inline constexpr size_t MAX_PASS_IMAGES = 4;

	// One declared parameter.
	struct MaterialParameter {
		std::string Name;
		// How many floats, 1 to 4.
		uint32_t Components = 1;
		// Its first float.
		uint32_t Offset = 0;
		std::array<float, 4> Default{};
	};

	// Most layers a shelled surface is drawn in.
	inline constexpr uint32_t MAX_SURFACE_SHELLS = 64;

	// How a surface that stands off its mesh in layers is drawn, from
	// `#pragma shells count height`, or `count height scale` for a height that is the
	// product of two parameters. Fur, moss and leaves are such surfaces.
	struct SurfaceShells {
		// Layers over the skin seen from close by, or 0 for an ordinary surface.
		uint32_t Count = 0;
		// Where the float parameters that give the height in metres sit, and what they
		// are when nobody set them. The second is 1 when only one is named.
		std::array<uint32_t, 2> Offset{};
		std::array<float, 2> Default{1.0f, 1.0f};
		uint32_t Factors = 0;

		// From `#pragma points size world`: the plants of the `scatter:` text it wears are found
		// once and drawn each by itself, see `ScatterPoints.hpp` in the renderer. `Size` is
		// where the parameter with the metres of a length of 1 sits, and `World` the one that
		// lays the stack over the world and not over the mesh when it is 1.
		bool Points = false;
		uint32_t Size = 0, World = 0;
		float SizeDefault = 1.0f, WorldDefault = 0.0f;

		bool operator==(const SurfaceShells &) const = default;

		// @param values The sixteen floats of a part.
		// @param mask Which of them were set.
		// @return How far the outermost layer stands off the skin, in metres.
		float Height(const float *values, uint32_t mask) const;

		// How many metres a length of 1 is in the stack of a part whose plants are drawn as
		// points, or 0 for a part whose plants are not.
		float PointSize(const float *values, uint32_t mask) const;

		// Whether that stack lies over the world, so that moving the part moves its plants.
		bool PointsOnWorld(const float *values, uint32_t mask) const;
	};

	// What one shader's source declares.
	struct MaterialLayout {
		std::vector<MaterialParameter> Parameters;
		std::vector<std::string> Textures;
		// For each texture, how many layers its array holds, or 0 for a plain one.
		std::vector<uint32_t> TextureLayers;
		// Named images a pass reads, from `#pragma image name`, in binding order.
		std::vector<std::string> Images;
		SurfaceShells Shells;
		// The first declaration that is wrong, as `line: reason`; empty when none.
		std::string Error;

		const MaterialParameter *Find(std::string_view name) const;
		// The texture's slot, or -1.
		int FindTexture(std::string_view name) const;
	};

	// Reads the declarations out of shader source.
	MaterialLayout ParseMaterialLayout(std::string_view source);

	// The set values as text, and back. `Parse` replaces every value, and changes
	// nothing when the text is malformed.
	std::string FormatMaterialParameters(const SurfaceAppearance &appearance);
	bool ParseMaterialParameters(std::string_view text, SurfaceAppearance &appearance);

	// Sets or, with no values, clears one parameter. False for a wrong count.
	bool SetMaterialParameter(
		SurfaceAppearance &appearance, const MaterialParameter &parameter, const float *values, size_t count
	);
}

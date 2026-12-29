#pragma once

// `SurfaceAppearance`, apart from the rest of the scene components.
//
// It is the component material and shading work edits most, and
// `Components.hpp` is included by most of the tree. Kept here, an edit rebuilds
// only the files that read a surface's appearance.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/scene/Enums.hpp>

#include <cstdint>

namespace engine::scene {

	// What a surface is made of, beyond the flat colour `Visual` carries.
	//
	// Roblox's `SurfaceAppearance`, and `ROADMAP.md` v0.9 asks for it "as
	// components" rather than as a child instance - which is the right shape
	// here for `Surface`'s reason: it is read once per drawable per frame, and
	// a child object would make that a tree walk.
	//
	// **On `BasePart` rather than on `MeshPart`, so every drawable has one.**
	// That is a real cost - a name and two more fields on a column that holds
	// four thousand cubes - and it is paid deliberately. The alternative is an
	// optional component, which means the draw-list pass either joins it per
	// row or walks the world twice; `engine::render::CollectInstances` is a batched
	// parallel loop over a fixed signature, and an optional column is precisely
	// what that shape cannot express. A dense column of mostly-invalid names is
	// sixteen bytes an entity and no branches.
	//
	// @since v0.9
	struct SurfaceAppearance {
		// **Derived, down to `SparkleGrains`**: what the part's `Material` gives.
		// `ResolveMaterials` writes these and no codec carries them, so every
		// host works them out from the `Material` it holds.

		// The texture sampled for base colour, multiplied by `Visual::Tint` and
		// by the submesh's own base colour. An invalid name means the submesh's
		// own texture is used, and a submesh with none draws its base colour flat.
		core::Name ColourMap = {};

		// The surface's other maps, sampled by the G-buffer pass.
		//
		// **Invalid is the ordinary state and means "use the default".** A
		// material authored flat has no normal map, and the shader falls back to
		// the geometric normal rather than to a texture of straight-up vectors
		// somebody has to remember to author. Roughness and occlusion fall back
		// to constants for the same reason.
		//
		// Height is sampled as a bounded parallax offset by the default PBR
		// G-buffer and forward surface paths. Invalid keeps the original UV.
		//@{
		core::Name NormalMap = {};
		core::Name RoughnessMap = {};
		core::Name OcclusionMap = {};
		core::Name HeightMap = {};
		core::Name MetalnessMap = {};

		// What this surface emits with no light on it. Invalid means nothing,
		// which is what almost every surface emits.
		core::Name EmissiveMap = {};
		core::Name PackedPbrMap = {};
		uint8_t RoughnessChannel = 255;
		uint8_t OcclusionChannel = 255;
		uint8_t HeightChannel = 255;
		uint8_t MetalnessChannel = 255;
		float SpecularFactor = 1.0f;
		float TransmissionFactor = 0.0f;
		float IndexOfRefraction = 1.5f;
		float Thickness = 0.0f;
		// Light scattered under the surface, see `docs/engine/LIGHT_SCATTERING.md`. `ScatterMap`
		// holds in red what `Sparkle` and in green what `Scattering` is multiplied with, and
		// `SparkleGrains` is how many grains lie across one copy of the maps.
		//@{
		core::Name ScatterMap = {};
		float Scattering = 0.0f;
		float Sparkle = 0.0f;
		float SparkleGrains = 512.0f;
		//@}
		//@}

		// What an authored shader declares and the engine does not interpret: two
		// textures and sixteen floats. `MaterialLayout` gives them names;
		// `MaterialParameterMask` has a bit per float that was set, and the
		// shader's own default stands for the rest.
		//@{
		core::Name MaterialTexture0 = {};
		core::Name MaterialTexture1 = {};
		float MaterialParameters[16] = {};
		uint16_t MaterialParameterMask = 0;
		//@}

		// **Derived**: what the part's `Material` and its asset set, which the
		// part's own values above override float by float when drawn.
		// `ResolveMaterials` writes them.
		//@{
		core::Name SharedTexture0 = {};
		core::Name SharedTexture1 = {};
		float SharedParameters[16] = {};
		uint16_t SharedParameterMask = 0;
		//@}

		// **Derived**: a long layer stack's baked prefix, as a `layers:` set, and
		// the authored texture slot it is drawn in. It wins over the slot's value.
		core::Name BakedTexture = {};
		uint8_t BakedSlot = 0;

		// Which shader this surface is drawn with, or invalid for the engine's.
		//
		// **Derived, exactly as the maps above are.** `ResolveMaterials` writes
		// it from the part's `Material`, `MaterialRef::Shader`, so a part is
		// authored in one place and the draw-list pass reads one column - the
		// same arrangement, and the same reason, as `ColourMap`.
		//
		// **A name and not a handle**: it may name a `ShaderScript` in this world or a built-in
		// this engine ships. Which of those it is, is `render::ShaderLibrary`'s
		// question and not one a headless host can answer.
		//
		// @since v0.15
		core::Name Shader = {};

		// A multiplier distinct from the part colour. Keeping both is what lets
		// Overlay reveal the part below a coloured surface.
		core::Color3 Colour{1.0f, 1.0f, 1.0f};

		// Emission is tinted and scaled per surface. The map remains optional.
		//@{
		core::Color3 EmissiveTint{1.0f, 1.0f, 1.0f};
		float EmissiveStrength = 0.0f;
		//@}

		// Below this alpha a fragment is discarded rather than blended, when
		// `Mode` is `Clip`.
		float AlphaCutoff = 0.5f;

		// How the alpha channel of `ColourMap` is treated.
		//
		AlphaMode Mode = AlphaMode::Overlay;
		// Texture filtering override for this surface.
		SurfaceResampleMode Resample = SurfaceResampleMode::Default;

		// The grade this surface's final colour goes through.
		//
		// **Derived, exactly as `Shader` is.** `ResolveMaterials` writes it from
		// the part's `Material`'s `ContentEffect`, so thermal is chosen once per
		// material and every part wearing it draws thermal.
		//
		// @since v0.26
		SurfaceEffect Effect = SurfaceEffect::None;

		// **Derived**: the fields above marked so were written for this row, by its
		// `Material` or its layers, and go back to their defaults with them.
		bool Dressed = false;

		// Lets a pass that derives fields compare before it writes.
		bool operator==(const SurfaceAppearance &) const = default;
	};

}

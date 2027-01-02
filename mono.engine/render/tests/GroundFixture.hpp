#pragma once

// Ground of two materials made by `engine/ground`, for the tests that look at it.
//
//     AddGroundMaps(renderer);
//     AddGroundShader(renderer, compiler, "ground");
//     WearGround(row), row.Shader = core::Name("ground");
//
// The first material is red and rises where it is bright, the second is flat and blue. One copy of
// the maps covers `GROUND_REPEAT` metres.

#include <engine/assets/Resample.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace engine::render::test {

	inline constexpr float GROUND_REPEAT = 2;

	// The material parameters of the shader, by place.
	enum class GroundInput : uint8_t {
		// 0 the ground's colour, 1 its normal, 2 the normal of the first map read plainly, 3 the first
		// colour map read plainly.
		Show,
		// Metres the anchor lies along x.
		Anchor,
		// How much of the blue material, or below 0 for more of it along x over 8 metres.
		Share,
		// 1 lights the ground with its own normal and not a level one.
		Lit
	};

	inline void AddGroundMaps(Renderer &renderer) {
		const auto empty = [] {
			assets::TextureData map;
			map.Width = map.Height = 256;
			map.Format = assets::TextureFormat::RGBA8;
			map.Pixels.resize(256 * 256 * 4);
			return map;
		};
		const auto set = [](assets::TextureData &map, uint32_t texel, std::array<uint8_t, 4> value) {
			for (size_t channel = 0; channel < 4; ++channel)
				map.Pixels[texel * 4 + channel] = std::byte{value[channel]};
		};
		assets::TextureData bumps = empty(), other = empty(), relief = empty();
		relief.Format = assets::TextureFormat::RGBA8_LINEAR;
		for (uint32_t texel = 0; texel < 256 * 256; ++texel) {
			const float turn = 6.2831853f / 256, u = float(texel % 256) * turn, v = float(texel / 256) * turn;
			const auto byte = [](float value) { return uint8_t(std::lround(value)); };
			const uint8_t height = byte(127 + 63 * std::sin(2 * u + v) + 63 * std::sin(3 * v - u + 1));
			set(bumps, texel, {height, 0, 0, height});
			set(other, texel, {0, 0, 255, 128});
			// The normal leans away from the side that rises.
			const float alongU = 2 * std::cos(2 * u + v) - std::cos(3 * v - u + 1);
			const float alongV = std::cos(2 * u + v) + 3 * std::cos(3 * v - u + 1);
			set(relief, texel, {byte(127.5f - 20 * alongU), byte(127.5f - 20 * alongV), 128, 255});
		}
		for (const auto &[name, map] :
			 {std::pair{"ground.bumps", &bumps}, {"ground.blue", &other}, {"ground.lean", &relief}}) {
			REQUIRE(assets::BuildMipChain(*map));
			REQUIRE(renderer.AddTexture(core::Name(name), *map));
		}
	}

	// `extra` goes before the include.
	inline void AddGroundShader(
		Renderer &renderer, ShaderCompiler &compiler, const char *name, const std::string &extra = {}
	) {
		const auto assembled = AssembleShader(
			name,
			"#pragma texture colours[2]\n#pragma texture reliefs[2]\n#pragma parameter float show = 0\n"
			"#pragma parameter float anchor = 0\n#pragma parameter float share = 0\n"
			"#pragma parameter float lit = 0\n"
			"#define GROUND_COLOURS colours\n#define GROUND_RELIEFS reliefs\n" +
				extra +
				"#include \"engine/ground\"\n"
				"GroundRow GroundRowOf(uint id) {\n"
				"	return GroundRow(vec3(1), 2.0, vec3(mod(anchor / 2.0, 65.0), 0, 0));\n}\n"
				"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
				"	vec3 at = i.WorldPosition - vec3(anchor, 0, 0);\n"
				"	float blue = share < 0.0 ? clamp(i.WorldPosition.x / 8.0 + 0.5, 0.0, 1.0) : share;\n"
				"	GroundSample ground = GroundMaterial(at, dFdx(at), dFdy(at), normalize(i.Normal), "
				"uvec4(0, 1, 0, 0), "
				"vec4(1.0 - blue, blue, 0, 0));\n"
				"	vec2 uv = i.WorldPosition.xz * 0.5;\n"
				"	vec3 plain = ApplyNormalMap(normalize(i.Normal), uv, texture(reliefs, vec3(uv, "
				"0)).xyz);\n"
				"	o.Albedo = show < 0.5 ? ground.Albedo : show < 1.5 ? ground.Normal * 0.5 + 0.5 : "
				"show < 2.5 ? plain * 0.5 + 0.5 : texture(colours, vec3(uv, 0)).rgb;\n"
				"	o.Normal = lit < 0.5 ? vec3(0, 1, 0) : ground.Normal;\n}\n",
			{}
		);
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		const auto forward = compiler.Compile(assembled.Forward, ShaderStage::Fragment, name);
		const auto gbuffer = compiler.Compile(assembled.GBuffer, ShaderStage::Fragment, name);
		INFO(forward.Error << gbuffer.Error);
		REQUIRE(renderer.AddMaterialShader(core::Name(name), forward.SpirV, {}, gbuffer.SpirV));
	}

	// Gives a row the maps. Its shader is for the caller to name.
	inline void WearGround(scene::DrawInstance &row) {
		const std::array colours{core::Name("ground.bumps"), core::Name("ground.blue")};
		const std::array reliefs{core::Name("ground.lean"), core::Name("ground.lean")};
		row.MaterialTexture0 = core::Name(scene::ComposeLayerSet(colours));
		row.MaterialTexture1 = core::Name(scene::ComposeLayerSet(reliefs));
		row.MaterialParameterMask = 0xFFFF;
	}
}

// Block compressed textures through the renderer's own upload and sampler.
//
// The device's answer is compared with `assets::DecodeBlocks`, so this proves both
// that a cooked texture draws and that the reader agrees with real hardware.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/assets/TextureBlocks.hpp>
#include <engine/core/Random.hpp>
#include <engine/render/resources/TextureStreaming.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>

TEST_SUITE_ID("engine.render.texture-blocks_gpu")
TEST_DEPENDS("engine.assets.texture-block")
TEST_DEPENDS("engine.render.texturetable")

using namespace engine;
using assets::TextureFormat;

namespace {
	// Any bits are a BC1 or BC4 block. The other two need their mode at the front,
	// and ASTC its dimmer end first.
	std::vector<std::byte> Blocks(TextureFormat format, uint32_t width, uint32_t height, uint32_t salt) {
		std::vector<std::byte> out(static_cast<size_t>(assets::LevelBytes(format, width, height)));
		for (uint32_t at = 0; at < out.size(); at++)
			out[at] = static_cast<std::byte>(core::Random::Bits(at, salt));
		const size_t stride = assets::BytesPerBlock(format);
		for (size_t block = 0; block < out.size(); block += stride) {
			if (format == TextureFormat::BC7_SRGB || format == TextureFormat::BC7_UNORM)
				out[block] = (out[block] & std::byte{0x80}) | std::byte{0x40};
			if (format != TextureFormat::ASTC4X4_SRGB) continue;
			// Three bit weights and three channels. The endpoints start at bit 17,
			// so every channel's first end is kept below its second one by
			// clearing the top bit of one and setting it in the other.
			uint64_t low = 0x53u | 8u << 13;
			for (uint32_t channel = 0; channel < 3; channel++) {
				const uint64_t first = core::Random::Bits(channel + uint32_t(block), salt + 1) & 0x7Fu;
				const uint64_t second = core::Random::Bits(channel + uint32_t(block), salt + 2) & 0x7Fu;
				low |= first << (17 + channel * 16);
				if (channel < 2)
					low |= (second | 0x80u) << (25 + channel * 16);
				else
					low |= (second | 0x80u) << 57;
			}
			// The last end's top bit is the first bit of the upper half.
			for (size_t byte = 0; byte < 8; byte++)
				out[block + byte] = static_cast<std::byte>(low >> (byte * 8));
			out[block + 8] |= std::byte{1};
		}
		return out;
	}
}

TEST_CASE("block compressed textures sample as their decoded pixels", "[render][texture][gpu][.]") {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	const core::Name owner("texture-blocks");
	uint32_t salt = 1;
	// Whole at once, and then a row or two of blocks a frame from the smallest levels up.
	const bool streamed = GENERATE(false, true);
	INFO("streamed " << streamed);
	if (streamed) render::SetTextureStreaming(fixture.Render, 64 * 1024 * 1024, 100, 4);
	for (const TextureFormat format :
		 {TextureFormat::BC1_SRGB,
		  TextureFormat::BC1_UNORM,
		  TextureFormat::BC4_UNORM,
		  TextureFormat::BC7_SRGB,
		  TextureFormat::BC7_UNORM,
		  // Most desktop devices have none, and draw it decoded.
		  TextureFormat::ASTC4X4_SRGB}) {
		INFO("format " << static_cast<int>(format));
		assets::TextureData image;
		image.Width = 20;
		image.Height = 12;
		image.Format = format;
		image.Pixels = Blocks(format, 20, 12, salt++);
		// Levels that end in a partly used block and in less than one.
		image.Mips.push_back(Blocks(format, 10, 6, salt++));
		image.Mips.push_back(Blocks(format, 5, 3, salt++));
		image.Mips.push_back(Blocks(format, 2, 1, salt++));
		REQUIRE(image.IsValid());
		assets::TextureData decoded;
		REQUIRE(assets::DecodeBlocks(image, decoded));
		if (decoded.Format == TextureFormat::R8) {
			std::vector<std::byte> grey;
			for (const std::byte value : decoded.Pixels)
				grey.insert(grey.end(), {value, value, value, std::byte{255}});
			decoded.Pixels = std::move(grey);
		}
		const core::Name name("blocks-" + std::to_string(static_cast<int>(format)) + ".atex");
		REQUIRE(fixture.Render.AddTexture(name, image, owner));
		if (streamed) {
			CHECK(render::TextureStreaming(fixture.Render, name, owner).Resident > 0);
			render::PrewarmTexture(fixture.Render, name, 0, 100, owner);
			for (int frame = 0; frame < 60; ++frame)
				render::RendererAccess::State(fixture.Render)->Textures.UpdateStreaming();
			REQUIRE(render::TextureStreaming(fixture.Render, name, owner).Resident == 0);
		}
		const auto copy = render::test::SampledCopy(
			fixture.Render,
			static_cast<SDL_GPUTexture *>(fixture.Render.TextureHandle(name, owner)),
			image.Width,
			image.Height,
			assets::IsSRGB(format) ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
								   : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
		);
		const auto actual = render::test::CaptureTexture(
			fixture.Render, copy.get(), name, image.Width, image.Height, render::test::ImageFormat::Rgba8Unorm
		);
		// Vendors round the colours between two ends their own way, and a value
		// in the dark end of sRGB moves further for it.
		render::test::ImageTolerance allowed;
		allowed.Absolute = 5;
		render::test::CheckImage(
			fixture.Render,
			"texture-blocks",
			name.Text(),
			"uploaded blocks",
			{image.Width, image.Height, render::test::ImageFormat::Rgba8Unorm, decoded.Pixels, 0},
			actual.View(),
			allowed
		);
	}
}

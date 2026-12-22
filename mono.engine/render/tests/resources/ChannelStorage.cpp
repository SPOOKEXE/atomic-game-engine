#include "resources/ChannelStorage.hpp"

#include "../RenderFixture.hpp"
#include "resources/TextureFormatSupport.hpp"

#include <engine/render/resources/TextureTable.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <functional>

TEST_SUITE_ID("engine.render.channelstorage")
TEST_DEPENDS("engine.assets.texture")

using namespace engine;
using core::ChannelLayout;

namespace {
	constexpr int8_t ZERO = ChannelLayout::ZERO, ONE = ChannelLayout::ONE;
	using Rgba = std::array<uint8_t, 4>;
	// The pixel at one of 256 steps.
	using Shade = std::function<Rgba(uint8_t)>;

	// Sixteen by sixteen, each step once, with one smaller level.
	assets::TextureData Shaded(assets::TextureFormat format, const Shade &shade) {
		assets::TextureData image;
		image.Width = image.Height = 16;
		image.Format = format;
		for (uint32_t step = 0; step < 256; ++step)
			for (const uint8_t channel : shade(uint8_t(step)))
				image.Pixels.push_back(std::byte{channel});
		auto &level = image.Mips.emplace_back();
		for (uint32_t step = 0; step < 64; ++step)
			for (const uint8_t channel : shade(uint8_t(step * 4)))
				level.push_back(std::byte{channel});
		return image;
	}

	struct Case {
		const char *Name;
		assets::TextureFormat Format;
		Shade Pixel;
		ChannelLayout Layout;
		SDL_GPUTextureFormat Device;
		uint32_t Bytes;
	};

	const std::vector<Case> &Cases() {
		constexpr auto SRGB = assets::TextureFormat::RGBA8, LINEAR = assets::TextureFormat::RGBA8_LINEAR;
		static const std::vector<Case> cases{
			{"linear grey",
			 LINEAR,
			 [](uint8_t s) { return Rgba{s, s, s, 255}; },
			 ChannelLayout::Grey(),
			 SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			 1},
			{"linear grey with alpha",
			 LINEAR,
			 [](uint8_t s) { return Rgba{s, s, s, uint8_t(255 - s / 2)}; },
			 {{0, 0, 0, 1}},
			 SDL_GPU_TEXTUREFORMAT_R8G8_UNORM,
			 2},
			{"green and blue",
			 LINEAR,
			 [](uint8_t s) { return Rgba{0, s, uint8_t(s ^ 85), 255}; },
			 {{ZERO, 0, 1, ONE}},
			 SDL_GPU_TEXTUREFORMAT_R8G8_UNORM,
			 2},
			{"one value in four channels",
			 LINEAR,
			 [](uint8_t s) { return Rgba{s, s, s, s}; },
			 {{0, 0, 0, 0}},
			 SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			 1},
			{"black",
			 LINEAR,
			 [](uint8_t) { return Rgba{0, 0, 0, 255}; },
			 {{ZERO, ZERO, ZERO, ONE}},
			 SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			 1},
			{"linear colour",
			 LINEAR,
			 [](uint8_t s) { return Rgba{s, uint8_t(s ^ 1), uint8_t(255 - s), 255}; },
			 {},
			 SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
			 4},
			{"encoded grey",
			 SRGB,
			 [](uint8_t s) { return Rgba{s, s, s, 255}; },
			 ChannelLayout::Grey(),
			 SDL_GPU_TEXTUREFORMAT_R16_UNORM,
			 2},
			{"white decal",
			 SRGB,
			 [](uint8_t s) { return Rgba{255, 255, 255, s}; },
			 {{ONE, ONE, ONE, 0}},
			 SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			 1},
			{"encoded grey with alpha",
			 SRGB,
			 [](uint8_t s) { return Rgba{s, s, s, s}; },
			 {},
			 SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
			 4},
		};
		return cases;
	}
}

TEST_CASE("an upload keeps one copy of each channel", "[render][channelstorage]") {
	for (const Case &entry : Cases()) {
		INFO(entry.Name);
		const auto image = Shaded(entry.Format, entry.Pixel);
		const auto layout = render::ScanChannels(image, image.Pixels);
		CHECK(layout == entry.Layout);
		const auto storage = render::detail::TextureStorageFor(entry.Format, layout);
		REQUIRE(storage.has_value());
		CHECK(storage->Format == entry.Device);
		CHECK(storage->BytesPerPixel == entry.Bytes);
		CHECK(render::TextureResidentBytes(image) == (256 + 64) * entry.Bytes);
	}

	// One different pixel in the last level decides for the whole image.
	auto late = Shaded(assets::TextureFormat::RGBA8_LINEAR, Cases()[0].Pixel);
	late.Mips.back()[63 * 4 + 2] ^= std::byte{1};
	CHECK(render::ScanChannels(late, late.Pixels) == ChannelLayout{{0, 0, 1, ONE}});
	// Floats are not read.
	assets::TextureData half;
	half.Width = half.Height = 1;
	half.Format = assets::TextureFormat::RGBA16_FLOAT;
	half.Pixels.assign(8, std::byte{0});
	CHECK(render::ScanChannels(half, half.Pixels) == ChannelLayout{});
}

TEST_CASE("half-float images keep the channels a layout names", "[render][channelstorage]") {
	const ChannelLayout greyAlpha{{0, 0, 0, 1}};
	const auto storage = *render::detail::TextureStorageFor(assets::TextureFormat::RGBA16_FLOAT, greyAlpha);
	CHECK(storage.Format == SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT);
	std::array<std::byte, 16> source{};
	for (size_t index = 0; index < source.size(); ++index)
		source[index] = std::byte(index);
	std::array<std::byte, 8> stored{};
	REQUIRE(
		render::detail::CopyPixelsForUpload(assets::TextureFormat::RGBA16_FLOAT, storage, source, stored)
	);
	const std::array<int, 8> expected{0, 1, 6, 7, 8, 9, 14, 15};
	for (size_t index = 0; index < stored.size(); ++index)
		CHECK(std::to_integer<int>(stored[index]) == expected[index]);
}

TEST_CASE("a narrowed texture samples as the image it came from", "[render][channelstorage][gpu][.]") {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	const core::Name owner("channel-storage");
	const auto same = [&](core::Name name, const assets::TextureData &image, double tolerance) {
		const bool encoded = image.Format == assets::TextureFormat::RGBA8;
		const auto copy = render::test::SampledCopy(
			fixture.Render,
			static_cast<SDL_GPUTexture *>(fixture.Render.TextureHandle(name, owner)),
			image.Width,
			image.Height,
			encoded ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
		);
		const auto actual = render::test::CaptureTexture(
			fixture.Render, copy.get(), name, image.Width, image.Height, render::test::ImageFormat::Rgba8Unorm
		);
		render::test::ImageTolerance allowed;
		allowed.Absolute = tolerance;
		render::test::CheckImage(
			fixture.Render,
			"channelstorage",
			name.Text(),
			"uploaded pixels",
			{image.Width, image.Height, render::test::ImageFormat::Rgba8Unorm, image.Pixels, 0},
			actual.View(),
			allowed
		);
	};
	for (const Case &entry : Cases()) {
		INFO(entry.Name);
		const core::Name name(std::string(entry.Name) + ".png");
		const auto image = Shaded(entry.Format, entry.Pixel);
		REQUIRE(fixture.Render.AddTexture(name, image, owner));
		same(name, image, 0);
	}

	// An eight-bit asset of one channel takes one byte and still samples as grey.
	assets::TextureData red;
	red.Width = red.Height = 16;
	red.Format = assets::TextureFormat::R8;
	for (uint32_t step = 0; step < 256; ++step)
		red.Pixels.push_back(std::byte(step));
	const core::Name redName("red.png");
	REQUIRE(fixture.Render.AddTexture(redName, red, owner));
	same(redName, Shaded(assets::TextureFormat::RGBA8_LINEAR, Cases()[0].Pixel), 0);

	// A grey image replaced by a coloured one stores every channel again.
	const core::Name live("live.png");
	REQUIRE(
		fixture.Render.AddTexture(live, Shaded(assets::TextureFormat::RGBA8_LINEAR, Cases()[0].Pixel), owner)
	);
	const auto colour = Shaded(assets::TextureFormat::RGBA8_LINEAR, Cases()[5].Pixel);
	REQUIRE(fixture.Render.AddTexture(live, colour, owner));
	same(live, colour, 0);
}

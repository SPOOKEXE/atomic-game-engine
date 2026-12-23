// A resource pack read into material sources, from a folder and from a zip, and baked.

#include <engine/assets/Material.hpp>
#include <engine/bake/Image.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <assetc/Bake.hpp>
#include <assetc/ResourcePack.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <miniz.h>
#include <random>

TEST_SUITE_ID("tools.assetc.resourcepack")
TEST_DEPENDS("tools.assetc.bake")

using Catch::Approx;
using engine::assets::TextureData;

namespace {
	namespace fs = std::filesystem;
	using Texel = std::array<uint8_t, 4>;

	TextureData Flat(uint32_t width, uint32_t height, Texel texel) {
		TextureData image;
		image.Width = width;
		image.Height = height;
		image.Format = engine::assets::TextureFormat::RGBA8;
		for (size_t index = 0; index < size_t(width) * height; ++index)
			for (const uint8_t value : texel)
				image.Pixels.push_back(std::byte{value});
		return image;
	}
	std::vector<std::byte> Png(const TextureData &image) {
		std::vector<std::byte> bytes;
		std::string failure;
		REQUIRE(engine::imagecodec::EncodePng(image.Width, image.Height, image.Pixels, bytes, failure));
		return bytes;
	}
	Texel At(const TextureData &image, size_t index = 0) {
		Texel texel{};
		for (size_t channel = 0; channel < 4; ++channel)
			texel[channel] = std::to_integer<uint8_t>(image.Pixels[index * 4 + channel]);
		return texel;
	}
	std::vector<std::byte> ReadAll(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		REQUIRE(file);
		const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
		const auto *first = reinterpret_cast<const std::byte *>(text.data());
		return {first, first + text.size()};
	}
	TextureData Image(const fs::path &path) {
		TextureData image;
		std::string failure;
		REQUIRE(engine::bake::ReadImage(ReadAll(path), image, failure));
		return image;
	}

	struct Scratch {
		fs::path Root = fs::temp_directory_path() / ("assetc-pack-" + std::to_string(std::random_device{}()));
		Scratch() {
			fs::create_directories(Root);
		}
		~Scratch() {
			std::error_code error;
			fs::remove_all(Root, error);
		}
	};
}

TEST_CASE("a LabPBR block becomes the engine's maps", "[assetc][resourcepack]") {
	// A slope to the right and down the picture, half shut in, at the surface.
	const auto normal = Flat(2, 2, {204, 204, 128, 255});
	const auto stone =
		assetc::ConvertLabPbr(Flat(2, 2, {128, 64, 32, 255}), normal, Flat(2, 2, {155, 10, 32, 255}));
	const Texel up = At(stone.Normal);
	CHECK(up[0] == 204);
	// Y pointed down the picture and points up it now.
	CHECK(up[1] == 51);
	CHECK(up[2] == Approx(255 * (0.5 + 0.5 * std::sqrt(1 - 2 * 0.36))).margin(1));
	CHECK(At(stone.Packed) == Texel{100, 128, 0, 255});
	CHECK(At(stone.Colour) == Texel{128, 64, 32, 255});
	// 255 is what an opaque picture without the channel reads as, so it is no emission.
	CHECK(stone.Emissive.Pixels.empty());
	CHECK(stone.Specular == Approx(10 / 255.0 / 0.04).margin(1e-4));
	CHECK(stone.Porosity == Approx(0.5));
	CHECK(stone.Scattering == 0.0f);

	// Gold reflects its own colour under a white picture; a plain metal takes the picture.
	const auto gold =
		assetc::ConvertLabPbr(Flat(1, 1, {255, 255, 255, 255}), {}, Flat(1, 1, {255, 231, 0, 127}));
	CHECK(At(gold.Packed) == Texel{0, 255, 255, 255});
	const Texel shade = At(gold.Colour);
	CHECK(shade[0] > shade[1]);
	CHECK(shade[1] > shade[2]);
	CHECK(shade[0] > 240);
	CHECK(gold.Normal.Pixels.empty());
	// Half the light of white is 188 in sRGB.
	REQUIRE_FALSE(gold.Emissive.Pixels.empty());
	CHECK(At(gold.Emissive) == Texel{188, 188, 188, 255});
	const auto plain =
		assetc::ConvertLabPbr(Flat(1, 1, {90, 80, 70, 255}), {}, Flat(1, 1, {0, 255, 255, 255}));
	CHECK(At(plain.Colour) == Texel{90, 80, 70, 255});
	CHECK(At(plain.Packed)[2] == 255);
	CHECK(plain.Scattering == 1.0f);

	// Maps of two sizes meet at the larger one.
	const auto mixed = assetc::ConvertLabPbr(
		Flat(4, 4, {1, 2, 3, 255}), Flat(8, 8, {128, 128, 200, 100}), Flat(2, 2, {55, 10, 0, 255})
	);
	CHECK(mixed.Packed.Width == 8);
	CHECK(At(mixed.Packed, 63) == Texel{200, 200, 0, 100});
}

TEST_CASE("a pack is read the same from a folder and a zip, and bakes", "[assetc][resourcepack]") {
	Scratch scratch;
	const std::string blocks = "assets/minecraft/textures/block/";
	const std::string text = "{\"animation\":{}}";
	const std::vector<std::byte> animated(
		reinterpret_cast<const std::byte *>(text.data()),
		reinterpret_cast<const std::byte *>(text.data()) + text.size()
	);
	const std::map<std::string, std::vector<std::byte>> files{
		{blocks + "stone.png", Png(Flat(4, 4, {120, 120, 120, 255}))},
		{blocks + "stone_n.png", Png(Flat(4, 4, {128, 128, 255, 255}))},
		{blocks + "stone_s.png", Png(Flat(4, 4, {100, 10, 0, 200}))},
		{blocks + "lava.png", Png(Flat(4, 12, {250, 90, 10, 255}))},
		{blocks + "lava.png.mcmeta", animated},
		{blocks + "broken.png", animated},
		{"assets/minecraft/optifine/ctm/wool/3.png", Png(Flat(2, 2, {9, 9, 9, 255}))},
		{"assets/other/textures/block/../../../../../../escape.png", Png(Flat(1, 1, {1, 1, 1, 255}))},
		{"assets/minecraft/textures/item/apple.png", Png(Flat(2, 2, {200, 0, 0, 255}))},
	};
	const fs::path folder = scratch.Root / "pack", zip = scratch.Root / "pack.zip";
	mz_zip_archive archive{};
	REQUIRE(mz_zip_writer_init_file(&archive, zip.string().c_str(), 0));
	for (const auto &[name, bytes] : files) {
		REQUIRE(mz_zip_writer_add_mem(&archive, name.c_str(), bytes.data(), bytes.size(), 6));
		if (name.find("..") != std::string::npos) continue;
		fs::create_directories((folder / name).parent_path());
		std::ofstream file(folder / name, std::ios::binary);
		file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
	}
	REQUIRE(mz_zip_writer_finalize_archive(&archive));
	REQUIRE(mz_zip_writer_end(&archive));

	const auto import = [&](const fs::path &from, const fs::path &to) {
		assetc::PackReport report;
		std::string failure;
		const bool read = assetc::ImportResourcePack(from, to, report, failure);
		INFO(failure);
		REQUIRE(read);
		return report;
	};
	const fs::path raw = scratch.Root / "raw";
	const auto report = import(folder, raw);
	const auto zipped = import(zip, scratch.Root / "zipped");
	REQUIRE(report.Blocks.size() == 3);
	CHECK(report.Skipped.size() == 1);
	CHECK(zipped.Blocks.size() == 4);
	CHECK(zipped.Skipped.size() == 1);
	// The climbing name lands inside like any other.
	CHECK_FALSE(fs::exists(scratch.Root / "escape.png"));
	size_t inside = 0;
	for (const auto &entry : fs::directory_iterator(scratch.Root / "zipped"))
		inside += entry.path().filename().string().starts_with("other_") ? 1 : 0;
	CHECK(inside == 2);
	for (const auto &entry : fs::directory_iterator(raw))
		CHECK(ReadAll(entry.path()) == ReadAll(scratch.Root / "zipped" / entry.path().filename()));

	const auto lava = Image(raw / "lava.png");
	CHECK(lava.Height == 4);
	CHECK(At(Image(raw / "stone_pbr.png")) == Texel{155, 255, 0, 255});
	CHECK(fs::exists(raw / "stone_emissive.png"));
	CHECK(fs::exists(raw / "wool_3.mat"));

	// The baker takes them as it takes any other material, and the maps keep their meaning.
	assetc::Settings settings;
	settings.Input = raw;
	settings.Output = scratch.Root / "baked";
	std::string failure;
	const auto baked = assetc::Bake(settings, failure);
	CHECK(failure.empty());
	CHECK(baked.Failures == 0);
	const auto bytes = ReadAll(settings.Output / "stone.amat");
	engine::core::ByteReader reader(bytes);
	engine::assets::MaterialData material;
	REQUIRE(engine::assets::Material::Read(reader, material));
	CHECK(material.ColourMap.ends_with("stone.atex"));
	CHECK(material.NormalMap.ends_with("stone_normal.atex"));
	CHECK(material.PackedPbrMap.ends_with("stone_pbr.atex"));
	CHECK(material.EmissiveMap.ends_with("stone_emissive.atex"));
	CHECK(material.RoughnessChannel == 0);
	CHECK(material.OcclusionChannel == 1);
	CHECK(material.MetalnessChannel == 2);
	CHECK(material.HeightChannel == 3);

	assetc::PackReport none;
	CHECK_FALSE(assetc::ImportResourcePack(scratch.Root / "absent.zip", raw, none, failure));
	CHECK_FALSE(assetc::ImportResourcePack(raw / "stone.mat", raw, none, failure));
	fs::create_directories(scratch.Root / "empty");
	CHECK_FALSE(assetc::ImportResourcePack(scratch.Root / "empty", raw, none, failure));
}

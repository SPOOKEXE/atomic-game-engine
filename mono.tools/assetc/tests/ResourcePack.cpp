// A resource pack read into material sources, from a folder and from a zip, and baked.

#include <engine/assets/Material.hpp>
#include <engine/bake/Image.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <assetc/Bake.hpp>
#include <assetc/ResourcePack.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <miniz.h>
#include <random>
#include <span>
#include <string>
#include <vector>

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
	// But nothing goes into a metal.
	CHECK(plain.Scatter.Pixels.empty());
	const auto leaf =
		assetc::ConvertLabPbr(Flat(1, 1, {90, 140, 70, 255}), {}, Flat(1, 1, {60, 10, 160, 255}));
	CHECK(At(leaf.Scatter) == Texel{255, 128, 0, 255});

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
		{blocks + "stone_s.png", Png(Flat(4, 4, {100, 10, 160, 200}))},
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
	CHECK(material.ScatterMap.ends_with("stone_scatter.atex"));
	CHECK(material.Scattering == 1.0f);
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

namespace {
	using Files = std::map<std::string, std::vector<std::byte>>;
	void Lay(const fs::path &path, std::span<const std::byte> bytes) {
		fs::create_directories(path.parent_path());
		std::ofstream file(path, std::ios::binary);
		file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
		REQUIRE(file);
	}
	void Zip(const fs::path &path, const Files &files) {
		mz_zip_archive archive{};
		REQUIRE(mz_zip_writer_init_file(&archive, path.string().c_str(), 0));
		for (const auto &[name, bytes] : files)
			REQUIRE(mz_zip_writer_add_mem(&archive, name.c_str(), bytes.data(), bytes.size(), 6));
		REQUIRE(mz_zip_writer_finalize_archive(&archive));
		REQUIRE(mz_zip_writer_end(&archive));
	}
	assetc::PackReport Import(const fs::path &from, const fs::path &to) {
		assetc::PackReport report;
		std::string failure;
		const bool read = assetc::ImportResourcePack(from, to, report, failure);
		INFO(failure);
		REQUIRE(read);
		return report;
	}
	// How many of the skipped lines hold both texts.
	size_t Said(const assetc::PackReport &report, std::string_view file, std::string_view why) {
		return size_t(std::ranges::count_if(report.Skipped, [&](const std::string &line) {
			return line.find(file) != std::string::npos && line.find(why) != std::string::npos;
		}));
	}
	std::vector<std::string> Names(const fs::path &folder) {
		std::vector<std::string> names;
		for (const auto &entry : fs::directory_iterator(folder))
			names.push_back(entry.path().filename().string());
		std::ranges::sort(names);
		return names;
	}
}

TEST_CASE("a pack folder's links are not followed", "[assetc][resourcepack]") {
	Scratch scratch;
	const fs::path pack = scratch.Root / "pack", block = pack / "assets/minecraft/textures/block";
	const auto picture = Png(Flat(2, 2, {50, 60, 70, 255}));
	Lay(scratch.Root / "private/photo.png", picture);
	Lay(block / "stone.png", picture);
	std::error_code error;
	fs::create_symlink(scratch.Root / "private/photo.png", block / "photo.png", error);
	if (error) SKIP("this machine does not let a test make links");
	fs::create_directory_symlink(scratch.Root / "private", block / "album");
	fs::create_symlink(scratch.Root / "nowhere", block / "stone_n.png");

	const auto report = Import(pack, scratch.Root / "raw");
	CHECK(report.Blocks.size() == 1);
	CHECK(report.Skipped.size() == 3);
	CHECK(Said(report, "photo.png", "link") == 1);
	CHECK(Said(report, "album", "link") == 1);
	CHECK(Said(report, "stone_n.png", "link") == 1);
	CHECK(Names(scratch.Root / "raw") == std::vector<std::string>{"stone.mat", "stone.png"});
}

TEST_CASE("two blocks of one name are reported and the first is kept", "[assetc][resourcepack]") {
	Scratch scratch;
	const std::string root = "assets/minecraft/";
	const auto shade = [](uint8_t value) { return Png(Flat(2, 2, {value, value, value, 255})); };
	const fs::path zip = scratch.Root / "twice.zip", raw = scratch.Root / "raw";
	Zip(zip,
		{
			{root + "textures/block/stone.png", shade(10)},
			{root + "textures/block/stone_n.png", Png(Flat(2, 2, {128, 128, 255, 255}))},
			// Its colour would replace the normal map of stone.
			{root + "textures/block/stone_normal.png", shade(20)},
			{root + "textures/block/a/b.png", shade(30)},
			{root + "textures/block/a_b.png", shade(40)},
			{root + "textures/block/dirt.png", shade(50)},
			{root + "textures/blocks/dirt.png", shade(60)},
			{root + "textures/block/Sand.png", shade(70)},
			{root + "textures/block/sand.png", shade(80)},
			{root + "mcpatcher/ctm/wool/1.png", shade(90)},
			{root + "optifine/ctm/wool/1.png", shade(100)},
		});
	const auto report = Import(zip, raw);
	CHECK(report.Blocks.size() == 5);
	CHECK(report.Skipped.size() == 5);
	CHECK(Said(report, "block/stone_normal.png", "stone_normal.png") == 1);
	CHECK(Said(report, "block/a_b.png", "already") == 1);
	CHECK(Said(report, "blocks/dirt.png", "already") == 1);
	CHECK(Said(report, "block/sand.png", "already") == 1);
	CHECK(Said(report, "optifine/ctm/wool/1.png", "already") == 1);
	CHECK(At(Image(raw / "a_b.png"))[0] == 30);
	CHECK(At(Image(raw / "dirt.png"))[0] == 50);
	CHECK(At(Image(raw / "wool_1.png"))[0] == 90);
	// Still the normal map, and no material of its own.
	CHECK(At(Image(raw / "stone_normal.png"))[2] == 255);
	CHECK_FALSE(fs::exists(raw / "stone_normal.mat"));
}

TEST_CASE("tiles that repeat are laid out as one picture", "[assetc][resourcepack]") {
	Scratch scratch;
	const std::string root = "assets/minecraft/", tiles = root + "optifine/ctm/";
	const auto shade = [](uint8_t value, uint32_t side = 2) {
		return Png(Flat(side, side, {value, value, value, 255}));
	};
	const auto text = [](std::string_view words) {
		const auto *first = reinterpret_cast<const std::byte *>(words.data());
		return std::vector<std::byte>(first, first + words.size());
	};
	const auto flat = Png(Flat(2, 2, {128, 128, 255, 255}));
	const fs::path zip = scratch.Root / "tiles.zip", raw = scratch.Root / "raw";
	Zip(zip,
		{
			{root + "textures/block/stone.png", shade(10)},
			{root + "textures/block/stone_n.png", flat},
			{tiles + "stone/1.png", shade(20)},
			{tiles + "stone/1_n.png", flat},
			{tiles + "stone/2.png", shade(30)},
			{tiles + "stone/2_n.png", flat},
			// The plain block first, then its tiles, with a comment and Windows line ends.
			{tiles + "stone/rock.properties",
			 text(
				 "# rock\r\nmethod = repeat\r\nwidth=3\r\nheight=1\r\nmatchTiles=stone smooth_stone\r\n"
				 "tiles=textures/block/stone 1-2\r\n"
			 )},
			// Two rows, by names and by no block it says it is for.
			{tiles + "teal/a.png", shade(40)},
			{tiles + "teal/b.png", shade(50)},
			{tiles + "teal/teal.properties", text("method=repeat\nwidth=1\nheight=2\ntiles=a b.png")},
			// Not a repeat, a shape that does not fit, a tile that is not there and one of another size.
			{tiles + "glass.properties", text("method=ctm\ntiles=1-4\nwidth=2\nheight=2")},
			{tiles + "short.properties", text("method=repeat\nwidth=2\nheight=2\ntiles=1-3")},
			{tiles + "huge.properties",
			 text("method=repeat\nwidth=4294967295\nheight=4294967295\ntiles=0-4294967295")},
			{tiles + "gone.properties", text("method=repeat\nwidth=2\nheight=1\ntiles=../../../../x 7")},
			{tiles + "odd/1.png", shade(60)},
			{tiles + "odd/2.png", shade(70, 4)},
			{tiles + "odd/odd.properties", text("method=repeat\nwidth=2\nheight=1\ntiles=1-2")},
		});
	const auto report = Import(zip, raw);
	const TextureData stone = Image(raw / "stone_repeat.png"), teal = Image(raw / "teal_repeat.png");
	REQUIRE(stone.Width == 6);
	REQUIRE(stone.Height == 2);
	for (size_t index = 0; index < 12; ++index)
		CHECK(At(stone, index)[0] == 10 * (index % 6 / 2 + 1));
	REQUIRE(teal.Width == 2);
	REQUIRE(teal.Height == 4);
	CHECK(At(teal, 3)[0] == 40);
	CHECK(At(teal, 4)[0] == 50);
	// Its maps come along, and the tiles are still there one by one.
	CHECK(Image(raw / "stone_repeat_normal.png").Width == 6);
	CHECK(fs::exists(raw / "stone_repeat.mat"));
	CHECK(fs::exists(raw / "stone_2.mat"));
	CHECK(report.Blocks.size() == 9);
	CHECK(report.Skipped.size() == 4);
	CHECK(Said(report, "short.properties", "do not lay out") == 1);
	CHECK(Said(report, "huge.properties", "do not lay out") == 1);
	CHECK(Said(report, "gone.properties", "missing") == 1);
	CHECK(Said(report, "odd.properties", "different sizes") == 1);
}

TEST_CASE("a pack's sizes and names are checked before they are used", "[assetc][resourcepack]") {
	Scratch scratch;
	const std::string block = "assets/minecraft/textures/block/";
	const auto small = Png(Flat(2, 2, {1, 2, 3, 255}));
	// A small file whose header claims a gigabyte of pixels.
	auto claims = small;
	for (const size_t at : {size_t(18), size_t(22)})
		claims[at] = std::byte{0x40};
	const std::vector<std::byte> animated(2, std::byte{'{'});
	// 32 pixels wide and 600 frames long: 19200 rows, each frame small.
	auto strip = Flat(32, 19200, {5, 5, 5, 255});
	strip.Pixels[0] = std::byte{200};
	std::vector<std::byte> tall;
	std::string failure;
	REQUIRE(
		engine::imagecodec::EncodePng(
			strip.Width, strip.Height, strip.Pixels, tall, failure, 1, {32, 19200, 1 << 28, 1 << 28}
		)
	);
	std::string gif = "GIF89a";
	const auto *letters = reinterpret_cast<const std::byte *>(gif.data());
	const fs::path zip = scratch.Root / "sizes.zip", raw = scratch.Root / "raw";
	Zip(zip,
		{
			{block + "stone.png", small},
			{block + "claims.png", claims},
			{block + "water.png", tall},
			{block + "water.png.mcmeta", animated},
			{block + "water_n.png", Png(Flat(4, 8, {128, 128, 255, 255}))},
			{block + "still.png", tall},
			{block + "other.png", std::vector<std::byte>(letters, letters + gif.size())},
			{block + std::string(230, 'x') + ".png", small},
			{block + "red\x1b[31m\nalert_\xff.png", {letters, letters + gif.size()}},
		});
	const auto report = Import(zip, raw);
	CHECK(report.Blocks.size() == 2);
	CHECK(Said(report, "claims.png", "wider or taller") == 1);
	CHECK(Said(report, "still.png", "wider or taller") == 1);
	CHECK(Said(report, "other.png", "not a PNG") == 1);
	CHECK(Said(report, "xxxx", "longer than") == 1);
	CHECK(Said(report, "red?[31m?alert_?.png", "not a PNG") == 1);
	CHECK(report.Skipped.size() == 5);
	for (const std::string &line : report.Skipped)
		CHECK(std::ranges::all_of(line, [](char letter) { return letter >= ' ' && letter <= '~'; }));
	// The first frame of each map, whatever its own size.
	const auto water = Image(raw / "water.png");
	CHECK(water.Width == 32);
	CHECK(water.Height == 32);
	CHECK(At(water)[0] == 200);
	CHECK(Image(raw / "water_normal.png").Height == 4);
	const auto named =
		std::ranges::find_if(report.Blocks, [](const auto &row) { return row.Name == "water"; });
	REQUIRE(named != report.Blocks.end());
	CHECK(named->Frames == 600);
}

TEST_CASE("a pack is imported under its own name", "[assetc][resourcepack]") {
	Scratch scratch;
	const fs::path root = scratch.Root;
	fs::create_directories(root / "Folder.zip/inner");
	CHECK(assetc::ResourcePackName(root / "mosque.zip") == "mosque");
	CHECK(assetc::ResourcePackName(root / "Mosque-v0.7.ZIP") == "Mosque-v0.7");
	CHECK(assetc::ResourcePackName(root / "Mosque-v0.7") == "Mosque-v0.7");
	CHECK(assetc::ResourcePackName(root / "Mosque-v0.7" / "") == "Mosque-v0.7");
	CHECK(assetc::ResourcePackName(root / "Folder.zip") == "Folder.zip");
	CHECK(assetc::ResourcePackName(root / "Folder.zip/inner/..") == "Folder.zip");
	CHECK(assetc::ResourcePackName(root / "a\nb.zip") == "a_b");
	CHECK(assetc::ResourcePackName("..") == fs::current_path().parent_path().filename().string());
	CHECK(assetc::ResourcePackName(".") == fs::current_path().filename().string());
	CHECK(assetc::ResourcePackName(root / ".zip").empty());
	CHECK(assetc::ResourcePackName(root / "...zip").empty());
	CHECK(assetc::ResourcePackName(root.root_path()).empty());
}

TEST_CASE("a newer pack takes away what the older one left", "[assetc][resourcepack]") {
	Scratch scratch;
	const std::string block = "assets/minecraft/textures/block/";
	const auto grey = Png(Flat(2, 2, {90, 90, 90, 255}));
	const auto bump = Png(Flat(2, 2, {128, 128, 255, 255}));
	const fs::path raw = scratch.Root / "raw";
	Zip(scratch.Root / "old.zip",
		{{block + "stone.png", grey},
		 {block + "stone_n.png", bump},
		 {block + "gone.png", grey},
		 {block + "gone_n.png", bump},
		 {block + "gone_s.png", Png(Flat(2, 2, {9, 9, 9, 9}))}});
	Zip(scratch.Root / "new.zip", {{block + "stone.png", grey}, {block + "sand.png", grey}});
	CHECK(Import(scratch.Root / "old.zip", raw).Removed == 0);
	CHECK(Import(scratch.Root / "old.zip", raw).Removed == 0);
	const std::string own = "color = mine.png\n";
	Lay(raw / "mine.mat", std::as_bytes(std::span(own)));
	Lay(raw / "mine.png", grey);
	Lay(raw / "notes.txt", grey);

	// Two maps of stone, and a material with four pictures.
	CHECK(Import(scratch.Root / "new.zip", raw).Removed == 7);
	CHECK(
		Names(raw) ==
		std::vector<std::string>{
			"mine.mat", "mine.png", "notes.txt", "sand.mat", "sand.png", "stone.mat", "stone.png"
		}
	);

	// A pack that cannot be read takes nothing away.
	assetc::PackReport none;
	std::string failure;
	Zip(scratch.Root / "bare.zip", {{"readme.txt", grey}});
	CHECK_FALSE(assetc::ImportResourcePack(scratch.Root / "bare.zip", raw, none, failure));
	CHECK(Names(raw).size() == 7);
}

// Covers baked-name consistency, filesystem handling and partial failures.

#include <engine/assets/ContentForm.hpp>
#include <engine/assets/Material.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/assets/TextureSequence.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <assetc/Bake.hpp>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.assetc.bake")
TEST_DEPENDS("engine.assets.contentpolicy")

using assetc::BakedName;
using assetc::Report;
using assetc::Settings;
using engine::assets::AssetKind;

namespace {
	namespace fs = std::filesystem;

	// Minimal image fixture.
	constexpr std::array<uint8_t, 70> BMP{{
		0x42, 0x4D, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x36, 0x00, 0x00, 0x00,
		0x28, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01, 0x00,
		0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x13, 0x0B, 0x00, 0x00,
		0x13, 0x0B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00,
		0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0x00, 0x00,
	}};

	// RAII temporary tree. The random suffix keeps two processes running this
	// binary at once (two checkouts' runners, or a runner beside a manual run)
	// out of each other's directories.
	class Scratch {
	  public:
		explicit Scratch(const char *name) {
			std::random_device device;
			Root = fs::temp_directory_path() /
				   ("assetc-test-" + std::string(name) + "-" + std::to_string(device()));
			std::error_code error;
			fs::remove_all(Root, error);
			fs::create_directories(Root / "in", error);
		}
		~Scratch() {
			std::error_code error;
			fs::remove_all(Root, error);
		}

		Scratch(const Scratch &) = delete;
		Scratch &operator=(const Scratch &) = delete;

		fs::path In() const {
			return Root / "in";
		}
		fs::path Out() const {
			return Root / "out";
		}

		void Write(const std::string &relative, std::span<const uint8_t> bytes) const {
			std::error_code error;
			fs::create_directories((In() / relative).parent_path(), error);
			std::ofstream file(In() / relative, std::ios::binary);
			file.write(
				reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
			);
		}

		void Write(const std::string &relative, std::string_view text) const {
			Write(relative, std::span(reinterpret_cast<const uint8_t *>(text.data()), text.size()));
		}

	  private:
		fs::path Root;
	};

	// A 24 bit picture whose columns are 0 and 100 in turn, so a copy of half the side is 50.
	std::vector<uint8_t> Striped(uint32_t width, uint32_t height) {
		const uint32_t row = (width * 3 + 3) / 4 * 4;
		std::vector<uint8_t> bytes(54 + size_t{row} * height);
		const auto put = [&](size_t at, uint32_t value) {
			for (size_t index = 0; index < 4; index++)
				bytes[at + index] = static_cast<uint8_t>(value >> (8 * index));
		};
		bytes[0] = 'B';
		bytes[1] = 'M';
		put(2, static_cast<uint32_t>(bytes.size()));
		put(10, 54);
		put(14, 40);
		put(18, width);
		put(22, height);
		put(26, 1u | (24u << 16));
		for (size_t y = 0; y < height; y++)
			for (size_t x = 1; x < width; x += 2)
				for (size_t channel = 0; channel < 3; channel++)
					bytes[54 + y * row + x * 3 + channel] = 100;
		return bytes;
	}

	constexpr std::string_view OBJ = R"OBJ(
v 0 0 0
v 1 0 0
v 1 0 1
v 0 0 1
vn 0 1 0
usemtl floor
f 1//1 4//1 3//1
f 1//1 3//1 2//1
)OBJ";

	Report Baked(const Scratch &scratch, Settings settings) {
		settings.Input = scratch.In();
		settings.Output = scratch.Out();

		std::string failure;
		const Report report = assetc::Bake(settings, failure);
		CHECK(failure.empty());
		return report;
	}

	engine::assets::MaterialData ReadMaterial(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

		engine::core::ByteReader reader({reinterpret_cast<const std::byte *>(raw.data()), raw.size()});
		engine::assets::MaterialData material;
		REQUIRE(engine::assets::Material::Read(reader, material));
		return material;
	}

	engine::assets::MeshData ReadMesh(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

		engine::core::ByteReader reader({reinterpret_cast<const std::byte *>(raw.data()), raw.size()});
		engine::assets::MeshData mesh;
		REQUIRE(engine::assets::Mesh::Read(reader, mesh));
		return mesh;
	}

	engine::assets::TextureData ReadTexture(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		const std::vector<char> raw((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

		engine::core::ByteReader reader({reinterpret_cast<const std::byte *>(raw.data()), raw.size()});
		engine::assets::TextureData texture;
		REQUIRE(engine::assets::Texture::Read(reader, texture));
		return texture;
	}

}

TEST_CASE("a baked name replaces the extension", "[assetc][bake]") {
	CHECK(BakedName("characters/miku.pmx") == "characters/miku.amesh");
	CHECK(BakedName("props/crate.glb") == "props/crate.amesh");
	CHECK(BakedName("props/crate.OBJ") == "props/crate.amesh");
	CHECK(BakedName("materials/oak.mat") == "materials/oak.amat");
	CHECK(BakedName("tex/skin.png") == "tex/skin.atex");
	CHECK(BakedName("tex/skin.jpg") == "tex/skin.atex");
	CHECK(BakedName("tex/skin.bmp") == "tex/skin.atex");

	CHECK(BakedName("audio/step.wav") == "audio/step.wav");
	CHECK(BakedName("scripts/main.luau") == "scripts/main.luau");
	CHECK(BakedName("readme") == "readme");

	CHECK(BakedName("v1.2/crate") == "v1.2/crate");
}

TEST_CASE("a tree bakes into one a publisher can read", "[assetc][bake]") {
	const Scratch scratch("tree");
	scratch.Write("props/floor.obj", OBJ);
	scratch.Write("props/tex/floor.bmp", BMP);
	scratch.Write("audio/step.wav", std::string_view("RIFF....WAVE"));

	const Report report = Baked(scratch, Settings{});

	CHECK(report.Failures == 0);
	REQUIRE(report.Assets.size() == 3);

	CHECK(report.Assets[0].Source == "audio/step.wav");
	CHECK(report.Assets[1].Source == "props/floor.obj");
	CHECK(report.Assets[2].Source == "props/tex/floor.bmp");

	CHECK(fs::exists(scratch.Out() / "props/floor.amesh"));
	CHECK(fs::exists(scratch.Out() / "props/tex/floor.atex"));

	CHECK(fs::exists(scratch.Out() / "audio/step.wav"));
	CHECK(report.Assets[0].Kind == AssetKind::Audio);
	CHECK(report.Assets[1].Kind == AssetKind::Mesh);
	CHECK(report.Assets[2].Kind == AssetKind::Texture);
}

TEST_CASE("unknown files can be left out when asked", "[assetc][bake]") {
	const Scratch scratch("nocopy");
	scratch.Write("props/floor.obj", OBJ);
	scratch.Write("audio/step.wav", std::string_view("RIFF....WAVE"));

	Settings settings;
	settings.CopyUnknown = false;
	const Report report = Baked(scratch, settings);

	REQUIRE(report.Assets.size() == 1);
	CHECK(report.Assets[0].Source == "props/floor.obj");
	CHECK_FALSE(fs::exists(scratch.Out() / "audio/step.wav"));
}

TEST_CASE("a model is fitted into the stated size or left at its authored scale", "[assetc][bake]") {
	const Scratch scratch("fit");
	scratch.Write("props/floor.obj", OBJ);

	// The fixture spans 0..1 on X, so both bounds are a scale and a shift of
	// exact binary values; 1e-5 covers a fused multiply-add without hiding a
	// wrong size.
	using Catch::Matchers::WithinAbs;
	Settings fitted;
	fitted.ModelSize = 8.0f;
	Baked(scratch, fitted);
	const engine::assets::MeshData mesh = ReadMesh(scratch.Out() / "props/floor.amesh");
	CHECK_THAT(mesh.Maximum.X, WithinAbs(4.0f, 1e-5f));
	CHECK_THAT(mesh.Minimum.X, WithinAbs(-4.0f, 1e-5f));

	Settings authored;
	authored.ModelSize = 0.0f;
	Baked(scratch, authored);
	const engine::assets::MeshData raw = ReadMesh(scratch.Out() / "props/floor.amesh");
	CHECK_THAT(raw.Minimum.X, WithinAbs(0.0f, 1e-5f));
	CHECK_THAT(raw.Maximum.X, WithinAbs(1.0f, 1e-5f));
}

TEST_CASE("a baked texture carries its mip chain past a resize, or none when asked", "[assetc][bake]") {
	// **The wiring, which is the half a unit test of `BuildMipChain` cannot
	// reach.** The node has to sit after the resize - a chain built before one is
	// dropped again on the way past, and the file that reaches disk has no levels
	// and nothing saying why.
	const Scratch scratch("mips");
	scratch.Write("tex/floor.bmp", BMP);

	Baked(scratch, Settings{});
	const engine::assets::TextureData whole = ReadTexture(scratch.Out() / "tex/floor.atex");
	CHECK(whole.Width == 2);
	CHECK(whole.LevelCount() == 2);
	CHECK(whole.IsValid());

	// Past a resize, where the fixture is shrunk to a single pixel and there is
	// nothing left to halve.
	Settings shrunk;
	shrunk.MaximumTexture = 1;
	const Report report = Baked(scratch, shrunk);
	REQUIRE(report.Assets.size() == 1);
	CHECK(report.Assets[0].Failure.empty());
	const engine::assets::TextureData small = ReadTexture(scratch.Out() / "tex/floor.atex");
	CHECK(small.Width == 1);
	CHECK(small.Height == 1);
	CHECK(small.LevelCount() == 1);

	Settings flat;
	flat.Mipmaps = false;
	Baked(scratch, flat);
	const engine::assets::TextureData single = ReadTexture(scratch.Out() / "tex/floor.atex");
	CHECK(single.Width == 2);
	CHECK(single.LevelCount() == 1);
}

TEST_CASE("number maps of a material shrink and its colour does not", "[assetc][bake]") {
	const Scratch scratch("shrink");
	const auto wide = Striped(2048, 1024);
	for (const char *name : {"colour", "glow", "normal", "packed", "grains", "loose", "slopes"})
		scratch.Write(std::string(name) + ".bmp", wide);
	scratch.Write("small.bmp", Striped(512, 300));
	scratch.Write(
		"stone.mat",
		std::string_view(
			"colour = colour.bmp\nemissive = glow.bmp\nnormal = normal.bmp\npacked_pbr = packed.bmp\n"
			"roughness = small.bmp\nscatter = grains.bmp\n"
		)
	);
	scratch.Write("coat.mat", std::string_view("packed_pbr = slopes.bmp\nwhole_maps = true\n"));
	const auto side = [&](const char *name) {
		const auto texture = ReadTexture(scratch.Out() / (std::string(name) + ".atex"));
		CHECK(texture.IsValid());
		// Down to one texel, whatever the first level is.
		CHECK(engine::assets::MipExtent(texture.Width, texture.LevelCount() - 1) == 1);
		return std::pair(texture.Width, texture.Height);
	};
	const std::pair whole(2048u, 1024u), half(1024u, 512u), quarter(512u, 256u);

	Settings settings;
	settings.Cache = scratch.Out().parent_path() / "cache";
	REQUIRE(Baked(scratch, settings).Failures == 0);
	CHECK(side("normal") == whole);

	// The cache must not answer with the maps of the run before.
	settings.MapShrink = 2;
	REQUIRE(Baked(scratch, settings).Failures == 0);
	for (const char *same : {"colour", "glow", "grains", "loose", "slopes"})
		CHECK(side(same) == whole);
	CHECK(side("normal") == half);
	CHECK(side("packed") == half);
	CHECK(ReadTexture(scratch.Out() / "normal.atex").Pixels[0] == std::byte{50});
	// Half of 300 is under the smallest side.
	CHECK(side("small") == std::pair(512u, 300u));

	settings.MapShrink = 4;
	REQUIRE(Baked(scratch, settings).Failures == 0);
	CHECK(side("normal") == quarter);
	CHECK(side("colour") == whole);

	// One map baked alone still knows what the material says about it.
	settings.Cache.clear();
	settings.MapShrink = 2;
	settings.Only = {"normal.bmp"};
	REQUIRE(Baked(scratch, settings).Failures == 0);
	CHECK(side("normal") == half);
}

TEST_CASE("a static atlas is baked with flipbook metadata", "[assetc][bake]") {
	const Scratch scratch("static-flipbook");
	scratch.Write("effects/atlas.bmp", BMP);

	Settings settings;
	settings.FlipbookSide = 2;
	settings.FlipbookFrames = 3;
	settings.FlipbookFps = 24.0f;
	const Report report = Baked(scratch, settings);

	REQUIRE(report.Failures == 0);
	const engine::assets::TextureData atlas = ReadTexture(scratch.Out() / "effects/atlas.atex");
	CHECK(atlas.FlipbookSide == 2);
	CHECK(atlas.FlipbookFrames == 3);
	CHECK(atlas.FlipbookFrameRate == Catch::Approx(24.0f));

	SECTION("incomplete or unsupported atlas settings refuse the run") {
		Settings invalid;
		invalid.FlipbookSide = 3;
		invalid.FlipbookFrames = 1;
		invalid.FlipbookFps = 24.0f;
		std::string failure;
		const Report refused = assetc::Bake(invalid, failure);
		CHECK(refused.Assets.empty());
		CHECK(failure.find("static flipbook") != std::string::npos);
	}
}

TEST_CASE("a material library's colour map becomes a baked asset name", "[assetc][bake]") {
	const Scratch scratch("mtllib");

	// A textured `.obj` must name its `.mtl` colour map in the mesh. Without the
	// library read it bakes white with no error, and the `.mtl` lands in the
	// store as an `unknown` asset nothing references.
	scratch.Write(
		"props/crate.obj",
		std::string(
			"mtllib crate.mtl\nv 0 0 0\nv 1 0 0\nv 1 0 1\nvn 0 1 0\nusemtl wood\nf 1//1 3//1 "
			"2//1\n"
		)
	);
	scratch.Write("props/crate.mtl", std::string("newmtl wood\nKd 0.5 0.25 0.125\nmap_Kd grain.bmp\n"));
	scratch.Write("props/grain.bmp", BMP);

	// A model may name a library its author did not ship. That is a mesh with
	// no texture, which is exactly what an untextured model is: not a failed
	// bake, and not a reference to an asset that will never exist.
	scratch.Write(
		"props/bare.obj",
		std::string(
			"mtllib gone.mtl\nv 0 0 0\nv 1 0 0\nv 1 0 1\nvn 0 1 0\nusemtl wood\nf 1//1 3//1 "
			"2//1\n"
		)
	);

	const Report report = Baked(scratch, Settings{});
	CHECK(report.Failures == 0);
	CHECK(report.DanglingTextures == 0);
	CHECK(fs::exists(scratch.Out() / "props/grain.atex"));
	CHECK(fs::exists(scratch.Out() / "props/bare.amesh"));

	// The mesh names the baked texture rather than the source spelling, which
	// is the same rule every other format's references go through.
	std::ifstream baked(scratch.Out() / "props/crate.amesh", std::ios::binary);
	REQUIRE(baked);
	const std::string text((std::istreambuf_iterator<char>(baked)), std::istreambuf_iterator<char>());
	CHECK(text.find("props/grain.atex") != std::string::npos);
	CHECK(text.find("grain.bmp") == std::string::npos);
}

TEST_CASE("one bad file costs that file and not the run", "[assetc][bake]") {
	const Scratch scratch("partial");
	scratch.Write("props/good.obj", OBJ);
	scratch.Write("props/broken.png", std::string_view("this is not a png"));
	scratch.Write("props/empty.bmp", std::string_view(""));

	const Report report = Baked(scratch, Settings{});

	CHECK(report.Failures == 2);
	CHECK(fs::exists(scratch.Out() / "props/good.amesh"));
	CHECK_FALSE(fs::exists(scratch.Out() / "props/broken.atex"));

	for (const assetc::Baked &baked : report.Assets) {
		if (baked.Source == "props/broken.png") {
			CHECK_FALSE(baked.Failure.empty());
		}
	}
}

TEST_CASE("a missing input directory is a run that does not start", "[assetc][bake]") {
	Settings settings;
	settings.Input = fs::temp_directory_path() / "assetc-test-does-not-exist";
	settings.Output = fs::temp_directory_path() / "assetc-test-unused";

	std::string failure;
	const Report report = assetc::Bake(settings, failure);

	// Missing input is a run failure, not a failed row.
	CHECK_FALSE(failure.empty());
	CHECK(report.Assets.empty());
}

// --- materials ---------------------------------------------------------------

TEST_CASE("a material's maps are rewritten to the baked textures", "[assetc][bake]") {
	// **The whole point of the `.mat` step.** A material source names the file
	// beside it - `oak_Color.png` - and the baked tree holds `oak_Color.atex`. If
	// the rewrite used any rule other than `BakedName`, the material would
	// resolve to a name no manifest carries and the part would draw the engine
	// default with nothing saying why.
	const Scratch scratch("material");
	scratch.Write("materials/oak_Color.bmp", BMP);
	scratch.Write("materials/oak.mat", std::string_view("# a material\ncolor = oak_Color.bmp\n"));
	scratch.Write("materials/steel_Metalness.bmp", BMP);
	scratch.Write("materials/steel.mat", std::string_view("metalness = steel_Metalness.bmp\n"));
	// An untextured material is a real state rather than a malformed file -
	// `assets/Material.hpp` - so this bakes and draws the engine's default.
	scratch.Write("materials/blank.mat", std::string_view("# nothing chosen yet\n"));
	// **An unknown key is ignored rather than refused.** A baker that refused
	// one would make every material written for a newer engine unbakeable by
	// an older one, on a content tree that outlives a build.
	scratch.Write(
		"materials/forward.mat",
		std::string_view("normal = oak_Normal.png\ncolor = oak_Color.bmp\nroughness = oak_R.png\n")
	);

	const Report report = Baked(scratch, Settings{});
	REQUIRE(report.Failures == 0);

	REQUIRE(fs::exists(scratch.Out() / "materials/oak.amat"));
	CHECK(ReadMaterial(scratch.Out() / "materials/oak.amat").ColourMap == "materials/oak_Color.atex");
	CHECK(
		ReadMaterial(scratch.Out() / "materials/steel.amat").MetalnessMap == "materials/steel_Metalness.atex"
	);
	CHECK(ReadMaterial(scratch.Out() / "materials/blank.amat").ColourMap.empty());
	CHECK(ReadMaterial(scratch.Out() / "materials/forward.amat").ColourMap == "materials/oak_Color.atex");
}

TEST_CASE("a packed PBR material defaults to ORM and accepts channel selectors", "[assetc][bake]") {
	const Scratch scratch("material-packed-pbr");
	scratch.Write("materials/orm.bmp", BMP);
	scratch.Write(
		"materials/packed.mat",
		std::string_view("packed_pbr = orm.bmp\npacked_roughness = a\npacked_height = none\n")
	);
	const Report report = Baked(scratch, Settings{});
	REQUIRE(report.Failures == 0);
	const auto material = ReadMaterial(scratch.Out() / "materials/packed.amat");
	CHECK(material.PackedPbrMap == "materials/orm.atex");
	CHECK(material.OcclusionChannel == 0);
	CHECK(material.RoughnessChannel == 3);
	CHECK(material.MetalnessChannel == 2);
	CHECK(material.HeightChannel == 255);

	// The bytes are numeric values for each semantic, so this texture must
	// reach the PBR sampler without sRGB conversion of its selected channels.
	const auto packed = ReadTexture(scratch.Out() / "materials/orm.atex");
	CHECK(packed.Format == engine::assets::TextureFormat::RGBA8_LINEAR);

	// Studio rebakes a single selected file. It still discovers this material
	// reference, so the standalone texture gets the same numeric format.
	Settings only;
	only.Only = {"materials/orm.bmp"};
	REQUIRE(Baked(scratch, only).Failures == 0);
	CHECK(
		ReadTexture(scratch.Out() / "materials/orm.atex").Format ==
		engine::assets::TextureFormat::RGBA8_LINEAR
	);
}

TEST_CASE("a display and packed PBR map cannot share one source texture", "[assetc][bake]") {
	const Scratch scratch("material-packed-pbr-ambiguous");
	scratch.Write("materials/shared.bmp", BMP);
	scratch.Write(
		"materials/ambiguous.mat", std::string_view("color = shared.bmp\npacked_pbr = shared.bmp\n")
	);

	// A `.atex` has one sampler colour space. Refusing this source prevents a
	// base-colour reader and a PBR reader from silently disagreeing about G/B.
	const Report report = Baked(scratch, Settings{});
	REQUIRE(report.Failures == 1);
	CHECK_FALSE(fs::exists(scratch.Out() / "materials/shared.atex"));
}

TEST_CASE("a material's reference cannot escape the input tree", "[assetc][bake]") {
	// The same refusal a model's texture reference gets, and for the same
	// reason: a name that resolves outside the tree names something no publisher
	// will publish.
	const Scratch scratch("material-escape");
	scratch.Write("materials/bad.mat", std::string_view("color = ../../etc/passwd\n"));

	const Report report = Baked(scratch, Settings{});
	CHECK(report.Failures == 1);
	CHECK(ReadMaterial(scratch.Out() / "materials/bad.amat").ColourMap.empty());
}

// --- baking one source ------------------------------------------------------

TEST_CASE("only the named source is baked, through the whole baker", "[assetc][bake]") {
	// **What the studio's picker needs.** Making one raw file selectable by
	// re-walking a store of six thousand assets takes minutes, and a picker that
	// hung for minutes is one nobody uses.
	const Scratch scratch("only");
	scratch.Write("a.bmp", BMP);
	scratch.Write("b.bmp", BMP);
	scratch.Write("props/floor.obj", OBJ);
	scratch.Write("materials/oak_Color.bmp", BMP);
	scratch.Write("materials/oak.mat", std::string_view("color = oak_Color.bmp\n"));

	Settings settings;
	settings.Only = {"b.bmp"};

	const Report report = Baked(scratch, settings);
	REQUIRE(report.Failures == 0);
	REQUIRE(report.Assets.size() == 1);
	CHECK(report.Assets[0].Output == "b.atex");

	CHECK(fs::exists(scratch.Out() / "b.atex"));
	CHECK_FALSE(fs::exists(scratch.Out() / "a.atex"));
	CHECK_FALSE(fs::exists(scratch.Out() / "props/floor.amesh"));

	// **A filter on the walk and not a second entry point**, which is what makes
	// this hold: a material picked on its own still has its colour map rewritten
	// through `BakedName`. A shortcut path would be a second spelling of that
	// rule, and the failure would be a material resolving to a name no manifest
	// carries - on the editor's path only, which is the half nobody tests.
	Settings material;
	material.Only = {"materials/oak.mat"};
	REQUIRE(Baked(scratch, material).Failures == 0);
	CHECK(ReadMaterial(scratch.Out() / "materials/oak.amat").ColourMap == "materials/oak_Color.atex");

	// **A run failure and not an empty report**, because the caller asked for one
	// specific thing: a report with no rows reads as "nothing to do" and this is
	// "the file you named is gone", which for a picker means a row somebody
	// clicked after the file was deleted underneath them.
	Settings missing;
	missing.Input = scratch.In();
	missing.Output = scratch.Out();
	missing.Only = {"nothing.bmp"};
	std::string failure;
	const Report refused = assetc::Bake(missing, failure);
	CHECK_FALSE(failure.empty());
	CHECK(refused.Assets.empty());
}

namespace {
	// A PMX naming one sheet as `tex\\skin.png`, taken byte for byte from
	// `bake/tests/Model.cpp`.
	//
	// **A PMX because it carries its sheet name inside itself**, which is the
	// shortest way to a mesh with a texture reference in it. The `.obj` route
	// to the same reference (through `mtllib`) is covered by "a material
	// library's colour map becomes a baked asset name" above.
	std::string PmxWithSheet() {
		static constexpr std::array<uint8_t, 347> BYTES{
			{0x50, 0x4D, 0x58, 0x20, 0x00, 0x00, 0x00, 0x40, 0x08, 0x00, 0x00, 0x02, 0x01, 0x01, 0x01, 0x01,
			 0x01, 0x0A, 0x00, 0x00, 0x00, 0x6D, 0x00, 0x6F, 0x00, 0x64, 0x00, 0x65, 0x00, 0x6C, 0x00, 0x0A,
			 0x00, 0x00, 0x00, 0x6D, 0x00, 0x6F, 0x00, 0x64, 0x00, 0x65, 0x00, 0x6C, 0x00, 0x0E, 0x00, 0x00,
			 0x00, 0x63, 0x00, 0x6F, 0x00, 0x6D, 0x00, 0x6D, 0x00, 0x65, 0x00, 0x6E, 0x00, 0x74, 0x00, 0x0E,
			 0x00, 0x00, 0x00, 0x63, 0x00, 0x6F, 0x00, 0x6D, 0x00, 0x6D, 0x00, 0x65, 0x00, 0x6E, 0x00, 0x74,
			 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00,
			 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00,
			 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
			 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00,
			 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
			 0x3F, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x02,
			 0x00, 0x01, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0x74, 0x00, 0x65, 0x00, 0x78, 0x00, 0x5C,
			 0x00, 0x73, 0x00, 0x6B, 0x00, 0x69, 0x00, 0x6E, 0x00, 0x2E, 0x00, 0x70, 0x00, 0x6E, 0x00, 0x67,
			 0x00, 0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x00, 0x6F, 0x00, 0x64, 0x00, 0x79,
			 0x00, 0x08, 0x00, 0x00, 0x00, 0x62, 0x00, 0x6F, 0x00, 0x64, 0x00, 0x79, 0x00, 0xCD, 0xCC, 0x4C,
			 0x3F, 0x9A, 0x99, 0x19, 0x3F, 0xCD, 0xCC, 0xCC, 0x3E, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x00,
			 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xA0, 0x40, 0x00, 0x00, 0x00,
			 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
			 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x3F, 0x00, 0x00, 0x80, 0x3F, 0x00, 0xFF,
			 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00}
		};

		return std::string(reinterpret_cast<const char *>(BYTES.data()), BYTES.size());
	}
}

TEST_CASE("a texture reference to nothing is refused rather than written", "[assetc][bake]") {
	// **The bug this replaces produced a name and no warning.** `Resolve` is
	// lexical: it joins and normalises and never asks whether the file is there,
	// so a model naming `tex/skin.png` in a tree with no such file baked
	// `tex/skin.atex` into the mesh, the publisher signed it, and the client's
	// miss was indistinguishable from a texture still streaming in. The model
	// arrived, drew, and had no textures - which is what every PMX character in
	// this repository's own store did.
	const Scratch scratch("dangling");
	scratch.Write("characters/doll.pmx", PmxWithSheet());
	// **And deliberately no `characters/tex/skin.png`**, which is the whole case.

	const Report report = Baked(scratch, Settings{});

	// The model still bakes - geometry is not what failed, and a run that
	// refused the mesh would lose the half that works.
	CHECK(report.Failures == 0);
	CHECK(fs::exists(scratch.Out() / "characters/doll.amesh"));

	// But the reference is gone and counted, so a caller can say so.
	CHECK(report.DanglingTextures == 1);

	// Cleared, so the submesh draws untextured rather than carrying a name
	// nothing answers to.
	const engine::assets::MeshData mesh = ReadMesh(scratch.Out() / "characters/doll.amesh");
	REQUIRE_FALSE(mesh.Submeshes.empty());
	CHECK(mesh.Submeshes.front().Texture.empty());
}

TEST_CASE("a texture reference beside the model still resolves", "[assetc][bake]") {
	// The ordinary art-tree case, which must keep working: the sheet is where
	// the model says it is, so no resolver is needed and nothing dangles.
	const Scratch scratch("beside");
	scratch.Write("characters/doll.pmx", PmxWithSheet());
	// **BMP bytes under a `.png` name, deliberately.** `bake::ReadImage` picks
	// its decoder from the bytes rather than from the extension, and what the
	// name has to match is what the model asked for.
	scratch.Write("characters/tex/skin.png", BMP);

	const Report report = Baked(scratch, Settings{});
	CHECK(report.Failures == 0);
	CHECK(report.DanglingTextures == 0);
	CHECK(fs::exists(scratch.Out() / "characters/tex/skin.atex"));

	// **The mesh's own reference, which is the thing that was wrong.** Checking
	// only that the sheet baked is what the older case did, and it would have
	// passed on every day this was broken.
	const engine::assets::MeshData mesh = ReadMesh(scratch.Out() / "characters/doll.amesh");
	REQUIRE_FALSE(mesh.Submeshes.empty());
	CHECK(mesh.Submeshes.front().Texture == "characters/tex/skin.atex");
}

TEST_CASE("a resolver places a texture the tree cannot", "[assetc][bake]") {
	// **The flattened-store case, which is what a `cdn` import produces.** The
	// model and its sheet are both `<hash><extension>` in one directory, so
	// `tex/skin.png` names nothing - and only the import log knows the two belong
	// together. `engine::assets::StoreTextureResolver` is the real one; this stands in for
	// it so the wiring is checked without a store.
	const Scratch scratch("resolved");
	scratch.Write("deadbeef.pmx", PmxWithSheet());
	scratch.Write("cafebabe.png", BMP);

	std::string asked;
	Settings settings;
	settings.ResolveTexture = [&asked](std::string_view model, std::string_view reference, std::string &out) {
		CHECK(model == "deadbeef.pmx");
		asked = reference;
		out = "cafebabe.png";
		return true;
	};

	const Report report = Baked(scratch, settings);
	CHECK(report.Failures == 0);

	// **Nothing dangles**, which is the assertion: the resolver's answer is
	// checked against the tree exactly as a lexical one is, so a resolver that
	// lied would be caught here rather than shipped.
	CHECK(report.DanglingTextures == 0);
	CHECK_FALSE(asked.empty());
	CHECK(fs::exists(scratch.Out() / "cafebabe.atex"));

	const engine::assets::MeshData mesh = ReadMesh(scratch.Out() / "deadbeef.amesh");
	REQUIRE_FALSE(mesh.Submeshes.empty());
	CHECK(mesh.Submeshes.front().Texture == "cafebabe.atex");
}

TEST_CASE("a unit bake keeps a model inside the box its bounds describe", "[assetc][bake]") {
	// **The invariant the whole size convention rests on, and breaking it made
	// the culling delete things.**
	//
	// `MeshPart.Size` multiplies a mesh's own coordinates rather than fitting the
	// mesh into a box, while `scene::Bounds::HalfExtent` - which is what
	// `graph::CullAndBound` tests against the frustum - is `Size / 2`. Those two
	// agree only when the mesh's own coordinates fit inside ±0.5. A store baked
	// at authored scale held PMX characters about twenty units tall, so every one
	// of them was culled against a box a tenth of its size: the model vanished
	// while most of it was still on screen, and nothing about the cull was wrong.
	//
	// So this is not a test that a number was passed through. It is the test that
	// a baked mesh is something the renderer's bounding box can describe.
	const Scratch scratch("unit_bounds");
	scratch.Write("huge.pmx", PmxWithSheet());

	Settings settings;
	settings.ModelSize = 1.0f;
	const Report report = Baked(scratch, settings);
	REQUIRE(report.Failures == 0);

	const engine::assets::MeshData mesh = ReadMesh(scratch.Out() / "huge.amesh");

	// Every vertex, not just the derived box - the box is computed from the
	// vertices and would agree with itself either way.
	for (const engine::assets::MeshVertex &vertex : mesh.Vertices) {
		REQUIRE(std::abs(vertex.Position[0]) <= 0.5f + 1e-4f);
		REQUIRE(std::abs(vertex.Position[1]) <= 0.5f + 1e-4f);
		REQUIRE(std::abs(vertex.Position[2]) <= 0.5f + 1e-4f);
	}

	// And the longest axis actually reaches the box, so "fits" is not "shrunk to
	// nothing" - a model scaled to a speck would also pass the check above.
	const float longest = std::max(
		{mesh.Maximum.X - mesh.Minimum.X, mesh.Maximum.Y - mesh.Minimum.Y, mesh.Maximum.Z - mesh.Minimum.Z}
	);
	CHECK(longest == Catch::Approx(1.0f).margin(1e-3f));
}

// --- baking into memory -------------------------------------------------------

TEST_CASE("an empty output bakes into the report, a real one onto disk", "[assetc][memory]") {
	const Scratch scratch("memory");
	scratch.Write("art/tile.bmp", std::span(BMP));

	Settings settings;
	settings.Input = scratch.In();
	// **Empty on purpose.** This is what the editor's memory-only raw folders
	// pass: a person pointed at their art directory and did not ask for a baked
	// copy of it to appear anywhere.
	settings.Output.clear();

	std::string failure;
	const Report report = assetc::Bake(settings, failure);
	REQUIRE(failure.empty());
	REQUIRE(report.Failures == 0);
	REQUIRE(report.Assets.size() == 1);

	const assetc::Baked &baked = report.Assets.front();
	REQUIRE(baked.Output == "art/tile.atex");
	REQUIRE(baked.Kind == AssetKind::Texture);
	REQUIRE_FALSE(baked.Payload.empty());
	REQUIRE(baked.Bytes == baked.Payload.size());

	// The bytes are a texture and not the source file - the whole point is that
	// the *bake* happened, only the writing did not.
	engine::core::ByteReader reader({baked.Payload.data(), baked.Payload.size()});
	engine::assets::TextureData image;
	REQUIRE(engine::assets::Texture::Read(reader, image));
	REQUIRE(image.IsValid());

	// Nothing on disk beside the input, which is the property that makes this
	// safe to point at somebody's art folder.
	std::error_code error;
	REQUIRE_FALSE(fs::exists(scratch.Out(), error));

	// **A run with an output writes files and holds none of them.** Keeping a
	// copy of every asset as well would make a large tree a bake that runs out
	// of memory on success - `Baked::Payload` says so and this is what checks it.
	const Report disk = Baked(scratch, Settings{});
	REQUIRE(disk.Assets.size() == 1);
	CHECK(disk.Assets.front().Payload.empty());
	CHECK(fs::exists(scratch.Out() / "art/tile.atex"));
}

TEST_CASE("a drawing bakes to a texture at the cap rather than past it", "[assetc][bake]") {
	// **The half a unit test of the rasteriser cannot reach**: which node opens
	// the chain, and what `--max-texture` does to a source that has no size of
	// its own. The drawing declares 64 and the cap is 16, so the honest answer
	// is to draw it again at 16 - resampling a 64-pixel rasterisation down would
	// give edges belonging to the box filter instead of to the shapes.
	const Scratch scratch("svg");
	scratch.Write(
		"icons/leaf.svg",
		std::string_view(R"(<svg width="64" height="64"><rect width="64" height="64" fill="#00ff00"/></svg>)")
	);

	CHECK(BakedName("icons/leaf.svg") == "icons/leaf.atex");

	Settings capped;
	capped.MaximumTexture = 16;
	const Report report = Baked(scratch, capped);

	REQUIRE(report.Assets.size() == 1);
	CHECK(report.Assets[0].Failure.empty());
	CHECK(report.Assets[0].Kind == AssetKind::Texture);
	CHECK(report.Assets[0].Output == "icons/leaf.atex");

	const engine::assets::TextureData texture = ReadTexture(scratch.Out() / "icons/leaf.atex");
	CHECK(texture.Width == 16);
	CHECK(texture.Height == 16);

	// Solid green to the edge, which a downscale of a rasterisation would also
	// give - the assertion that separates them is that nothing was drawn at 64
	// at all, and the mip chain below is what says the texture arrived whole.
	CHECK(static_cast<int>(texture.Pixels[1]) == 255);
	CHECK(texture.LevelCount() == 5);

	// Uncapped, the drawing keeps the size it declares.
	const Report whole = Baked(scratch, Settings{});
	REQUIRE(whole.Assets.size() == 1);
	CHECK(ReadTexture(scratch.Out() / "icons/leaf.atex").Width == 64);
}

TEST_CASE("a drawing this cannot draw fails its own row and not the run", "[assetc][bake]") {
	// The refusal has to survive the whole pipeline as a message naming the
	// feature: a bake tool's report is where somebody finds out that their icon
	// used a gradient.
	const Scratch scratch("svg-refused");
	scratch.Write("tex/floor.bmp", BMP);
	scratch.Write(
		"icons/fancy.svg",
		std::string_view(R"(<svg width="8" height="8"><text x="0" y="4">hello</text></svg>)")
	);

	const Report report = Baked(scratch, Settings{});
	REQUIRE(report.Assets.size() == 2);
	CHECK(report.Failures == 1);

	const assetc::Baked &icon =
		report.Assets[0].Source == "icons/fancy.svg" ? report.Assets[0] : report.Assets[1];
	CHECK(icon.Failure.find("text") != std::string::npos);
}

TEST_CASE("a refused form is not decoded, not copied and says why", "[assetc][content]") {
	// **The refusal has to land before the dispatch on extension**, because the
	// point of turning a form off is that its parser is never reached - an SVG
	// this deployment does not want must not go through the rasteriser first
	// and be discarded after. The evidence is that nothing was written for it,
	// including under `CopyUnknown`, which is the branch a late gate would miss.
	Scratch scratch("refused");
	scratch.Write("art/tile.bmp", std::span(BMP.data(), BMP.size()));
	scratch.Write("art/logo.svg", R"(<svg width="8" height="8"><rect width="8" height="8"/></svg>)");
	scratch.Write("clips/intro.mp4", "not really an mp4");

	Settings settings;
	settings.Content.Allow(engine::assets::ContentForm::Svg, false);
	settings.Content.Allow(engine::assets::ContentForm::Mp4, false);

	const Report report = Baked(scratch, settings);
	CHECK(report.Refused == 2);

	// **Counted apart from `Failures`**, so a caller treating any failure as a
	// broken bake is not broken by a deployment deciding it does not want SVGs.
	CHECK(report.Failures == 0);

	CHECK(fs::exists(scratch.Out() / "art/tile.atex"));
	CHECK_FALSE(fs::exists(scratch.Out() / "art/logo.atex"));
	CHECK_FALSE(fs::exists(scratch.Out() / "clips/intro.mp4"));

	// And each refused source keeps a row saying which form it was, because
	// "fewer assets than the input holds" with nothing to explain it is the
	// mystery the whole settings layer exists to end.
	size_t named = 0;
	for (const assetc::Baked &row : report.Assets) {
		if (row.Failure.find("refused") == std::string::npos) {
			continue;
		}
		named++;
		CHECK((row.Failure.find("svg") != std::string::npos || row.Failure.find("mp4") != std::string::npos));
	}
	CHECK(named == 2);
}

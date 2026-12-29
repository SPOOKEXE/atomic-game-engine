// The cook as a whole: what a second run repeats, what a model gives besides
// its mesh, what a shader refuses and what each machine is given.
//
// Incremental runs are judged by counts of work and never by time.

#include <engine/assets/Material.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/assets/WorkLog.hpp>
#include <engine/bake/Importer.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <assetc/Bake.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.assetc.pipeline")
TEST_DEPENDS("engine.bake.importer")
TEST_DEPENDS("engine.assets.texture-block")
TEST_DEPENDS("engine.assets.work_log")

namespace {
	namespace fs = std::filesystem;
	using assetc::Note;
	using assetc::Report;
	using assetc::Settings;
	using engine::assets::AssetKind;
	using engine::assets::DeliveryProfile;
	using engine::assets::TextureFormat;
	using engine::bake::ImportSeverity;

	struct Tree {
		fs::path Root;

		Tree() {
			std::random_device device;
			Root = fs::temp_directory_path() / ("assetc-pipeline-" + std::to_string(device()));
			fs::create_directories(Root / "in");
		}
		~Tree() {
			std::error_code error;
			fs::remove_all(Root, error);
		}
		Tree(const Tree &) = delete;
		Tree &operator=(const Tree &) = delete;

		void Write(const std::string &name, std::string_view text) const {
			const fs::path path = Root / "in" / name;
			fs::create_directories(path.parent_path());
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			file.write(text.data(), static_cast<std::streamsize>(text.size()));
			REQUIRE(file.good());
		}

		Settings Cooked(const char *out, const char *cache = "cache") const {
			Settings settings;
			settings.Input = Root / "in";
			settings.Output = Root / out;
			if (cache != nullptr) settings.Cache = Root / cache;
			return settings;
		}
	};

	std::string Read(const fs::path &path) {
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

	std::map<std::string, std::string> Files(const fs::path &root) {
		std::map<std::string, std::string> out;
		for (const auto &entry : fs::recursive_directory_iterator(root))
			if (entry.is_regular_file())
				out[entry.path().lexically_relative(root).generic_string()] = Read(entry.path());
		return out;
	}

	Report Run(const Settings &settings) {
		std::string failure;
		Report report = assetc::Bake(settings, failure);
		CHECK(failure.empty());
		return report;
	}

	template <typename Asset, typename Format> Asset Load(const std::string &bytes) {
		engine::core::ByteReader reader(std::as_bytes(std::span(bytes.data(), bytes.size())));
		Asset out;
		REQUIRE(Format::Read(reader, out));
		return out;
	}
	const auto LoadTexture = Load<engine::assets::TextureData, engine::assets::Texture>;
	const auto LoadMaterial = Load<engine::assets::MaterialData, engine::assets::Material>;
	const auto LoadMesh = Load<engine::assets::MeshData, engine::assets::Mesh>;

	// A 24-bit bitmap of a gradient, so no two seeds make one picture.
	std::string Bitmap(uint32_t width, uint32_t height, uint32_t seed) {
		std::string out(54, '\0');
		const auto put = [&out](size_t at, uint32_t value) {
			for (size_t byte = 0; byte < 4; byte++)
				out[at + byte] = static_cast<char>(value >> (8 * byte));
		};
		out[0] = 'B';
		out[1] = 'M';
		put(10, 54);
		put(14, 40);
		put(18, width);
		put(22, height);
		out[26] = 1;
		out[28] = 24;
		const uint32_t stride = (width * 3 + 3) / 4 * 4;
		for (uint32_t y = 0; y < height; y++) {
			std::string row(stride, '\0');
			for (uint32_t x = 0; x < width; x++) {
				row[x * 3] = static_cast<char>(seed);
				row[x * 3 + 1] = static_cast<char>(y * 255 / height);
				row[x * 3 + 2] = static_cast<char>(x * 255 / width);
			}
			out += row;
		}
		put(2, static_cast<uint32_t>(out.size()));
		return out;
	}

	// A rippled sheet, so a level of detail has something to take away.
	std::string Sheet(uint32_t side, std::string_view header) {
		std::string out(header);
		for (uint32_t y = 0; y <= side; y++)
			for (uint32_t x = 0; x <= side; x++)
				out += "v " + std::to_string(x) + " " +
					   std::to_string(0.3 * std::sin(static_cast<double>(x * y) * 0.2)) + " " +
					   std::to_string(y) + "\n";
		for (uint32_t y = 0; y < side; y++)
			for (uint32_t x = 0; x < side; x++) {
				const uint32_t a = y * (side + 1) + x + 1;
				const uint32_t b = a + side + 1;
				out +=
					"f " + std::to_string(a) + " " + std::to_string(b) + " " + std::to_string(b + 1) + "\n";
				out += "f " + std::to_string(a) + " " + std::to_string(b + 1) + " " + std::to_string(a + 1) +
					   "\n";
			}
		return out;
	}

	bool Says(const Report &report, ImportSeverity severity, std::string_view node, std::string_view reason) {
		return std::any_of(report.Notes.begin(), report.Notes.end(), [&](const Note &note) {
			return note.Severity == severity && note.Node == node &&
				   note.Reason.find(reason) != std::string::npos;
		});
	}
}

TEST_CASE("a second cook repeats only what changed", "[assetc][cache]") {
	const Tree tree;
	tree.Write("walls/brick.bmp", Bitmap(16, 16, 1));
	tree.Write("walls/brick_n.bmp", Bitmap(16, 16, 2));
	tree.Write("walls/brick.mat", "color = brick.bmp\nnormal = brick_n.bmp\n");
	tree.Write("props/sheet.obj", Sheet(4, "mtllib sheet.mtl\nusemtl cloth\n"));
	tree.Write("props/sheet.mtl", "newmtl cloth\nmap_Kd cloth.bmp\n");
	tree.Write("props/cloth.bmp", Bitmap(8, 8, 3));
	constexpr size_t SOURCES = 6;

	const Settings settings = tree.Cooked("out");
	const Report cold = Run(settings);
	CHECK(cold.Cooked == SOURCES);
	CHECK(cold.Reused == 0);
	CHECK(cold.Written == SOURCES);
	CHECK(cold.Failures == 0);

	const Report warm = Run(settings);
	CHECK(warm.Cooked == 0);
	CHECK(warm.Reused == SOURCES);
	CHECK(warm.Written == 0);
	CHECK(warm.Unchanged == SOURCES);
	// A reused row says all that a cooked one does.
	REQUIRE(warm.Assets.size() == cold.Assets.size());
	for (size_t index = 0; index < cold.Assets.size(); index++) {
		CHECK(warm.Assets[index].Output == cold.Assets[index].Output);
		CHECK(warm.Assets[index].Bytes == cold.Assets[index].Bytes);
		CHECK(warm.Assets[index].Kind == cold.Assets[index].Kind);
	}

	// A picture's pixels are the picture's business. The mesh and the material
	// that name it stand.
	tree.Write("props/cloth.bmp", Bitmap(8, 8, 9));
	Report touched = Run(settings);
	CHECK(touched.Cooked == 1);
	CHECK(touched.Reused == SOURCES - 1);
	CHECK(touched.Written == 1);

	// The material library is read into the mesh, so both are cooked.
	tree.Write("props/sheet.mtl", "newmtl cloth\nmap_Kd cloth.bmp\nKd 1 0 0\n");
	touched = Run(settings);
	CHECK(touched.Cooked == 2);
	CHECK(touched.Written == 2);
	CHECK(LoadMesh(Read(settings.Output / "props/sheet.amesh")).Submeshes.at(0).BaseColour[1] == 0.0f);

	// Going back is no work at all: the older result is still held.
	tree.Write("props/sheet.mtl", "newmtl cloth\nmap_Kd cloth.bmp\n");
	touched = Run(settings);
	CHECK(touched.Cooked == 0);
	CHECK(touched.Written == 2);

	// Becoming a normal map changes how the picture is read.
	tree.Write("walls/brick.mat", "color = brick.bmp\nnormal = ../props/cloth.bmp\n");
	touched = Run(settings);
	CHECK(touched.Cooked == 3);
	CHECK(LoadTexture(Read(settings.Output / "props/cloth.atex")).Format == TextureFormat::RGBA8_LINEAR);

	// A setting that reaches the output cooks again, and its result stands apart
	// from the one before it.
	Settings smaller = settings;
	smaller.MaximumTexture = 4;
	CHECK(Run(smaller).Cooked == SOURCES);
	CHECK(Run(settings).Cooked == 0);
	CHECK(LoadTexture(Read(settings.Output / "walls/brick.atex")).Width == 16);

	// A file that was looked for and was missing is a dependency too.
	fs::remove(tree.Root / "in/props/cloth.bmp");
	Report missing = Run(settings);
	CHECK(missing.DanglingTextures == 1);
	CHECK(Says(missing, ImportSeverity::Warning, "cloth", "not in the input tree"));
	CHECK(LoadMesh(Read(settings.Output / "props/sheet.amesh")).Submeshes.at(0).Texture.empty());
	// The warning is repeated by a run that cooks nothing.
	missing = Run(settings);
	CHECK(missing.Cooked == 0);
	CHECK(missing.DanglingTextures == 1);
	CHECK(Says(missing, ImportSeverity::Warning, "cloth", "not in the input tree"));
	tree.Write("props/cloth.bmp", Bitmap(8, 8, 9));
	(void)Run(settings);
	CHECK(
		LoadMesh(Read(settings.Output / "props/sheet.amesh")).Submeshes.at(0).Texture == "props/cloth.atex"
	);
}

TEST_CASE(
	"a glTF with its buffer in a file is cooked with it, and again when it changes", "[assetc][cache]"
) {
	const Tree tree;
	const auto corners = [](float side) {
		engine::core::ByteWriter writer;
		for (const float value : {0.0f, 0.0f, 0.0f, side, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f})
			writer.WriteFloat(value);
		const std::vector<std::byte> bytes = writer.TakeBytes();
		return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
	};
	const auto naming = [](const std::string &file) {
		return R"({"asset":{"version":"2.0"},"nodes":[{"mesh":0}],)"
			   R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
			   R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],)"
			   R"("bufferViews":[{"buffer":0,"byteLength":36}],)"
			   R"("buffers":[{"byteLength":36,"uri":")" +
			   file + R"("}]})";
	};
	tree.Write("props/tent.gltf", naming("tent%20data.bin"));
	tree.Write("props/tent data.bin", corners(1.0f));
	const Settings settings = tree.Cooked("out");
	Report report = Run(settings);
	CHECK(report.Failures == 0);
	// Its width for its depth, because a cook may fit a model to a size.
	const auto shape = [&] {
		float most[3] = {-1e9f, -1e9f, -1e9f}, least[3] = {1e9f, 1e9f, 1e9f};
		for (const auto &vertex : LoadMesh(Read(settings.Output / "props/tent.amesh")).Vertices)
			for (size_t axis = 0; axis < 3; axis++) {
				most[axis] = std::max(most[axis], vertex.Position[axis]);
				least[axis] = std::min(least[axis], vertex.Position[axis]);
			}
		return (most[0] - least[0]) / (most[2] - least[2]);
	};
	CHECK(std::abs(shape() - 1.0f) < 0.01f);
	CHECK(Run(settings).Cooked == 0);
	tree.Write("props/tent data.bin", corners(3.0f));
	CHECK(Run(settings).Cooked >= 1);
	CHECK(std::abs(shape() - 3.0f) < 0.01f);

	// Neither a missing file nor one outside the input is read.
	for (const char *file : {"gone.bin", "../../secret.bin"}) {
		std::ofstream(tree.Root / "secret.bin", std::ios::binary) << corners(1.0f);
		tree.Write("props/tent.gltf", naming(file));
		report = Run(settings);
		CHECK(report.Failures == 1);
		CHECK(Says(report, ImportSeverity::Error, "", file));
	}
}

TEST_CASE("a cook is the same bytes every time, and a broken cache is only a miss", "[assetc][cache]") {
	const Tree tree;
	for (uint32_t index = 0; index < 4; index++)
		tree.Write("t" + std::to_string(index) + ".bmp", Bitmap(20 + index, 12, index));
	tree.Write("sheet.obj", Sheet(12, "usemtl a\n"));

	const auto all = [&](const char *out, const char *cache) {
		Settings settings = tree.Cooked(out, cache);
		settings.Profiles = {DeliveryProfile::Desktop, DeliveryProfile::Mobile, DeliveryProfile::Vr};
		settings.MeshLods = true;
		return settings;
	};
	const Report plain = Run(all("one", nullptr));
	REQUIRE(plain.Failures == 0);
	const auto wanted = Files(tree.Root / "one");
	REQUIRE(wanted.size() > 5);
	(void)Run(all("two", "cache"));
	CHECK(Files(tree.Root / "two") == wanted);

	// Every file of the cache is damaged in turn, in ways a disk or a stopped
	// process damages one. The output must never notice.
	std::vector<fs::path> held;
	for (const auto &entry : fs::recursive_directory_iterator(tree.Root / "cache"))
		if (entry.is_regular_file()) held.push_back(entry.path());
	std::sort(held.begin(), held.end());
	REQUIRE(held.size() > wanted.size());
	size_t cooked = 0;
	for (size_t index = 0; index < held.size(); index++) {
		const std::string sound = Read(held[index]);
		std::string damaged = sound;
		if (index % 3 == 0)
			damaged.resize(damaged.size() / 2);
		else if (index % 3 == 1)
			damaged[damaged.size() / 2] = static_cast<char>(damaged[damaged.size() / 2] ^ 0x10);
		else
			damaged.clear();
		std::ofstream(held[index], std::ios::binary | std::ios::trunc) << damaged;
		fs::remove_all(tree.Root / "three");
		const Report again = Run(all("three", "cache"));
		CHECK(again.Failures == 0);
		cooked += again.Cooked;
		CHECK(Files(tree.Root / "three") == wanted);
		// Whatever was cooked again is whole again.
		CHECK(Run(all("three", "cache")).Cooked == 0);
	}
	// The one file that is no cook is the list of outputs.
	CHECK(cooked >= held.size() - 1);
}

TEST_CASE("a flipbook file cuts the picture beside it into frames", "[assetc][cache]") {
	const Tree tree;
	tree.Write("fx/fire.bmp", Bitmap(16, 16, 1));
	tree.Write("fx/smoke.bmp", Bitmap(16, 16, 2));
	tree.Write("fx/fire.flipbook", "# Four by four.\nside = 4\r\nframes = 14 # two are empty\n\nfps=12.5\n");
	const Settings settings = tree.Cooked("out");
	const Report cold = Run(settings);
	CHECK(cold.Failures == 0);
	auto files = Files(settings.Output);
	// The file is about the picture. It is no asset itself.
	CHECK(files.size() == 2);
	const auto fire = LoadTexture(files.at("fx/fire.atex"));
	CHECK(fire.FlipbookSide == 4);
	CHECK(fire.FlipbookFrames == 14);
	CHECK(fire.FlipbookFrameRate == 12.5f);
	CHECK(LoadTexture(files.at("fx/smoke.atex")).FlipbookFrames == 0);
	CHECK(Run(settings).Cooked == 0);

	// The picture is cooked again for a changed file, and its neighbour is not.
	tree.Write("fx/fire.flipbook", "side = 2\nframes = 4\nfps = 24\n");
	Report touched = Run(settings);
	CHECK(touched.Written == 1);
	CHECK(LoadTexture(Read(settings.Output / "fx/fire.atex")).FlipbookSide == 2);
	// One that arrives later is seen too.
	tree.Write("fx/smoke.flipbook", "side = 1\nframes = 1\nfps = 1\n");
	CHECK(Run(settings).Written == 1);
	CHECK(LoadTexture(Read(settings.Output / "fx/smoke.atex")).FlipbookFrames == 1);

	// A wrong one fails its picture and says which line.
	for (const char *line : {"sides = 2", "side = 300", "frames", "fps = fast"}) {
		tree.Write("fx/fire.flipbook", std::string("side = 2\nframes = 4\nfps = 24\n") + line + "\n");
		touched = Run(settings);
		CHECK(touched.Failures == 1);
		CHECK(Says(touched, ImportSeverity::Error, "fx/fire.flipbook", line));
	}
	tree.Write("fx/fire.flipbook", "side = 3\nframes = 4\nfps = 24\n");
	CHECK(Run(settings).Failures == 1);
}

TEST_CASE("an output whose source is gone is taken away, and nothing else is", "[assetc][cache]") {
	const Tree tree;
	tree.Write("a.bmp", Bitmap(8, 8, 1));
	tree.Write("b.bmp", Bitmap(8, 8, 2));
	tree.Write("c.bmp", Bitmap(8, 8, 3));
	tree.Write("sheet.obj", Sheet(12, "usemtl a\n"));
	Settings settings = tree.Cooked("out");
	settings.MeshLods = true;
	settings.Profiles = {DeliveryProfile::Desktop};
	REQUIRE(Run(settings).Failures == 0);
	const auto held = [&](const char *name) { return fs::exists(settings.Output / name); };
	REQUIRE(held("@desktop/a.atex"));
	const size_t first = Files(settings.Output).size();

	// A file somebody else put there, and one that was edited by hand.
	std::ofstream(settings.Output / "foreign.spv") << "words";
	std::ofstream(settings.Output / "b.atex", std::ios::binary | std::ios::trunc) << "edited";
	fs::remove(tree.Root / "in/a.bmp");
	fs::remove(tree.Root / "in/b.bmp");

	// One source of a tree says nothing about the others.
	Settings one = settings;
	one.Only = {"c.bmp"};
	CHECK(Run(one).Removed == 0);
	CHECK(held("a.atex"));
	// Neither does a run that stopped.
	Settings stopped = settings;
	stopped.Progress = [](size_t done, size_t, std::string_view) { return done < 1; };
	CHECK(Run(stopped).Cancelled);
	CHECK(held("a.atex"));

	const Report pruned = Run(settings);
	CHECK(pruned.Cooked == 0);
	CHECK(pruned.Removed == 3);
	CHECK_FALSE(held("a.atex"));
	CHECK_FALSE(held("@desktop/a.atex"));
	CHECK_FALSE(held("@desktop/b.atex"));
	CHECK(held("b.atex"));
	CHECK(held("foreign.spv"));
	CHECK(Files(settings.Output).size() == first + 1 - 3);
	CHECK(Run(settings).Removed == 0);

	// A source that broke keeps what its last good cook gave.
	const std::string good = Read(settings.Output / "c.atex");
	tree.Write("c.bmp", "BM not a picture");
	const Report broken = Run(settings);
	CHECK(broken.Failures == 1);
	CHECK(broken.Removed == 0);
	CHECK(Read(settings.Output / "c.atex") == good);
	tree.Write("c.bmp", Bitmap(8, 8, 3));

	// A setting that no longer asks for a copy takes the copy away.
	settings.MeshLods = false;
	settings.Profiles.clear();
	CHECK(Run(settings).Removed >= 2);
	CHECK(Files(settings.Output).size() == 4);
}

TEST_CASE("a model's materials become maps the engine can sample", "[assetc][materials]") {
	const Tree tree;
	tree.Write("cars/normal.bmp", Bitmap(8, 8, 7));
	tree.Write("cars/rough.bmp", Bitmap(8, 8, 200));
	tree.Write("cars/car.toy", "TOYMODEL");

	// A format of the caller's own, which is also the shortest way to say
	// exactly what a source holds.
	engine::bake::ImporterRegistry registry = engine::bake::ImporterRegistry::BuiltIn();
	engine::bake::Importer toy;
	toy.Name = "toy";
	toy.Extensions = {"toy"};
	toy.Sniff = [](std::span<const std::byte> bytes) {
		return bytes.size() == 8 && static_cast<char>(bytes[0]) == 'T';
	};
	toy.Model = [](std::span<const std::byte>, engine::bake::ImportedModel &out, engine::bake::ImportNote &) {
		const std::string inside = Bitmap(8, 8, 50);
		const auto bytes = std::as_bytes(std::span(inside.data(), inside.size()));
		out.Embedded.push_back({"skins/paint.bmp", {bytes.begin(), bytes.end()}});
		const char *names[] = {"Paint", "Glass 1", "Chrome", "Broken"};
		for (uint32_t index = 0; index < 4; index++) {
			for (uint32_t corner = 0; corner < 3; corner++) {
				engine::assets::MeshVertex vertex{};
				vertex.Position[0] = static_cast<float>(corner == 1) + static_cast<float>(index);
				vertex.Position[2] = static_cast<float>(corner == 2);
				vertex.Normal[1] = 1.0f;
				out.Mesh.Indices.push_back(static_cast<uint32_t>(out.Mesh.Vertices.size()));
				out.Mesh.Vertices.push_back(vertex);
			}
			engine::assets::Submesh run;
			run.FirstIndex = index * 3;
			run.IndexCount = 3;
			run.Material = names[index];
			out.Mesh.Submeshes.push_back(run);
			engine::bake::ImportedMaterial material;
			material.Name = names[index];
			out.Materials.push_back(material);
		}
		out.Mesh.ComputeBounds();
		out.Mesh.Submeshes[0].Texture = "skins/paint.bmp";
		// One image inside the model for colour, one beside it for relief, and
		// separate images with factors for the surface.
		out.Materials[0].BaseColourMap = "skins/paint.bmp";
		out.Materials[0].NormalMap = "normal.bmp";
		out.Materials[0].Roughness = {"rough.bmp", 0};
		out.Materials[0].RoughnessFactor = 0.5f;
		out.Materials[0].Metalness = {"skins/paint.bmp", 1};
		out.Materials[0].MetalnessFactor = 1.0f;
		out.Materials[0].Emissive[0] = 0.25f;
		out.Materials[0].EmissiveMap = "skins/paint.bmp";
		// No maps at all, only numbers.
		out.Materials[1].RoughnessFactor = 0.2f;
		out.Materials[1].Transmission = 0.75f;
		out.Materials[1].IndexOfRefraction = 1.45f;
		// One image that already holds everything where the engine can read it.
		out.Materials[2].Occlusion = {"rough.bmp", 0};
		out.Materials[2].Roughness = {"rough.bmp", 1};
		out.Materials[2].RoughnessFactor = 1.0f;
		out.Materials[2].DiffuseTransmission = 0.5f;
		out.Materials[2].DiffuseTransmissionMap = {"rough.bmp", 1};
		// A map nobody has.
		out.Materials[3].NormalMap = "gone.bmp";
		return true;
	};
	REQUIRE(registry.Add(toy));

	Settings settings = tree.Cooked("out");
	settings.Importers = &registry;
	const Report report = Run(settings);
	CHECK(report.Failures == 0);
	CHECK(report.DanglingTextures == 0);
	CHECK(Says(report, ImportSeverity::Warning, "Broken", "gone.bmp"));
	const auto files = Files(settings.Output);

	const auto mesh = LoadMesh(files.at("cars/car.amesh"));
	CHECK(mesh.Submeshes.at(0).Texture == "cars/car.paint.atex");
	CHECK(LoadTexture(files.at("cars/car.paint.atex")).Format == TextureFormat::RGBA8);

	const auto paint = LoadMaterial(files.at("cars/car.Paint.amat"));
	CHECK(paint.ColourMap == "cars/car.paint.atex");
	// Named after the picture, so another model beside it shares the copy.
	CHECK(paint.NormalMap == "cars/normal.linear.atex");
	CHECK(LoadTexture(files.at(paint.NormalMap)).Format == TextureFormat::RGBA8_LINEAR);
	CHECK(paint.EmissiveMap == "cars/car.Paint-emissive.atex");
	CHECK(paint.PackedPbrMap == "cars/car.Paint-surface.atex");
	const auto surface = LoadTexture(files.at(paint.PackedPbrMap));
	const auto rough = LoadTexture(files.at("cars/rough.atex"));
	const auto metal = LoadTexture(files.at("cars/car.paint.atex"));
	REQUIRE(surface.Pixels.size() == rough.Pixels.size());
	for (size_t at = 0; at < surface.Pixels.size(); at += 4) {
		CHECK(std::to_integer<int>(surface.Pixels[at + paint.OcclusionChannel]) == 255);
		CHECK(
			std::abs(
				std::to_integer<int>(surface.Pixels[at + paint.RoughnessChannel]) * 2 -
				std::to_integer<int>(rough.Pixels[at])
			) <= 1
		);
		CHECK(surface.Pixels[at + paint.MetalnessChannel] == metal.Pixels[at + 1]);
	}

	const auto glass = LoadMaterial(files.at("cars/car.Glass_1.amat"));
	CHECK(glass.TransmissionFactor == 0.75f);
	CHECK(glass.IndexOfRefraction == 1.45f);
	const auto constant = LoadTexture(files.at(glass.PackedPbrMap));
	CHECK(constant.Width == 4);
	CHECK(std::to_integer<int>(constant.Pixels[glass.RoughnessChannel]) == 51);
	CHECK(std::to_integer<int>(constant.Pixels[glass.MetalnessChannel]) == 0);

	const auto chrome = LoadMaterial(files.at("cars/car.Chrome.amat"));
	CHECK(chrome.PackedPbrMap == "cars/rough.linear.atex");
	CHECK(chrome.OcclusionChannel == 0);
	CHECK(chrome.RoughnessChannel == 1);
	CHECK(chrome.MetalnessChannel == 255);
	// Light that comes through is what the engine scatters, with the grains left whole.
	CHECK(chrome.Scattering == 0.5f);
	CHECK(chrome.ScatterMap == "cars/car.Chrome-scatter.atex");
	const auto scatter = LoadTexture(files.at(chrome.ScatterMap));
	CHECK(scatter.Format == TextureFormat::RGBA8_LINEAR);
	for (size_t at = 0; at < scatter.Pixels.size(); at += 4) {
		CHECK(scatter.Pixels[at] == std::byte{255});
		CHECK(scatter.Pixels[at + 1] == rough.Pixels[at + 1]);
	}
	CHECK(paint.Scattering == 0.0f);
	CHECK(paint.ScatterMap.empty());
	CHECK(LoadMaterial(files.at("cars/car.Broken.amat")).NormalMap.empty());

	// A copy of a picture's pixels does make the model depend on them.
	CHECK(Run(settings).Cooked == 0);
	tree.Write("cars/normal.bmp", Bitmap(8, 8, 8));
	CHECK(Run(settings).Cooked == 2);
	// A reader that gives other results says so by its version.
	engine::bake::ImporterRegistry newer = engine::bake::ImporterRegistry::BuiltIn();
	toy.Version = 2;
	REQUIRE(newer.Add(toy));
	settings.Importers = &newer;
	CHECK(Run(settings).Cooked == 3);
}

TEST_CASE("a material that its shader cannot use says which key and why", "[assetc][materials]") {
	const Tree tree;
	tree.Write("mask.bmp", Bitmap(8, 8, 1));
	tree.Write(
		"fx/ripple.glsl",
		"#pragma parameter vec3 tint = 1, 1, 1\n#pragma parameter float speed = 2\n#pragma texture mask\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n"
	);
	tree.Write(
		"fx/good.mat",
		"shader = ripple\nparameter.tint = 1, 0.5, 0.25\ntexture.mask = ../mask.bmp\nspecular = 0.5\n"
		"scatter = ../mask.bmp\nscattering = 0.25\nsparkle = 0.75\nsparkle_grains = 900\n"
	);
	tree.Write("fx/stock.mat", "shader = engine.Burn\nparameter.level = 0.25\n");
	tree.Write(
		"fx/bad.mat",
		"shader = ripple\nparameter.tint = 1\nparameter.tnit = 1, 1, 1\ntexture.noise = ../mask.bmp\n"
		"ior = glass\nsparkle = 2\nwetness = 1\n"
	);
	tree.Write("fx/unknown.mat", "shader = later\n");

	const Settings settings = tree.Cooked("out");
	const Report report = Run(settings);
	const auto good = LoadMaterial(Read(settings.Output / "fx/good.amat"));
	CHECK(good.Shader == "ripple");
	CHECK(good.Texture0 == "mask.atex");
	CHECK(good.SpecularFactor == 0.5f);
	CHECK(good.ScatterMap == "mask.atex");
	CHECK(good.Scattering == 0.25f);
	CHECK(good.Sparkle == 0.75f);
	CHECK(good.SparkleGrains == 900.0f);
	CHECK(good.Parameters[1] == 0.5f);
	CHECK(good.ParameterMask == 0b0111);
	CHECK(LoadMaterial(Read(settings.Output / "fx/stock.amat")).ParameterMask != 0);

	CHECK(report.Failures == 1);
	CHECK(Says(report, ImportSeverity::Error, "parameter.tint", "wants 3 numbers"));
	CHECK(Says(report, ImportSeverity::Error, "parameter.tnit", "it declares tint, speed"));
	CHECK(Says(report, ImportSeverity::Error, "texture.noise", "it declares mask"));
	CHECK(Says(report, ImportSeverity::Error, "ior", "'glass' is not one number"));
	CHECK(Says(report, ImportSeverity::Error, "sparkle", "0 to 1"));
	CHECK(Says(report, ImportSeverity::Warning, "wetness", "no such key"));
	CHECK(Says(report, ImportSeverity::Warning, "later", "nothing checks it"));

	// The declaration is read into the material, so editing it cooks again.
	CHECK(Run(settings).Cooked == 1);
	tree.Write("fx/ripple.glsl", "#pragma parameter float tint = 1\n");
	const Report changed = Run(settings);
	CHECK(changed.Cooked == 3);
	CHECK(changed.Failures == 2);

	const std::string json = assetc::ReportJson(report);
	CHECK(json.find("\"file\": \"fx/bad.mat\"") != std::string::npos);
	CHECK(json.find("\"node\": \"parameter.tnit\"") != std::string::npos);
	CHECK(assetc::ReportJson(report) == json);
	CHECK(assetc::Describe(Note{ImportSeverity::Error, "a.glb", "Body", "why"}) == "error: a.glb: Body: why");
}

TEST_CASE("a material can name a texture of the content store", "[assetc][material]") {
	const Tree tree;
	tree.Write("ground/wet.bmp", Bitmap(8, 8, 1));
	tree.Write(
		"ground/grass.mat",
		"colour = materials/polyhaven/grass_Color.atex\nroughness = wet.bmp\nspecular = 0.5\n"
	);
	// Each of these means a file near the material, and there is none.
	tree.Write(
		"ground/lost.mat",
		"colour = grass_Color.atex\nnormal = ../stone/grass_Normal.atex\nheight = stone/grass_Height.png\n"
	);
	const Settings settings = tree.Cooked("out");
	const Report report = Run(settings);
	CHECK(report.Failures == 0);

	const auto grass = LoadMaterial(Read(settings.Output / "ground/grass.amat"));
	CHECK(grass.ColourMap == "materials/polyhaven/grass_Color.atex");
	CHECK(grass.RoughnessMap == "ground/wet.atex");
	CHECK(grass.SpecularFactor == 0.5f);
	const auto lost = LoadMaterial(Read(settings.Output / "ground/lost.amat"));
	CHECK(lost.ColourMap == "ground/grass_Color.atex");
	CHECK(lost.NormalMap == "stone/grass_Normal.atex");
	CHECK(lost.HeightMap == "ground/stone/grass_Height.atex");

	// Three warnings, and all of them of the material whose pictures are missing.
	CHECK(report.Notes.size() == 3);
	for (const char *map : {"colour", "normal", "height"})
		CHECK(Says(report, ImportSeverity::Warning, map, "is not in the input"));
	for (const Note &note : report.Notes)
		CHECK(note.File == "ground/lost.mat");
}

TEST_CASE("each machine is given copies it can use", "[assetc][variants]") {
	const Tree tree;
	tree.Write("wall.bmp", Bitmap(32, 16, 1));
	tree.Write("wall_n.bmp", Bitmap(32, 32, 2));
	tree.Write("odd.bmp", Bitmap(33, 18, 3));
	tree.Write("wall.mat", "color = wall.bmp\nnormal = wall_n.bmp\n");
	tree.Write("sheet.obj", Sheet(16, "usemtl a\n"));

	Settings settings = tree.Cooked("out");
	settings.Profiles = {DeliveryProfile::Desktop, DeliveryProfile::Mobile, DeliveryProfile::Vr};
	settings.MobileTexture = 16;
	settings.MeshLods = true;
	const Report report = Run(settings);
	CHECK(report.Failures == 0);
	const auto files = Files(settings.Output);

	const auto base = LoadTexture(files.at("wall.atex"));
	CHECK(base.Format == TextureFormat::RGBA8);
	const auto desktop = LoadTexture(files.at("@desktop/wall.atex"));
	CHECK(desktop.Format == TextureFormat::BC1_SRGB);
	CHECK(desktop.Width == 32);
	// The whole chain is there, down to one pixel.
	CHECK(desktop.LevelCount() == 6);
	CHECK(LoadTexture(files.at("@desktop/wall_n.atex")).Format == TextureFormat::BC7_UNORM);
	const auto mobile = LoadTexture(files.at("@mobile/wall.atex"));
	CHECK(mobile.Format == TextureFormat::ASTC4X4_SRGB);
	CHECK(mobile.Width == 16);
	CHECK(mobile.Height == 8);
	CHECK(mobile.LevelCount() == 5);
	CHECK(files.at("@vr/wall.atex") == files.at("@desktop/wall.atex"));
	const auto odd = LoadTexture(files.at("@desktop/odd.atex"));
	CHECK(odd.Width == 32);
	CHECK(odd.Height == 16);
	CHECK(files.at("@desktop/wall.atex").size() * 4 < files.at("wall.atex").size());

	// The levels a client would ask for, and lighter ones for a phone. The mesh
	// itself is one for all, because collision reads it.
	const engine::scene::LODAuto automatic;
	const std::string level(
		engine::scene::AutoMeshLodArtifactName(
			engine::core::Name("sheet.amesh"), 1, automatic.Ratios[0], automatic.Strategy
		)
			.Text()
	);
	const size_t whole = LoadMesh(files.at("sheet.amesh")).Indices.size();
	const size_t half = LoadMesh(files.at(level)).Indices.size();
	CHECK(half < whole);
	CHECK(LoadMesh(files.at("@mobile/" + level)).Indices.size() < half);
	CHECK_FALSE(files.contains("@mobile/sheet.amesh"));
	CHECK_FALSE(files.contains("@desktop/" + level));
	for (const assetc::Baked &row : report.Assets)
		if (row.Output.ends_with(level)) CHECK(row.Kind == AssetKind::Mesh);
	// A source's own asset is its last row.
	CHECK(report.Assets.back().Output == "wall_n.atex");
}

TEST_CASE("a run can be stopped between sources", "[assetc][cache]") {
	const Tree tree;
	for (uint32_t index = 0; index < 5; index++)
		tree.Write("t" + std::to_string(index) + ".bmp", Bitmap(8, 8, index));
	Settings settings = tree.Cooked("out");
	size_t asked = 0;
	settings.Progress = [&](size_t done, size_t total, std::string_view) {
		CHECK(total == 5);
		CHECK(done == asked++);
		return done < 2;
	};
	const Report stopped = Run(settings);
	CHECK(stopped.Cancelled);
	CHECK(stopped.Cooked == 2);
	CHECK(Files(settings.Output).size() == 2);

	settings.Progress = nullptr;
	const Report rest = Run(settings);
	CHECK_FALSE(rest.Cancelled);
	CHECK(rest.Reused == 2);
	CHECK(rest.Cooked == 3);
}

TEST_CASE("a cook leaves what each source cost, by stage", "[assetc][work]") {
	using engine::assets::WorkLog;
	using engine::assets::WorkSample;
	using engine::assets::WorkStage;

	Tree tree;
	tree.Write("picture.bmp", Bitmap(128, 128, 3));
	tree.Write("sheet.obj", Sheet(16, "usemtl a\n"));
	tree.Write("broken.png", "not a picture");
	Settings settings = tree.Cooked("out");
	settings.Profiles = {DeliveryProfile::Desktop};
	settings.MeshLods = true;
	settings.Called = [](std::string_view source) { return "my " + std::string(source); };

	// What this process recorded since the last time it was asked.
	uint64_t cursor = WorkLog::Process().Read(0).Next;
	const auto fresh = [&cursor] {
		const engine::assets::WorkPage page = WorkLog::Process().Read(cursor);
		cursor = page.Next;
		CHECK(page.Open.empty());
		std::map<std::string, std::map<WorkStage, WorkSample>> out;
		for (const WorkSample &sample : page.Samples) {
			CHECK(sample.EndNanoseconds >= sample.StartNanoseconds);
			// The cook has no GPU pass, so nothing may claim one.
			CHECK(sample.GpuNanoseconds == 0);
			out[sample.Asset][sample.Stage] = sample;
		}
		return out;
	};

	const Report cold = Run(settings);
	CHECK(cold.Cooked == 3);
	auto cost = fresh();
	REQUIRE(cost.size() == 3);

	auto &picture = cost["my picture.bmp"];
	for (const WorkStage stage :
		 {WorkStage::Cook, WorkStage::Decode, WorkStage::Mips, WorkStage::Encode, WorkStage::Store}) {
		INFO(engine::assets::Describe(stage));
		CHECK(picture.contains(stage));
	}
	CHECK(picture[WorkStage::Encode].CpuNanoseconds > 0);
	// Bytes are counted once, by the cook: the source in, its rows out.
	uint64_t given = 0;
	for (const assetc::Baked &row : cold.Assets)
		if (row.Source == "picture.bmp") given += row.Bytes;
	CHECK(picture[WorkStage::Cook].BytesIn == fs::file_size(tree.Root / "in" / "picture.bmp"));
	CHECK(picture[WorkStage::Cook].BytesOut == given);
	CHECK(picture[WorkStage::Encode].BytesOut == 0);

	auto &sheet = cost["my sheet.obj"];
	CHECK(sheet.contains(WorkStage::Decode));
	CHECK(sheet.contains(WorkStage::Mesh));
	CHECK(sheet.contains(WorkStage::Levels));
	CHECK(sheet[WorkStage::Levels].StartNanoseconds >= sheet[WorkStage::Mesh].StartNanoseconds);
	CHECK(cost["my broken.png"].contains(WorkStage::Decode));

	// A source that is reused leaves one sample and not a cook.
	const Report warm = Run(settings);
	CHECK(warm.Reused == 2);
	cost = fresh();
	CHECK(cost["my picture.bmp"].size() == 1);
	CHECK(cost["my picture.bmp"].contains(WorkStage::Check));
	CHECK(cost["my sheet.obj"].size() == 1);
	CHECK(cost["my broken.png"].contains(WorkStage::Cook));
}

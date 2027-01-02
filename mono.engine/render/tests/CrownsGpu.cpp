// How bright the crown of a tree is beside what rays make of it, near and far, as a
// mesh and as its impostor.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "StageFixture.hpp"
#include "foliage/FoliageDevice.hpp"
#include "foliage/FoliageShapes.hpp"
#include "foliage/GrownSpecies.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "raytrace/GeometryScene.hpp"
#include "raytrace/Truth.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.crowns")

namespace {
	// What stands in a row: a mesh with its root at the origin.
	struct CrownPlant {
		std::string Name;
		assets::MeshData Mesh{};
		float Size = 1.0f;
		// Metres between two of them, and from the eye to the first row.
		float Gap = 8.0f;
		std::vector<float> Distances{};

		// Where it turns from its mesh into its impostor by itself, as `FoliageDevice`
		// works it out for the stage's lens.
		float Switch() const {
			const float pixels = scene::ImpostorPixels(uint32_t(Mesh.Indices.size() / 3), 4.0f);
			const float radius = (Mesh.Maximum - Mesh.Minimum).Magnitude() * 0.5f * Size;
			return std::round(
				scene::ImpostorDistance(radius, pixels, 1028.0f) * std::tan(0.6109f) / std::tan(0.5f)
			);
		}
	};

	// The finest level of a species the engine grows.
	CrownPlant Grown(const char *species, float gap) {
		return {.Name = species, .Mesh = GrownSpecies(species), .Gap = gap};
	}

	// From a crown that no light gets through to grass that takes a seventh of it.
	std::vector<CrownPlant> CrownPlants() {
		std::vector<CrownPlant> plants{{.Name = "shape", .Mesh = FoliageTreeShape(60).Mesh, .Size = 2.0f}};
		plants.push_back(Grown("Beech", 9.0f));
		plants.push_back(Grown("Birch", 6.0f));
		plants.push_back(Grown("Palm", 6.0f));
		for (CrownPlant &tree : plants)
			tree.Distances = {20.0f, 200.0f, tree.Switch(), 1000.0f};
		plants.push_back(Grown("Meadow Grass", 0.5f));
		plants.back().Distances = {2.0f, 8.0f, 30.0f};
		return plants;
	}

	bool Wooden(const assets::MeshData &mesh, size_t vertex) {
		return mesh.Attributes[1][vertex][3] <= 0.95f;
	}

	// Three rows of one plant on a plain wide enough for all three maps of the sun. The
	// same ones as parts and as plants.
	struct CrownStage : Stage {
		static constexpr core::Color3 LEAF{0.1f, 0.3f, 0.05f};

		ecs::Store Store{"crowns"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Fields;
		std::vector<scene::DrawInstance> Ground, Parts;
		SurfaceView Pane;

		CrownStage(uint32_t width, uint32_t height, const CrownPlant &kind, float away)
			: Stage(width, height) {
			scene::RegisterSceneClasses();
			assets::MeshData tree = kind.Mesh;
			const float size = kind.Size;
			// One colour throughout, as a part shows it: wood brings the one that its leaves
			// are tinted with. Then the same again with red wood, which says where wood is.
			const core::Name mesh("crowns.tree");
			for (const bool marked : {false, true}) {
				for (size_t at = 0; at < tree.Vertices.size(); ++at) {
					const bool wood = Wooden(tree, at);
					const core::Color3 paint = marked ? core::Color3{1.0f, 0.0f, 0.0f} : LEAF;
					tree.Attributes[0][at][0] = wood ? paint.R : 1.0f;
					tree.Attributes[0][at][1] = wood ? paint.G : 1.0f;
					tree.Attributes[0][at][2] = wood ? paint.B : 1.0f;
				}
				REQUIRE(Fixture.Render.AddMesh(marked ? core::Name("crowns.marked") : mesh, tree));
			}
			Add({0, 0, 0}, UPWARDS, {6000, 6000}, {0.35f, 0.35f, 0.35f});
			Ground = Rows;

			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			Store.SetParent(Species, Field);
			auto &look = Look();
			look.Meshes[0] = mesh;
			look.AlphaCutoff = 0.0f;
			look.WindStrength = look.WindFlutter = 0.0f;
			std::vector<scene::FoliageInstance> plants;
			FoliageChance chance{5};
			const core::Vector3 centre = (tree.Minimum + tree.Maximum) * 0.5f;
			for (int row = 0; row < 3; ++row)
				for (int column = -3; column <= 3; ++column) {
					core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
					frame.Position = {
						(float(column) + chance(-0.25f, 0.25f)) * kind.Gap,
						0.0f,
						-away - float(row) * kind.Gap * 1.125f
					};
					scene::FoliageInstance plant = scene::MakeFoliageInstance(frame, size);
					plants.push_back(plant);
					scene::DrawInstance part;
					part.Source = 100 + plants.size();
					part.Mesh = mesh;
					part.Texture = core::Name("stage.white");
					part.Tint = LEAF;
					part.Frame = frame;
					part.Frame.Position = frame.Position + frame.VectorToWorldSpace(centre * size);
					part.HalfExtent = (tree.Maximum - tree.Minimum) * (0.5f * size);
					part.SpecularFactor = 0.0f;
					part.LodStrategyMode = scene::LodStrategy::Decimated;
					Parts.push_back(part);
				}
			for (scene::FoliageInstance &plant : plants)
				plant.Tint = 0xFF000000u | uint32_t(LEAF.B * 255.0f) << 16 | uint32_t(LEAF.G * 255.0f) << 8 |
							 uint32_t(LEAF.R * 255.0f);
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Tree"), plants));
			View.Camera.FieldOfViewRadians = 1.0f;
			View.Camera.FarPlane = 5000.0f;
			View.CameraFrame.Position = {0.0f, tree.Maximum.Y * size * 0.4f, 0.0f};
			Use(Raster());
		}

		scene::FoliageSpecies &Look() {
			return *Store.GetMutable<scene::FoliageSpecies>(Species);
		}

		void ShowParts() {
			Rows = Ground;
			Rows.insert(Rows.end(), Parts.begin(), Parts.end());
			View.Foliage = {};
		}

		// As a mesh at any distance, or as an impostor at any.
		void ShowPlants(float translucency, float shade = 0.0f, bool impostors = false) {
			Rows = Ground;
			Look().Meshes[0] = core::Name("crowns.tree");
			Look().Translucency = translucency;
			Look().CrownShade = shade;
			Look().ImpostorDistance = impostors ? 1.0f : -1.0f;
			CollectFoliage(Store, Fields);
			View.Foliage = Fields;
		}

		// The plants as meshes with red wood, in full light.
		HdrImage Marked() {
			ShowPlants(0.5f);
			Look().Meshes[0] = core::Name("crowns.marked");
			CollectFoliage(Store, Fields);
			View.Foliage = Fields;
			return Settled();
		}

		void Light(bool sun, bool sky) {
			View.Lighting.Direct = sun ? core::Color3{2.2f, 2.0f, 1.8f} : core::Color3{0.0f, 0.0f, 0.0f};
			View.Lighting.Ambient = sky ? core::Color3{0.2f, 0.25f, 0.35f} : core::Color3{0.0f, 0.0f, 0.0f};
			View.Lighting.OutdoorAmbient =
				sky ? core::Color3{0.2f, 0.25f, 0.35f} : core::Color3{0.0f, 0.0f, 0.0f};
		}

		// Turns round to a mirror that shows the plants, or back to them.
		void Mirror(bool mirrored) {
			const float height = View.CameraFrame.Position.Y;
			View.CameraFrame = core::CFrame::Angles(0.0f, mirrored ? std::numbers::pi_v<float> : 0.0f, 0.0f);
			View.CameraFrame.Position = {0.0f, height, 0.0f};
			View.Surfaces = {};
			if (!mirrored) return;
			scene::SurfacePane pane;
			pane.Centre = {0.0f, height, 3.0f};
			pane.Normal = {0.0f, 0.0f, -1.0f};
			pane.First = {-3.5f, 0.0f, 0.0f};
			pane.Second = {0.0f, 2.0f, 0.0f};
			const auto eye = scene::ReflectCamera(pane, View.CameraFrame, {});
			REQUIRE(eye.Renders);
			Pane.Frame = eye.Frame;
			Pane.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
			Pane.PaneCentre = pane.Centre;
			Pane.PaneNormal = pane.Normal;
			Pane.PaneFirst = pane.First;
			Pane.PaneSecond = pane.Second;
			Pane.Width = 1024;
			Pane.Height = 576;
			View.Surfaces = {&Pane, 1};
			scene::DrawInstance glass;
			glass.Source = 90;
			glass.Frame.Position = {0.0f, height, 3.05f};
			glass.HalfExtent = {3.5f, 2.0f, 0.05f};
			glass.Surface = 0;
			Rows.push_back(glass);
		}

		// The material plane's four channels, 0 to 255, of the frame `Raster` draws.
		std::vector<std::array<uint8_t, 4>> Materials() {
			Use(Raster() + ExportNode("material-export", "material"));
			(void)Settled();
			const uint64_t token =
				QueueResourceImage(Fixture.Render, View.Pipeline, core::Name("material-export"), View.Slot);
			REQUIRE(token != 0);
			Draw();
			for (int tries = 0; tries < 10000; ++tries) {
				const auto captured = TakeResourceImage(Fixture.Render, token);
				if (!captured) {
					SDL_Delay(1);
					continue;
				}
				REQUIRE(captured->Status == ResourceImageStatus::Ok);
				REQUIRE(captured->Format == ResourceImageFormat::RGBA8_UNorm);
				std::vector<std::array<uint8_t, 4>> out(size_t(captured->Width) * captured->Height);
				for (uint32_t y = 0; y < captured->Height; ++y)
					std::memcpy(
						&out[size_t(y) * captured->Width],
						&captured->Pixels[size_t(y) * captured->RowStride],
						size_t(captured->Width) * 4
					);
				return out;
			}
			FAIL("no capture of the material plane");
			return {};
		}

		// Which pixels the lighting takes for a leaf that lets light through or is
		// shaded by its own plant. The normal plane's alpha says it, in its top two bits.
		std::vector<bool> LeafPixels() {
			Use(Raster() + ExportNode("normal-export", "normal"));
			(void)Settled();
			const CapturedImage normals = CaptureResource(
				Fixture.Render,
				core::Name("normal"),
				View.Slot,
				Target.Width,
				Target.Height,
				ImageFormat::Rgba8Unorm
			);
			std::vector<bool> leaves;
			leaves.reserve(size_t(normals.Width) * normals.Height);
			for (uint32_t y = 0; y < normals.Height; ++y)
				for (uint32_t x = 0; x < normals.Width; ++x) {
					const std::byte alpha = normals.Bytes[y * normals.RowStrideBytes + x * 4 + 3];
					leaves.push_back(std::to_integer<uint32_t>(alpha) >> 6 == 2);
				}
			return leaves;
		}
		size_t LeavesMarked() {
			return size_t(std::ranges::count(LeafPixels(), true));
		}

		// The sun those pixels do not get because of their own plant, in whole pixels' worth.
		double SunKept() {
			const std::vector<bool> leaves = LeafPixels();
			const std::vector<std::array<uint8_t, 4>> materials = Materials();
			REQUIRE(materials.size() == leaves.size());
			// `SURFACE_SUN_WHOLE` of surface-planes.glsl.
			constexpr double WHOLE = 127.0;
			double kept = 0.0;
			for (size_t pixel = 0; pixel < leaves.size(); ++pixel)
				if (leaves[pixel]) kept += std::max(1.0 - double(materials[pixel][3]) / WHOLE, 0.0);
			return kept;
		}

		HdrImage Settled() {
			for (int frame = 0; frame < 900; ++frame) {
				Draw();
				const auto &library = RendererAccess::State(Fixture.Render)->Impostors;
				if (frame > 8 && (library == nullptr || library->WorkSignature() == 0)) break;
				SDL_Delay(1);
			}
			return Capture("image-export");
		}
	};

	bool Leafy(const glm::vec3 &light) {
		return light.g > 0.004f && light.g > 1.5f * std::max(light.r, light.b);
	}

	// Whether a `Marked` picture shows wood there, `round` pixels each way too.
	bool Woody(const HdrImage &marked, uint32_t x, uint32_t y, uint32_t round) {
		for (uint32_t down = y - round; down != y + round + 1; ++down)
			for (uint32_t across = x - round; across != x + round + 1; ++across) {
				if (across >= marked.Width || down >= marked.Height) return false;
				const glm::vec3 light = marked.At(across, down);
				if (light.r <= 0.004f || light.r <= 1.5f * std::max(light.g, light.b)) return false;
			}
		return true;
	}

	// The brightness of the pixels that `mask` shows as leaves: the middle, and what a
	// tenth of them are under and over.
	struct CrownLight {
		float Middle = 0.0f, Dark = 0.0f, Bright = 0.0f;
		size_t Pixels = 0;
	};
	// @param marked Takes wood out, or where `wood` is set everything else.
	CrownLight CrownLightOf(
		const HdrImage &image, const HdrImage &mask, const HdrImage *marked = nullptr, bool wood = false
	) {
		std::vector<float> seen;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				if (wood ? Woody(*marked, x, y, 1)
						 : Leafy(mask.At(x, y)) && (marked == nullptr || !Woody(*marked, x, y, 0)))
					seen.push_back(image.At(x, y).g);
		if (seen.empty()) return {};
		std::ranges::sort(seen);
		double sum = 0.0;
		for (const float light : seen)
			sum += double(light);
		return {
			float(sum / double(seen.size())), seen[seen.size() / 10], seen[seen.size() * 9 / 10], seen.size()
		};
	}

	// The ways the same trees are drawn. The first two after the rays also say which
	// pixels are leaves, for the others of their form.
	struct Drawn {
		const char *Name;
		float Shade;
		bool Impostor;
		float Through = 0.5f;
	};
	constexpr std::array KINDS{
		Drawn{"rays", 0.0f, false},
		Drawn{"mesh", 0.0f, false},
		Drawn{"impostor", 0.0f, true},
		Drawn{"shaded-mesh", 1.0f, false},
		Drawn{"shaded-impostor", 1.0f, true},
	};
}

TEST_CASE("a crown is measured by its leaves, holes and backs left out", "[render][crowns]") {
	// Leaves of a hundredth of a square metre, evenly in a ball three times as wide as high.
	const glm::vec3 centre(1.0f, 6.0f, -2.0f), half(3.0f, 1.0f, 3.0f);
	constexpr int LEAVES = 20000;
	FoliageChance chance{9};
	GeometryMesh leaves;
	while (leaves.Indices.size() < LEAVES * 3) {
		const glm::vec3 at(chance(-1.0f, 1.0f), chance(-1.0f, 1.0f), chance(-1.0f, 1.0f));
		if (glm::dot(at, at) > 1.0f) continue;
		const auto way = [&] {
			const core::Vector3 out = chance.Direction();
			return glm::vec3(out.X, out.Y, out.Z);
		};
		const glm::vec3 side = way(), up = glm::normalize(glm::cross(side, way()));
		const glm::vec3 from = centre + at * half;
		for (const glm::vec3 corner : {glm::vec3(0.0f), side * 0.1f, up * 0.2f}) {
			leaves.Indices.push_back(uint32_t(leaves.Positions.size()));
			leaves.Positions.push_back(from + corner);
		}
	}
	const FoliageCrown crown = FoliageCrownOf(leaves, {});
	for (int axis = 0; axis < 3; ++axis) {
		CHECK(std::abs(crown.Centre[axis] - centre[axis]) < 0.05f);
		CHECK(std::abs(crown.Half[axis] / half[axis] - 1.0f) < 0.05f);
	}
	const float room = 4.18879f * half.x * half.y * half.z;
	CHECK(std::abs(crown.Density / (0.5f * LEAVES * 0.01f / room) - 1.0f) < 0.1f);

	// Three quarters of each leaf cut out of its texture.
	const FoliageCrown cut = FoliageCrownOf(leaves, std::array{0.25f});
	CHECK(std::abs(cut.Density / crown.Density - 0.25f) < 1e-3f);
	CHECK(glm::distance(cut.Half, crown.Half) < 1e-3f);

	// Each leaf again from behind, once by the same corners and once by its own.
	GeometryMesh backed = leaves;
	for (size_t corner = 0; corner < LEAVES * 3; corner += 3) {
		const auto own = uint32_t(backed.Positions.size());
		for (const size_t each : {corner, corner + 2, corner + 1})
			if (corner % 2 == 0)
				backed.Indices.push_back(leaves.Indices[each]);
			else
				backed.Positions.push_back(leaves.Positions[each]);
		if (corner % 2 != 0) backed.Indices.insert(backed.Indices.end(), {own, own + 1, own + 2});
	}
	CHECK(std::abs(FoliageCrownOf(backed, {}).Density / crown.Density - 1.0f) < 1e-3f);
	CHECK(FoliageCrownOf(GeometryMesh{}, {}).Density == 0.0f);
}

TEST_CASE("a crown shades itself where its species says so", "[render][crowns][gpu]") {
	const CrownPlant plant{.Name = "shape", .Mesh = FoliageTreeShape(60).Mesh, .Size = 2.0f};
	CrownStage stage(480, 270, plant, 20.0f);
	stage.View.Lighting.Direction = core::Vector3{0.75f, -0.6f, -0.2f}.Unit();
	stage.Light(true, true);

	// What the lighting reads of a plant that does not is what it read before there was
	// such a thing: a reflection of a half, and the openness of its vertices.
	const HdrImage marked = stage.Marked();
	stage.ShowPlants(0.5f);
	const auto plain = stage.Materials();
	size_t leaves = 0, darker = 0, shaded = 0;
	// A half falls between two steps, and either will do.
	const auto half = [](uint8_t channel) { return channel == 127 || channel == 128; };
	for (const auto &texel : plain) {
		// Light passes through a leaf, half of it here, and the ground is no leaf.
		if (!half(texel[1])) continue;
		++leaves;
		CHECK_FALSE(!half(texel[3]));
	}
	CHECK(leaves > 2000);
	stage.ShowPlants(0.5f, 1.0f);
	const auto told = stage.Materials();
	size_t wood = 0;
	for (size_t at = 0; at < plain.size(); ++at) {
		// Leaves shade leaves, and wood stays as it was.
		if (Woody(marked, uint32_t(at % marked.Width), uint32_t(at / marked.Width), 0)) {
			++wood;
			CHECK_FALSE(told[at] != plain[at]);
		}
		if (!half(plain[at][1]) || !half(told[at][1])) continue;
		// Half the share of the sun that is left, and never more of the sky.
		CHECK_FALSE((told[at][3] > 128 || told[at][2] > plain[at][2]));
		shaded += told[at][3] < 100;
		darker += told[at][2] < plain[at][2];
	}
	CHECK(wood > 200);
	CHECK(shaded > leaves / 4);
	CHECK(darker > leaves / 4);

	stage.Use(Raster());
	std::array<std::array<float, 2>, 3> light{};
	const std::array shades{0.0f, 0.5f, 1.0f};
	std::array<HdrImage, 2> masks;
	for (size_t shade = 0; shade < shades.size(); ++shade)
		for (const bool impostor : {false, true}) {
			stage.ShowPlants(0.5f, shades[shade], impostor);
			const HdrImage seen = stage.Settled();
			if (shade == 0) masks[impostor] = seen;
			light[shade][impostor] = CrownLightOf(seen, masks[impostor]).Middle;
			INFO(
				"shade " << shades[shade] << (impostor ? ", impostor " : ", mesh ") << light[shade][impostor]
			);
			CHECK(light[shade][impostor] > 0.0f);
			if (shade > 0) CHECK(light[shade][impostor] < 0.9f * light[shade - 1][impostor]);
		}
	INFO(
		"plain " << light[0][0] << " and " << light[0][1] << ", shaded " << light[2][0] << " and "
				 << light[2][1]
	);

	// A mirror shows them as dark.
	std::array<float, 2> mirrored{};
	HdrImage mask;
	for (const bool shade : {false, true}) {
		stage.ShowPlants(0.5f, shade ? 1.0f : 0.0f);
		stage.Mirror(true);
		const HdrImage seen = stage.Settled();
		seen.Save(shade ? "mirror-shaded" : "mirror-plain");
		if (!shade) mask = seen;
		mirrored[shade] = CrownLightOf(seen, mask).Middle;
	}
	INFO("mirrored plain " << mirrored[0] << ", shaded " << mirrored[1]);
	CHECK(mirrored[0] > 0.0f);
	CHECK(std::abs(mirrored[1] / mirrored[0] - light[2][0] / light[0][0]) < 0.12f);

	// Side by side they are only alike from afar, where one takes over from the other: an impostor lies on
	// a plane, so near by it misses the shadows its leaves throw on each other. See `CROWN_AVERAGED`.
	CrownStage woods(960, 540, Grown("Beech", 9.0f), 200.0f);
	woods.View.Lighting.Direction = stage.View.Lighting.Direction;
	woods.Light(true, true);
	std::array<float, 2> far{};
	for (const bool impostor : {false, true}) {
		woods.ShowPlants(0.5f, 0.0f, impostor);
		const HdrImage bare = woods.Settled();
		woods.ShowPlants(0.5f, 1.0f, impostor);
		far[impostor] = CrownLightOf(woods.Settled(), bare).Middle;
	}
	INFO("far off, mesh " << far[0] << " and impostor " << far[1]);
	CHECK(std::abs(far[1] / far[0] - 1.0f) < 0.15f);
}

// The mark says that a pixel carries a share of the sun or lets some through. By itself it adds
// no shine: only what lets light through is lit as a leaf is.
TEST_CASE("only what is shaded or lets light through is marked as a leaf", "[render][crowns][gpu]") {
	// Of an impostor that neither lets light through nor shades itself, how many pixels are marked
	// and how much sun they go without: of a tree, and of one whose normals all agree.
	std::array<size_t, 2> marked{};
	std::array<double, 2> kept{};
	for (const bool agreeing : {false, true}) {
		CrownPlant plant{.Name = "shape", .Mesh = FoliageTreeShape(60).Mesh, .Size = 2.0f};
		if (agreeing)
			for (assets::MeshVertex &vertex : plant.Mesh.Vertices)
				vertex.Normal[0] = vertex.Normal[2] = 0.0f, vertex.Normal[1] = 1.0f;
		CrownStage stage(960, 540, plant, 20.0f);
		stage.Light(true, true);
		for (const bool impostor : {false, true}) {
			INFO((impostor ? "impostor" : "mesh") << (agreeing ? ", all facing up" : ""));
			if (!agreeing) {
				stage.ShowPlants(0.5f, 0.0f, impostor);
				CHECK(stage.LeavesMarked() > 8000);
				stage.ShowPlants(0.0f, 1.0f, impostor);
				CHECK(stage.LeavesMarked() > 8000);
			}
			stage.ShowPlants(0.0f, 0.0f, impostor);
			const size_t count = stage.LeavesMarked();
			// Between corners that are not shaded nothing is, down to the last bit.
			if (impostor)
				marked[agreeing] = count, kept[agreeing] = stage.SunKept();
			else
				CHECK(count == 0);
		}
	}
	INFO("marked " << marked[0] << ", where all normals agree " << marked[1]);
	INFO("sun kept off " << kept[0] << " pixels, where all normals agree " << kept[1]);
	// What a far pixel holds faces many ways and catches less sun than one face would, so an
	// impostor has a share to carry. Where all of it faces one way only the rounding of its
	// picture is left. That marks many pixels where the atlas is packed, each by very little, so
	// it is the light that is compared and not the count.
	CHECK(marked[0] > 8000);
	CHECK(kept[1] * 2.0 < kept[0]);
}

// Where rays light a plant too, its own shade must not count twice: it takes less from a
// traced frame than from a raster one, and brings it closer to what rays alone make of it.
TEST_CASE("a crown that shades itself beside its rays in traced frames", "[.][render][crowntraced][gpu]") {
	const CrownPlant plant{.Name = "shape", .Mesh = FoliageTreeShape(60).Mesh, .Size = 2.0f};
	for (const auto &[away, name, sun] :
		 {std::tuple{20.0f, "side", core::Vector3{0.75f, -0.6f, -0.2f}},
		  {200.0f, "behind", core::Vector3{0.2f, -0.5f, -0.8f}}})
		DYNAMIC_SECTION("at " << away) {
			CrownStage stage(640, 360, plant, away);
			stage.Light(true, true);
			stage.View.Lighting.Direction = sun.Unit();
			// The same plants for the reference, which meets them leaf by leaf: a part's leaves
			// would let no light through.
			stage.ShowPlants(0.5f);
			(void)stage.Settled();
			// Only a middle over the crown is asked for, and a path through one is dear.
			stage.Target.Width /= 2, stage.Target.Height /= 2;
			const HdrImage truth = TracedTruth(stage, 8, 4);
			stage.Target.Width *= 2, stage.Target.Height *= 2;
			const CrownLight real = CrownLightOf(truth, truth);
			const std::string place = "traced-" + std::to_string(int(away)) + "-" + name;
			truth.Save(place + "-rays");
			std::printf(
				"%s rays %.4f (%.3f to %.3f)",
				place.c_str(),
				double(real.Middle),
				double(real.Dark),
				double(real.Bright)
			);
			// What a plant's own shade leaves of its light in the raster frame.
			float rasterLeft = 0.0f;
			// Quality lights a crown as Performance does, to the second digit.
			for (const char *const frame : {"Raster", "RayTracedPerformance", "PathTraced"}) {
				const bool raster = frame == std::string_view("Raster");
				const std::string document =
					raster ? Raster() : Preset(frame, "set \"scale\" \"1\" \"upscale\"\n");
				HdrImage mask;
				std::array<float, 2> beside{};
				for (const float shade : {0.0f, 1.0f}) {
					// A history of its own for each.
					++stage.View.Slot;
					stage.Use(document);
					stage.ShowPlants(0.5f, shade);
					for (int settle = 0; settle < (raster ? 9 : 32); ++settle)
						stage.Draw();
					const HdrImage seen = stage.Capture("image-export");
					if (shade == 0.0f) mask = seen;
					const CrownLight light = CrownLightOf(seen, mask);
					beside[shade > 0.0f] = light.Middle / real.Middle;
					const std::string kind = std::string(frame) + (shade > 0.0f ? " shaded" : "");
					seen.Save(place + "-" + kind);
					std::printf(
						", %s %.2f (%.3f to %.3f)",
						kind.c_str(),
						double(light.Middle / real.Middle),
						double(light.Dark),
						double(light.Bright)
					);
				}
				INFO(place << " " << frame << " " << beside[0] << ", shaded " << beside[1]);
				const float left = beside[1] / beside[0];
				if (raster) {
					rasterLeft = left;
					CHECK(left < 0.7f);
					continue;
				}
				CHECK(left < 0.95f);
				CHECK(left > 1.1f * rasterLeft);
				CHECK(std::abs(beside[1] - 1.0f) < std::abs(beside[0] - 1.0f));
				// 1.30 and 1.34 near by, where too much of the sky gets into a crown, and 0.94
				// and 0.99 far off with the sun behind the eye. A path has 1.33 there with a
				// filter that keeps every bright speck, so it is the crown and not the filter.
				CHECK(beside[1] < 1.36f);
				CHECK(beside[1] > 0.79f);
			}
			std::printf("\n");
		}
}

// Checks nothing: a table and pictures for a person, of every plant at every distance. It
// takes minutes, so the GPU tests leave it out.
TEST_CASE("what a crown is missing beside its rays", "[.][crownreport]") {
	struct Lit {
		const char *Name;
		bool Sun, Sky;
	};
	// Across the view, towards the eye and from behind it.
	const std::array suns{
		core::Vector3{0.75f, -0.6f, -0.2f},
		core::Vector3{0.2f, -0.5f, 0.8f},
		core::Vector3{0.2f, -0.5f, -0.8f}
	};
	const std::array names{"side", "against", "behind"};
	const std::vector<CrownPlant> plants = CrownPlants();
	// How dense each is: light lost on the way through the middle, across and down.
	for (const CrownPlant &plant : plants) {
		GeometryMesh mesh;
		for (const auto &vertex : plant.Mesh.Vertices)
			mesh.Positions.emplace_back(vertex.Position[0], vertex.Position[1], vertex.Position[2]);
		mesh.Indices = plant.Mesh.Indices;
		const FoliageCrown crown = FoliageCrownOf(mesh, {});
		std::printf(
			"%s: %zu triangles, %.2f m high, half axes %.2f %.2f %.2f, lost across %.2f, down %.2f, an "
			"impostor from %.0f m\n",
			plant.Name.c_str(),
			plant.Mesh.Indices.size() / 3,
			double(plant.Mesh.Maximum.Y * plant.Size),
			double(crown.Half.x),
			double(crown.Half.y),
			double(crown.Half.z),
			1.0 - std::exp(-2.0 * double(crown.Density * crown.Half.x)),
			1.0 - std::exp(-2.0 * double(crown.Density * crown.Half.y)),
			double(plant.Switch())
		);
	}
	for (const CrownPlant &plant : plants)
		for (const float away : plant.Distances)
			DYNAMIC_SECTION(plant.Name << " at " << away) {
				CrownStage stage(960, 540, plant, away);
				// A longer lens far off would choose another level, so far crowns stay small.
				for (size_t sun = 0; sun < suns.size(); ++sun) {
					stage.View.Lighting.Direction = suns[sun].Unit();
					const std::string place =
						plant.Name.substr(0, 5) + "-" + std::to_string(int(away)) + "-" + names[sun];
					stage.Light(true, true);
					const HdrImage marked = stage.Marked();
					// The rays' own, and for all others the plain mesh's or impostor's.
					std::array<HdrImage, KINDS.size()> masks;
					for (const Lit &lit :
						 {Lit{"both", true, true}, Lit{"sun", true, false}, Lit{"sky", false, true}}) {
						if (sun > 0 && !lit.Sun) continue;
						stage.Light(lit.Sun, lit.Sky);
						std::array<HdrImage, KINDS.size()> seen;
						stage.ShowParts();
						(void)stage.Settled();
						seen[0] = TracedTruth(stage, 256, 4);
						for (size_t kind = 1; kind < KINDS.size(); ++kind) {
							stage.ShowPlants(KINDS[kind].Through, KINDS[kind].Shade, KINDS[kind].Impostor);
							seen[kind] = stage.Settled();
						}
						if (lit.Sun && lit.Sky) {
							masks[0] = seen[0];
							for (size_t kind = 1; kind < KINDS.size(); ++kind)
								masks[kind] = seen[KINDS[kind].Impostor ? 2 : 1];
						}
						// A plant whose impostor is too unlike it stays a mesh.
						const bool impostors = seen[2].Pixels != seen[1].Pixels;
						for (size_t kind = 0; kind < seen.size(); ++kind)
							seen[kind].Save(place + "-" + lit.Name + "-" + KINDS[kind].Name);
						for (const bool wood : {false, true}) {
							std::array<CrownLight, KINDS.size()> light{};
							for (size_t kind = 0; kind < seen.size(); ++kind)
								light[kind] = CrownLightOf(seen[kind], masks[kind], &marked, wood);
							// Trunks far off are thinner than a pixel.
							if (wood && light[0].Pixels < 300) continue;
							std::printf(
								"%-19s %-5s rays %.4f (%.3f to %.3f)",
								(place + (wood ? "-wood" : "")).c_str(),
								lit.Name,
								double(light[0].Middle),
								double(light[0].Dark),
								double(light[0].Bright)
							);
							for (size_t kind = 1; kind < KINDS.size(); ++kind)
								if (KINDS[kind].Impostor && !impostors)
									std::printf(", %s none", KINDS[kind].Name);
								else
									std::printf(
										", %s %.2f (%.3f to %.3f)",
										KINDS[kind].Name,
										double(light[kind].Middle / light[0].Middle),
										double(light[kind].Dark),
										double(light[kind].Bright)
									);
							std::printf("\n");
						}
					}
				}
			}
}

// Plants whose impostor may not be shown and still casts their shade, where the sun's
// maps are coarse: when an atlas is kept for that, and when it is not.

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "raytrace/RayScene.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.impostorshade")

namespace {
	// A board no thicker than paper, which casts a line or a wall.
	FoliageShape PaperShape() {
		FoliageShape shape;
		shape.Box({-3.0f, 0.0f, -0.006f}, {3.0f, 9.0f, 0.006f}, {0.8f, 0.2f, 0.1f});
		return shape.Finish();
	}

	// Level slats, closed from above and open from the side.
	FoliageShape SlatsShape() {
		FoliageShape shape;
		for (int slat = 0; slat < 9; ++slat) {
			const float at = float(slat) * 0.75f;
			shape.Box({-3.0f, 3.0f + at, -1.5f}, {3.0f, 3.06f + at, 1.5f}, {0.2f, 0.5f, 0.15f});
		}
		return shape.Finish();
	}

	// An open wood of one species between 150 and 400 metres away, on ground so wide
	// that the sun has its middle map.
	struct ShadeStage : Stage {
		// Few, so that not many crates fill them.
		static constexpr size_t PLACES = 16;

		ecs::Store Store{"impostor-shade"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Fields;
		std::vector<core::Name> Tree;

		ShadeStage() : Stage(640, 360) {
			scene::RegisterSceneClasses();
			for (size_t level = 0; level < 4; ++level) {
				Tree.emplace_back("impostor-shade.tree" + std::to_string(level));
				REQUIRE(Fixture.Render.AddMesh(Tree.back(), FoliageOpenShape(level).Mesh));
			}
			// Solid ground: the sun's maps keep the far faces of parts, so a panel would not
			// be in them, and gaps between leaves would light the ground round them.
			scene::DrawInstance ground;
			ground.Source = Rows.size() + 1;
			ground.Texture = core::Name("stage.white");
			ground.Frame.Position = {0.0f, -0.5f, 0.0f};
			ground.HalfExtent = {3000.0f, 0.5f, 3000.0f};
			ground.Tint = {0.5f, 0.5f, 0.5f};
			ground.SpecularFactor = 0.0f;
			Rows.push_back(ground);
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			Store.SetParent(Species, Field);
			Look().AlphaCutoff = Look().WindStrength = Look().WindFlutter = 0.0f;
			// All of the wood is past its last mesh.
			Look().LodDistances = {20.0f, 50.0f, 110.0f};
			Look().ImpostorDistance = 120.0f;
			std::vector<scene::FoliageInstance> plants;
			FoliageChance chance{7};
			for (float z = -400.0f; z < -150.0f; z += 22.0f)
				for (float x = -150.0f; x < 151.0f; x += 22.0f) {
					core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
					frame.Position = {x + chance(-5.0f, 5.0f), 0.0f, z + chance(-5.0f, 5.0f)};
					plants.push_back(scene::MakeFoliageInstance(frame, chance(0.8f, 1.2f)));
				}
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Tree"), plants));
			View.CameraFrame = core::CFrame::LookAt({0.0f, 140.0f, 0.0f}, {0.0f, 0.0f, -270.0f});
			View.Camera.FieldOfViewRadians = 0.7f;
			View.Camera.FarPlane = 4000.0f;
			View.Lighting.Direct = {1.6f, 1.6f, 1.6f};
			View.Lighting.Ambient = {0.3f, 0.3f, 0.3f};
			View.Lighting.Direction = core::Vector3{0.6f, -0.6f, 0.3f}.Unit();
			Use(Raster());
			Grow(Tree);
		}

		scene::FoliageSpecies &Look() {
			return *Store.GetMutable<scene::FoliageSpecies>(Species);
		}
		// Stands other meshes where the plants are.
		void Grow(const std::vector<core::Name> &levels) {
			Look().Meshes = {};
			std::ranges::copy(levels, Look().Meshes.begin());
			Show();
		}
		// After a change of `Look`.
		void Show() {
			CollectFoliage(Store, Fields);
			View.Foliage = Fields;
		}
		void Draws(int frames) {
			for (int frame = 0; frame < frames; ++frame)
				REQUIRE(Draw().Submitted);
		}
		// Stands as many crates as there are places before the wood, each a mesh of its own.
		void AddCrates() {
			FoliageShape crate = FoliageCrateShape();
			for (size_t mesh = 0; mesh < PLACES; ++mesh) {
				// Equal meshes would share one atlas.
				crate.Mesh.Vertices.front().TexCoord[0] += 0.01f;
				const core::Name name("impostor-shade.crate" + std::to_string(mesh));
				REQUIRE(Fixture.Render.AddMesh(name, crate.Mesh));
				scene::DrawInstance row;
				row.Source = 100 + mesh;
				row.Mesh = name;
				row.Texture = core::Name("stage.white");
				row.Frame.Position = {
					float(mesh % 8) * 12.0f - 42.0f, 4.0f, -150.0f + float(mesh / 8) * 16.0f
				};
				row.HalfExtent = {4.0f, 4.0f, 4.0f};
				row.LodImpostorDistance = 1.0f;
				Rows.push_back(row);
			}
			// The library is there from the first frame on.
			Draws(1);
			Library().Limit(PLACES);
			for (int frame = 0; frame < 6000 && Library().Ready() < PLACES; ++frame) {
				Draws(1);
				SDL_Delay(1);
			}
			CHECK(Library().Ready() == PLACES);
		}
		// Until every impostor in view is made or refused.
		void Settle() {
			Draws(3);
			for (int frame = 0; frame < 6000 && Library().WorkSignature() != 0; ++frame) {
				Draws(1);
				SDL_Delay(1);
			}
			REQUIRE(Library().WorkSignature() == 0);
			Draws(3);
		}
		ImpostorLibrary &Library() {
			return *RendererAccess::State(Fixture.Render)->Impostors;
		}
		const FoliageCounts &Counts() {
			return RendererAccess::State(Fixture.Render)->Foliage->Counts();
		}
	};

	// How much darker the shade of a picture makes it, in blocks of 8 pixels, which are
	// about as fine as the middle map.
	std::vector<double> Darkening(const HdrImage &shaded, const HdrImage &bare) {
		constexpr uint32_t BLOCK = 8;
		const uint32_t across = shaded.Width / BLOCK, down = shaded.Height / BLOCK;
		std::vector<double> blocks(size_t(across) * down);
		for (uint32_t y = 0; y < down * BLOCK; ++y)
			for (uint32_t x = 0; x < across * BLOCK; ++x)
				blocks[size_t(y / BLOCK) * across + x / BLOCK] +=
					double(bare.At(x, y).y - shaded.At(x, y).y) / (BLOCK * BLOCK);
		return blocks;
	}

	double ApartOf(const std::vector<double> &one, const std::vector<double> &other) {
		double sum = 0.0;
		for (size_t block = 0; block < one.size(); ++block)
			sum += (one[block] - other[block]) * (one[block] - other[block]);
		return std::sqrt(sum / double(one.size()));
	}
}

TEST_CASE(
	"a refused tree casts its impostor where the sun's maps are coarse", "[render][impostor][shadow][gpu]"
) {
	ShadeStage stage;
	const auto picture = [&](float distance, bool casts, const char *name) {
		stage.Look().ImpostorDistance = distance;
		stage.Look().CastShadow = casts;
		stage.Show();
		stage.Draws(3);
		const HdrImage image = stage.Capture("image-export");
		image.Save(name);
		return image;
	};
	stage.Settle();
	REQUIRE(stage.Library().Refused() == 1);
	CHECK(stage.Library().Ready() == 0);
	CHECK(stage.Library().Held() == 1);
	CHECK(stage.Counts().Impostors == 0);
	CHECK(stage.Counts().ImpostorShades == 1);

	// The camera never sees it.
	const HdrImage bare = picture(120.0f, false, "refused-shade-none");
	CHECK(DisplayError(bare, picture(-1.0f, false, "refused-shade-none-off")) == 0.0f);
	// Its shade is about as far from that of the finest mesh as the coarsest mesh's is.
	const HdrImage shade = picture(120.0f, true, "refused-shade");
	CHECK(stage.Counts().ImpostorShades == 1);
	const HdrImage mesh = picture(-1.0f, true, "refused-shade-mesh");
	CHECK(stage.Counts().ImpostorShades == 0);
	stage.Grow({stage.Tree.front()});
	const HdrImage finest = picture(-1.0f, true, "refused-shade-finest");
	const std::vector<double> truth = Darkening(finest, picture(-1.0f, false, "refused-shade-finest-none"));
	stage.Grow(stage.Tree);
	const double all = ApartOf(truth, std::vector<double>(truth.size()));
	const double ours = ApartOf(Darkening(shade, bare), truth);
	const double meshes = ApartOf(Darkening(mesh, bare), truth);
	INFO("from the finest mesh's " << ours << ", the coarsest mesh's " << meshes << ", all of it " << all);
	CHECK(all > 0.01);
	// It is 1.07 times as far off. Half a crown aside it would be 1.87 times, with its gaps
	// closed 2.6, too thin 3.1, as a full ball 4.8, and 3.9 with no shade at all.
	CHECK(ours < meshes * 1.4);
	CHECK(ours < 0.6 * all);

	// The property that switches impostors off takes this one's memory too, and so does
	// a species that casts nothing. It comes back when its shade does.
	stage.Draws(260);
	CHECK(stage.Library().Held() == 0);
	(void)picture(120.0f, false, "refused-shade-none-again");
	stage.Settle();
	CHECK(stage.Library().Held() == 0);
	(void)picture(120.0f, true, "refused-shade-again");
	stage.Settle();
	CHECK(stage.Library().Held() == 1);
	CHECK(stage.Counts().ImpostorShades == 1);
	stage.Look().CastShadow = false;
	stage.Show();
	stage.Draws(260);
	CHECK(stage.Library().Held() == 0);

	// What shades another place from one side to the next is refused for that as well.
	stage.Look().CastShadow = true;
	size_t refused = stage.Library().Refused();
	for (const auto &[name, shape] :
		 {std::pair{"impostor-shade.paper", PaperShape()}, {"impostor-shade.slats", SlatsShape()}}) {
		REQUIRE(stage.Fixture.Render.AddMesh(core::Name(name), shape.Mesh));
		stage.Grow({core::Name(name)});
		stage.Settle();
		INFO(name);
		CHECK(stage.Library().Refused() == ++refused);
		CHECK(stage.Library().Held() == 0);
		CHECK(stage.Counts().ImpostorShades == 0);
	}
}

TEST_CASE("shade alone leaves its memory to what is shown", "[render][impostor][shadow][gpu]") {
	ShadeStage stage;
	stage.Settle();
	REQUIRE(stage.Counts().ImpostorShades == 1);
	const std::vector<scene::DrawInstance> ground = stage.Rows;
	stage.AddCrates();
	stage.Draws(60);
	CHECK(stage.Library().Held() == ShadeStage::PLACES);
	CHECK(stage.Counts().ImpostorShades == 0);
	// And it does not ask again while there is no room.
	CHECK(stage.Library().WorkSignature() == 0);

	// Once the crates are gone their places are free.
	stage.Rows = ground;
	stage.Settle();
	CHECK(stage.Counts().ImpostorShades == 1);
	CHECK(stage.Library().Held() == ShadeStage::PLACES);
}

TEST_CASE("a wood takes a place from what saves far less", "[render][impostor][gpu]") {
	ShadeStage stage;
	stage.Look().ImpostorDistance = -1.0f;
	stage.Show();
	stage.AddCrates();

	// A crate saves a few triangles and the wood many thousands.
	std::vector<core::Name> leafy;
	for (size_t level = 0; level < 3; ++level) {
		leafy.emplace_back("impostor-shade.leafy" + std::to_string(level));
		REQUIRE(stage.Fixture.Render.AddMesh(leafy.back(), FoliageTreeShape(48, 1 << level).Mesh));
	}
	stage.Look().ImpostorDistance = 120.0f;
	stage.Grow(leafy);
	stage.Settle();
	CHECK(stage.Counts().Impostors == 1);
	CHECK(stage.Library().Held() == ShadeStage::PLACES);
	// The crate that gave its place up stays a mesh, and does not take it back.
	stage.Draws(60);
	CHECK(stage.Counts().Impostors == 1);
	CHECK(stage.Library().Ready() == ShadeStage::PLACES);
	CHECK(stage.Library().WorkSignature() == 0);
}

TEST_CASE("rays never meet the impostor that shades for a plant", "[render][impostor][raytrace][gpu][.]") {
	ShadeStage stage;
	stage.Look().ImpostorDistance = -1.0f;
	stage.Show();
	stage.Use(Preset("Ray Traced Performance", "set \"scale\" \"1\" \"upscale\"\n"));
	const auto settled = [&](const char *name) {
		stage.Draws(80);
		const HdrImage image = stage.Capture("image-export");
		image.Save(name);
		return image;
	};
	const HdrImage mesh = settled("traced-shade-mesh");
	stage.Look().CastShadow = false;
	stage.Show();
	const HdrImage bare = settled("traced-shade-none");

	// An edit of the species is news to the scene of rays, and its atlas is not.
	stage.Look().CastShadow = true;
	stage.Look().ImpostorDistance = 120.0f;
	stage.Show();
	stage.Draws(4);
	REQUIRE(stage.Counts().ImpostorShades == 0);
	const RayScene &rays =
		RaySceneFor(*RendererAccess::State(stage.Fixture.Render), stage.View, RayUse::Light);
	const RayScene::Tally before = rays.Done;
	const size_t triangles = rays.Geometry.TriangleCount();
	stage.Settle();
	REQUIRE(stage.Counts().ImpostorShades == 1);
	const HdrImage shade = settled("traced-shade");
	CHECK(rays.Done.Plants == before.Plants);
	CHECK(rays.Done.Materials == before.Materials);
	CHECK(rays.Geometry.TriangleCount() == triangles);

	// Within 512 metres traced frames take the shade of plants from the sun's maps, so
	// theirs changes too. Those maps hold no ground, which thins the shade of a mesh more
	// than that of the impostor: the two differ by more here than in other frames.
	const std::vector<double> was = Darkening(mesh, bare), now = Darkening(shade, bare);
	const double all = ApartOf(was, std::vector<double>(was.size())), apart = ApartOf(now, was);
	INFO("from the mesh's " << apart << ", all shade " << all);
	CHECK(all > 0.01);
	CHECK(apart > 0.0);
	CHECK(apart < 1.2 * all);
}

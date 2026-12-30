// How much of the sky's light crowns take from what stands under them: beside what rays
// make of it, in every shader that lights a surface, and only where a layer asks for it.

#include "../StageFixture.hpp"
#include "../raytrace/Truth.hpp"
#include "FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/CrownFrame.hpp"
#include "foliage/FoliageDevice.hpp"
#include "raytrace/GeometryScene.hpp"
#include "resources/BuiltInShaders.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.crown-sky")

namespace {
	// Plain ground under a sky without a sun, and trees where `stands` says so.
	struct Wood : Stage {
		static constexpr core::Color3 EARTH{0.3f, 0.25f, 0.2f};

		ecs::Store Store{"crown-sky"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Fields;
		bool Settled = false;
		glm::quat Turn{1.0f, 0.0f, 0.0f, 0.0f};

		// @param side Trees each way from the middle, three metres apart. A frame's time goes with
		//             its square, so a wood is no larger than what is asked of it needs.
		Wood(
			uint32_t width,
			uint32_t height,
			int side,
			const std::function<bool(const core::Vector3 &)> &stands
		)
			: Stage(width, height) {
			scene::RegisterSceneClasses();
			scene::InstallServices(Store);
			// One leaf in four, each four times as large: the whole wood is drawn by one submission,
			// for the camera and for every sun map, and must not hold the device for long.
			REQUIRE(Fixture.Render.AddMesh(core::Name("crown-sky.tree"), FoliageTreeShape(60, 4).Mesh));
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			REQUIRE(Store.SetParent(Species, Field));
			auto &look = Look();
			look.Meshes[0] = core::Name("crown-sky.tree");
			look.Translucency = 0.5f;
			look.AlphaCutoff = look.WindStrength = look.WindFlutter = 0.0f;
			look.ImpostorDistance = -1.0f;
			FoliageChance chance{5};
			std::vector<scene::FoliageInstance> trees;
			for (int x = -side; x < side; ++x)
				for (int z = -side; z < side; ++z) {
					core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
					frame.Position = {float(x) * 3 + chance(-1, 1), 0.0f, float(z) * 3 + chance(-1, 1)};
					const float size = chance(0.8f, 1.6f);
					if (stands(frame.Position)) trees.push_back(scene::MakeFoliageInstance(frame, size));
				}
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Tree"), std::move(trees)));
			Add({0, 0, 0}, UPWARDS, {4000, 4000}, EARTH);
			View.Camera.FarPlane = 6000.0f;
			View.Lighting.OutdoorAmbient = {0.35f, 0.45f, 0.6f};
			Use(Raster());
		}

		// Moves all of it to where `turn` takes the top of a ball of `radius` metres, or for zero lays it
		// on level ground again. The world's zero goes along, as it does in a game.
		void Stand(const glm::quat &turn, float radius) {
			Turn = turn;
			Store.Set(Field, scene::Transform{core::CFrame({}, turn)});
			for (scene::DrawInstance &row : Rows)
				row.Frame = core::CFrame({}, turn) * row.Frame;
			scene::PlanetSet &planets = View.Lighting.EnvironmentState.Planets;
			planets.Count = radius > 0.0f ? 1 : 0;
			const glm::dvec3 middle = glm::dquat(turn) * glm::dvec3(0.0, -double(radius), 0.0);
			planets.Bodies[0] = {{middle.x, middle.y, middle.z}, {.Radius = radius}};
			// The sky of a planet is as bright as the sun over it lets it be. No light comes straight from
			// it.
			const glm::vec3 down = turn * glm::vec3(0.0f, -1.0f, 0.0f);
			View.Lighting.Direction = {down.x, down.y, down.z};
		}
		void LookFrom(const core::Vector3 &eye, const core::Vector3 &at) {
			View.CameraFrame = core::CFrame({}, Turn) * core::CFrame::LookAt(eye, at);
		}

		scene::FoliageSpecies &Look() {
			return *Store.GetMutable<scene::FoliageSpecies>(Species);
		}
		const FoliageDevice &Plants() {
			return *RendererAccess::State(Fixture.Render)->Foliage;
		}
		// Frames until every mesh and texture is on the device, and later until a change is.
		void Settle(float shade) {
			Look().CrownShade = shade;
			CollectFoliage(Store, Fields);
			View.Foliage = Fields;
			for (int frame = Settled ? 4 : 0; frame < 8; ++frame)
				Draw();
			Settled = true;
		}
		HdrImage Shaded(float shade) {
			Settle(shade);
			return Capture("image-export");
		}
		// Where a place shows in a picture taken by `eye`.
		glm::ivec2 PixelOf(const core::Vector3 &place, const core::CFrame &eye) const {
			const core::Vector3 seen = eye.PointToObjectSpace(place);
			const float reach = std::tan(View.Camera.FieldOfViewRadians * 0.5f) * -seen.Z;
			const float across = reach * float(Target.Width) / float(Target.Height);
			const glm::ivec2 pixel(
				(seen.X / across * 0.5f + 0.5f) * float(Target.Width),
				(0.5f - seen.Y / reach * 0.5f) * float(Target.Height)
			);
			REQUIRE((pixel.x > 1 && pixel.y > 1));
			REQUIRE((pixel.x + 2 < int(Target.Width) && pixel.y + 2 < int(Target.Height)));
			return pixel;
		}
	};

	// The mean of nine pixels.
	double LightAt(const HdrImage &image, glm::ivec2 pixel) {
		double sum = 0.0;
		for (int y = -1; y <= 1; ++y)
			for (int x = -1; x <= 1; ++x)
				sum += image.At(uint32_t(pixel.x + x), uint32_t(pixel.y + y)).g;
		return sum / 9.0;
	}

	bool Everywhere(const core::Vector3 &) {
		return true;
	}
}

// A ball whose leaves are even squares says what the light through it should be.
TEST_CASE("a crown stops the light its leaves stand in", "[render][foliage]") {
	GeometryMesh mesh;
	std::vector<uint32_t> triangles;
	const auto leaf = [&](const glm::vec3 &at, const glm::vec3 &across, const glm::vec3 &up) {
		const uint32_t first = uint32_t(mesh.Positions.size());
		for (const glm::vec2 corner : {glm::vec2(-1, -1), {1, -1}, {1, 1}, {-1, 1}})
			mesh.Positions.push_back(at + across * corner.x + up * corner.y);
		for (const uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u})
			mesh.Indices.push_back(first + corner);
		triangles.push_back(first / 2), triangles.push_back(first / 2 + 1);
	};
	const auto share = [&](std::span<const float> solid) {
		const auto covers = FoliageCoversOf(mesh, triangles, solid, glm::vec3(0.0f, 5.0f, 0.0f));
		std::array<double, 2> area{};
		for (size_t disc = 0; disc < 2; ++disc) {
			const double thick = covers[disc].y, radius = covers[disc].x;
			// A ball's share over its outline, by rings.
			for (int ring = 0; ring < 1000; ++ring) {
				const double at = (ring + 0.5) / 1000.0;
				area[disc] += (1.0 - std::exp(-thick * std::sqrt(1.0 - at * at))) * 2.0 * at / 1000.0;
			}
			area[disc] *= std::numbers::pi * radius * radius;
		}
		return area;
	};
	// One level leaf of 4 square metres stops 4 straight down, and as much of level ground on
	// a slant. One on its edge stops nothing straight down.
	leaf({0, 5, 0}, {1, 0, 0}, {0, 0, 1});
	auto area = share({});
	CHECK(area[0] == Catch::Approx(4.0).epsilon(0.1));
	CHECK(area[1] == Catch::Approx(4.0).epsilon(0.1));
	// Its holes let the rest through, and a second leaf right under it adds only what the
	// first lets through.
	const std::array half{0.5f};
	CHECK(share(half)[0] == Catch::Approx(2.0).epsilon(0.1));
	leaf({0, 4, 0}, {1, 0, 0}, {0, 0, 1});
	CHECK(share({})[0] == Catch::Approx(4.0).epsilon(0.1));
	CHECK(share(half)[0] == Catch::Approx(3.0).epsilon(0.1));
	mesh = {}, triangles.clear();
	leaf({0, 5, 0}, {1, 0, 0}, {0, 1, 0});
	area = share({});
	CHECK(area[0] < 0.2);
	// Of a wall 2 m high and wide, light from 60 degrees off one side makes a shadow of 2 by
	// 3.46, and none from the side it runs along. The mean of both sides counts.
	CHECK(area[1] == Catch::Approx(3.46).epsilon(0.15));
	// A million leaves as large as the crown are one, and soon found to be.
	std::vector<uint32_t> many(1'000'000, triangles[0]);
	const auto began = std::chrono::steady_clock::now();
	(void)FoliageCoversOf(mesh, many, {}, glm::vec3(0.0f, 5.0f, 0.0f));
	CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(5));
	// What is broken or empty stops nothing.
	mesh.Positions[0].x = std::numeric_limits<float>::quiet_NaN();
	mesh.Positions[1].y = std::numeric_limits<float>::infinity();
	mesh.Positions[2].z = -std::numeric_limits<float>::infinity();
	for (const glm::vec2 cover : FoliageCoversOf(mesh, triangles, {}, glm::vec3(0.0f)))
		CHECK((std::isfinite(cover.x) && std::isfinite(cover.y)));
	CHECK(FoliageCoversOf({}, {}, {}, glm::vec3(0.0f))[0] == glm::vec2(0.0f));
}

TEST_CASE("a wood takes the light of the sky from its ground as rays do", "[render][foliage][gpu]") {
	Wood wood(480, 270, 20, [](const core::Vector3 &at) { return at.X < 0.0f; });
	const auto ground = [](const HdrImage &image) {
		double sum = 0.0;
		for (const glm::vec4 &pixel : image.Pixels)
			sum += pixel.g;
		return sum / double(image.Pixels.size());
	};
	// Down at the ground, which fills the picture: no ray is spent on what does not count.
	wood.View.Camera.FieldOfViewRadians = 0.9f;
	wood.View.CameraFrame = core::CFrame::LookAt({-30, 1.7f, 0}, {-32, 0.0f, 0});
	const double bright = ground(wood.Shaded(0.0f));
	CHECK(wood.Plants().Crowned().Frame.Window.z == 0.0f);
	const double halfway = ground(wood.Shaded(0.4f)), dark = ground(wood.Shaded(1.0f));
	// Only a mean over some thousand pixels is asked for, and a path through a wood is dear.
	wood.Target.Width = 64;
	wood.Target.Height = 36;
	const double rays = ground(TracedTruth(wood, 16, 4));
	wood.Target.Width = 480;
	wood.Target.Height = 270;
	INFO("ground " << bright << ", at 0.4 " << halfway << ", at 1 " << dark << ", by rays " << rays);
	CHECK(bright > rays * 10.0);
	CHECK(dark > rays * 0.7);
	CHECK(dark < rays * 1.4);
	CHECK(halfway > dark * 1.5);
	CHECK(halfway < bright * 0.7);

	// Out in the open nothing changes, and at the wood's edge some of the sky is gone.
	wood.View.CameraFrame = core::CFrame::LookAt({60, 1.7f, 0}, {62, 0.0f, 0});
	CHECK(ground(wood.Shaded(1.0f)) == Catch::Approx(ground(wood.Shaded(0.0f))).epsilon(0.02));
	wood.View.CameraFrame = core::CFrame::LookAt({4, 1.7f, 0}, {4, 0.0f, 2});
	const double open = ground(wood.Shaded(0.0f)), edge = ground(wood.Shaded(1.0f));
	INFO("edge " << edge << " of " << open);
	CHECK(edge < open * 0.9);
	CHECK(edge > open * 0.4);
}

// Up is another way at each place of a planet, and a crown hangs over what is under it at all of them.
TEST_CASE(
	"a wood on a planet takes as much of the sky as in a flat world", "[render][foliage][gpu][planet]"
) {
	struct Place {
		const char *Name;
		core::Vector3 Eye, At;
	};
	constexpr std::array PLACES{
		Place{"in the wood", {-10, 1.7f, -12}, {-12, 0, -12}},
		Place{"at its edge", {4, 1.7f, -12}, {4, 0, -10}},
		Place{"in the open", {40, 1.7f, -12}, {42, 0, -12}},
		// Drawn by the shader that reads the copy of the map.
		Place{"on glass in the wood", {-5, 3.0f, -12}, {-5, 1.0f, -11.99f}},
	};
	// Each place is a row of spots.
	constexpr int SPOTS = 6;
	constexpr core::Vector3 BESIDE{0.27f, 0.0f, 4.3f};
	// What is left of the light of each place.
	const auto shares = [&](const char *name, const glm::quat &turn, float radius) {
		Wood wood(160, 90, 16, [](const core::Vector3 &at) { return at.X < 0.0f; });
		wood.Add({-5, 1, 0}, UPWARDS, {4, 60}, {0.6f, 0.6f, 0.6f}).Transparency = 0.3f;
		wood.View.Camera.FieldOfViewRadians = 0.7f;
		wood.Stand(turn, radius);
		// The map begins over the middle of the wood and goes on by whole steps from there, or its
		// coarse texels would fall elsewhere than in the other world.
		wood.LookFrom({0, 1.7f, 0}, {-2, 0, 0});
		wood.Settle(0.6f);
		std::array<double, PLACES.size()> left{};
		for (size_t place = 0; place < PLACES.size(); ++place) {
			std::array<double, 2> light{};
			for (const float shade : {0.0f, 0.6f}) {
				wood.Settle(shade);
				for (int spot = 0; spot < SPOTS; ++spot) {
					const core::Vector3 beside = BESIDE * float(spot);
					wood.LookFrom(PLACES[place].Eye + beside, PLACES[place].At + beside);
					wood.Draw();
					const HdrImage image = wood.Capture("image-export");
					for (const glm::vec4 &pixel : image.Pixels)
						light[shade > 0.0f] += pixel.g / double(image.Pixels.size() * SPOTS);
				}
			}
			INFO(name << ", " << PLACES[place].Name << ": " << light[0]);
			CHECK(light[0] > 0.02);
			left[place] = light[1] / light[0];
		}
		return left;
	};
	const auto at = [](float north, float east) {
		return glm::angleAxis(glm::radians(east), glm::vec3(0, 1, 0)) *
			   glm::angleAxis(glm::radians(90.0f - north), glm::vec3(1, 0, 0));
	};
	constexpr float RADIUS = 1'000'000.0f;
	for (const auto &[name, north, east] :
		 {std::tuple{"near the pole", 87.0f, 20.0f},
		  {"at 32 north", 32.54f, -61.27f},
		  {"near the equator", 2.0f, 140.0f},
		  {"at the other pole", -90.0f, 0.0f}}) {
		const glm::quat turn = at(north, east);
		// How the wood lies in the map, which is how it has to lie in the flat world: the coarse
		// texels are wide, and a wood that is turned under them alone changes by a tenth.
		const glm::dvec3 middle = glm::dquat(turn) * glm::dvec3(0.0, -double(RADIUS), 0.0);
		const scene::PlanetSet::Body body{{middle.x, middle.y, middle.z}, {.Radius = RADIUS}};
		const CrownStand stand = CrownStandOf(&body, {}, {});
		const glm::dvec3 side = turn * glm::vec3(1, 0, 0), along = glm::cross(stand.Across, stand.Up);
		const double lies = std::atan2(-glm::dot(side, along), glm::dot(side, stand.Across));
		const auto flat = shares("flat", glm::angleAxis(float(lies), glm::vec3(0, 1, 0)), 0.0f);
		CHECK(flat[0] < 0.4);
		CHECK(flat[1] < 0.95);
		CHECK(flat[3] < 0.6);
		const auto round = shares(name, turn, RADIUS);
		for (size_t place = 0; place < PLACES.size(); ++place) {
			INFO(
				name << ", " << PLACES[place].Name << ": " << round[place] << ", in a flat world "
					 << flat[place]
			);
			CHECK(round[place] == Catch::Approx(flat[place]).epsilon(0.02));
		}
	}
}

TEST_CASE("the shade under crowns stands still while the eye goes by", "[render][foliage][gpu][planet]") {
	for (const float radius : {0.0f, 1'000'000.0f, 2'000.0f}) {
		Wood wood(240, 240, 12, [](const core::Vector3 &at) { return at.X < 0.0f; });
		wood.Stand(radius > 0.0f ? glm::angleAxis(1.0f, glm::vec3(1, 0, 0)) : glm::quat(1, 0, 0, 0), radius);
		wood.View.Camera.FieldOfViewRadians = 0.12f;
		const core::Vector3 spot{2.0f, 0.0f, 0.0f};
		double last = 0.0, most = 0.0;
		uint32_t maps = 0;
		// Past it on the open side, over two or three steps of the map.
		for (float along = -44.0f; along <= 44.0f; along += 4.0f) {
			wood.LookFrom({26.0f, 14.0f, along}, spot);
			if (last == 0.0) wood.Settle(0.6f);
			wood.Draw();
			maps += wood.Plants().Counts().CrownDraws;
			const HdrImage image = wood.Capture("image-export");
			const double light = LightAt(image, {120, 120});
			REQUIRE(light > 0.02);
			if (last > 0.0) most = std::max(most, std::abs(light / last - 1.0));
			last = light;
		}
		INFO("radius " << radius << ": " << maps << " draws of the map, from step to step at most " << most);
		CHECK(maps >= 2);
		// A step moves the widest texels against the ground, in a flat world too.
		CHECK(most < 0.05);
	}
}

TEST_CASE("the map of crowns is drawn when something in it changed", "[render][foliage][gpu]") {
	Wood wood(320, 180, 8, Everywhere);
	const auto look = [&](float x) {
		wood.View.CameraFrame = core::CFrame::LookAt({x, 1.7f, 0}, {x, 1.0f, -10});
	};
	const auto draws = [&] {
		wood.Draw();
		return wood.Plants().Counts().CrownDraws;
	};
	look(0.0f);
	wood.Settle(1.0f);
	CHECK(draws() == 0);
	look(1.0f);
	CHECK(draws() == 0);
	const HdrImage before = wood.Capture("image-export");
	// So far that the window goes along, and back.
	look(200.0f);
	CHECK(draws() > 0);
	CHECK(draws() == 0);
	look(1.0f);
	CHECK(draws() > 0);
	CHECK(DisplayError(wood.Capture("image-export"), before) < 0.002f);

	// Another strength, another plant and another place of the field.
	wood.Look().CrownShade = 0.5f;
	CollectFoliage(wood.Store, wood.Fields);
	wood.View.Foliage = wood.Fields;
	CHECK(draws() > 0);
	CHECK(draws() == 0);
	const std::vector more{scene::MakeFoliageInstance(core::CFrame({5, 0, 5}), 1.0f)};
	REQUIRE(scene::AddFoliage(wood.Store, wood.Field, core::Name("Tree"), more));
	CollectFoliage(wood.Store, wood.Fields);
	wood.View.Foliage = wood.Fields;
	size_t drawn = draws();
	for (int frame = 0; frame < 4; ++frame)
		drawn += draws();
	CHECK(drawn > 0);
	CHECK(draws() == 0);
	wood.Store.Set(wood.Field, scene::Transform{core::CFrame({0, 1, 0})});
	CollectFoliage(wood.Store, wood.Fields);
	wood.View.Foliage = wood.Fields;
	CHECK(draws() > 0);

	// Nothing is left of it when the last plant with a shade goes.
	wood.Settle(0.0f);
	CHECK(wood.Plants().Crowned().Frame.Window.z == 0.0f);
	CHECK(RendererAccess::State(wood.Fixture.Render)->ActiveCrowns == nullptr);
	wood.Settle(1.0f);
	CHECK(RendererAccess::State(wood.Fixture.Render)->ActiveCrowns != nullptr);

	// Rays find the light of the sky themselves.
	for (const char *const frame : {"RayTracedPerformance", "RayTracedQuality", "PathTraced"}) {
		INFO(frame);
		wood.Use(Preset(frame));
		wood.Settle(1.0f);
		CHECK(wood.Plants().Crowned().Frame.Window.z == 0.0f);
	}
	for (const char *const frame : {"RasterUpscaled"}) {
		wood.Use(Preset(frame));
		wood.Settle(1.0f);
		CHECK(wood.Plants().Crowned().Frame.Window.z > 0.0f);
	}
}

// A field that is turned and moved shades the same places as one whose plants are.
TEST_CASE("crowns of a turned field shade where they stand", "[render][foliage][gpu]") {
	const auto standing = [](bool turned) {
		Wood wood(320, 320, 0, Everywhere);
		const core::CFrame field = core::CFrame({7, 2, -4}) * core::CFrame::Angles(0.0f, 1.1f, 0.4f);
		std::vector<scene::FoliageInstance> trees;
		for (int tree = 0; tree < 5; ++tree) {
			const core::CFrame place({float(tree) * 4 - 8, 0, float(tree % 2) * 5});
			trees.push_back(scene::MakeFoliageInstance(turned ? place : field * place, 1.5f));
		}
		REQUIRE(scene::AddFoliage(wood.Store, wood.Field, core::Name("Tree"), std::move(trees)));
		if (turned) wood.Store.Set(wood.Field, scene::Transform{field});
		wood.View.CameraFrame = core::CFrame::LookAt({7, 60, -4}, {7, 0, -4.01f});
		wood.View.Camera.FieldOfViewRadians = 0.6f;
		return std::pair(wood.Shaded(0.0f), wood.Shaded(1.0f));
	};
	const auto placed = standing(false), turned = standing(true);
	CHECK(DisplayError(turned.second, placed.second) < 0.01f);
	// The shade is a small part of the picture, so it is compared with itself.
	double light = 0.0, shade = 0.0, apart = 0.0;
	for (size_t pixel = 0; pixel < placed.first.Pixels.size(); ++pixel) {
		const auto taken = [&](const std::pair<HdrImage, HdrImage> &pair) {
			return double(pair.first.Pixels[pixel].g) - double(pair.second.Pixels[pixel].g);
		};
		light += placed.first.Pixels[pixel].g;
		shade += std::abs(taken(placed));
		apart += std::abs(taken(placed) - taken(turned));
	}
	INFO("shade " << shade / light << " of the light, apart by " << apart / shade << " of the shade");
	CHECK(shade > light * 0.02);
	CHECK(apart < shade * 0.02);
}

// Level tiles in a clearing, lit by the sky alone, each drawn by a shader of its own: how
// much darker the crowns make a tile is the same whoever draws it. In the glass everything
// is drawn by the shaders that light a surface as they draw it.
TEST_CASE("every shader takes the same light from a surface under crowns", "[render][foliage][gpu]") {
	constexpr float TILES_AT = 4.0f;
	Wood wood(960, 540, 10, [](const core::Vector3 &at) {
		return std::hypot(at.X - 1.0f, at.Z - 2.0f) > 11.0f;
	});
	enum Tile { Plain, Toon, Authored, Glass, Plant, Leaf, Painted, Smooth, COUNT };
	constexpr std::array<const char *, COUNT> NAMES{
		"plain", "toon", "authored", "glass", "plant", "leaf", "decal", "smooth ground"
	};
	const auto place = [](int tile) {
		return core::Vector3{tile == Smooth ? 7.0f : float(tile) * 1.2f - 4.8f, 0.3f, TILES_AT};
	};

	{
		const auto toon = MakeBuiltInShader("toon.frag");
		REQUIRE_FALSE(toon->Failed);
		REQUIRE(wood.Fixture.Render.AddShader(core::Name("crown-sky.toon"), toon->SpirV));
		const auto assembled = AssembleShader(
			"crown-sky.authored",
			"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0.6); o.Specular = 0.0; }",
			{}
		);
		REQUIRE(assembled.Error.empty());
		ShaderCompiler compiler;
		const auto forward = compiler.Compile(assembled.Forward, ShaderStage::Fragment, "crown-sky.authored");
		const auto gbuffer = compiler.Compile(assembled.GBuffer, ShaderStage::Fragment, "crown-sky.authored");
		INFO(forward.Error << gbuffer.Error);
		REQUIRE(wood.Fixture.Render.AddMaterialShader(
			core::Name("crown-sky.authored"), forward.SpirV, {}, gbuffer.SpirV
		));
	}
	const core::Color3 paint{0.6f, 0.6f, 0.6f};
	for (const int tile : {Plain, Toon, Authored, Glass, Painted}) {
		const core::Vector3 at = place(tile);
		scene::DrawInstance &row = wood.Add({at.X, at.Y, at.Z}, UPWARDS, {1, 1}, paint);
		if (tile == Toon) row.Shader = core::Name("crown-sky.toon");
		if (tile == Authored) row.Shader = core::Name("crown-sky.authored");
		if (tile == Glass) row.Transparency = 0.3f;
	}
	// Two plants that are a level tile, one of them a leaf.
	FoliageShape flat;
	flat.Box({-0.5f, -0.01f, -0.5f}, {0.5f, 0.0f, 0.5f}, {1.0f, 1.0f, 1.0f});
	flat.Mesh.ComputeBounds();
	REQUIRE(wood.Fixture.Render.AddMesh(core::Name("crown-sky.plant"), flat.Mesh));
	for (std::array<float, 4> &tissue : flat.Mesh.Attributes[1])
		tissue[3] = 1.0f;
	REQUIRE(wood.Fixture.Render.AddMesh(core::Name("crown-sky.leaf"), flat.Mesh));
	for (const int tile : {Plant, Leaf}) {
		const char *const name = NAMES[size_t(tile)];
		const ecs::Entity kind = wood.Store.CreateInstance(scene::FoliageSpeciesClass(), name);
		REQUIRE(wood.Store.SetParent(kind, wood.Field));
		auto &look = *wood.Store.GetMutable<scene::FoliageSpecies>(kind);
		look.Meshes[0] = core::Name(tile == Leaf ? "crown-sky.leaf" : "crown-sky.plant");
		look.Translucency = tile == Leaf ? 0.5f : 0.0f;
		look.AlphaCutoff = look.WindStrength = look.WindFlutter = 0.0f;
		look.ImpostorDistance = -1.0f;
		const std::vector one{scene::MakeFoliageInstance(core::CFrame(place(tile)), 1.0f, paint)};
		REQUIRE(scene::AddFoliage(wood.Store, wood.Field, core::Name(name), one));
	}
	// Smooth ground that comes up to the height of the tiles in one place.
	const ecs::Entity terrain = scene::TerrainInstanceOf(wood.Store);
	wood.Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	const core::Vector3 mound = place(Smooth);
	REQUIRE(
		scene::EditTerrain(
			wood.Store,
			{.Shape = scene::TerrainBrushShape::Box,
			 .Centre = {mound.X, -8.0f, mound.Z},
			 .Extent = {2.5f, 8.5f, 2.5f}}
		)
	);
	const ecs::Entity layer =
		wood.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainLayer")), "Ground");
	REQUIRE(wood.Store.SetParent(layer, terrain));
	wood.Store.Set(layer, scene::TerrainLayer{.Colour = paint, .Index = 0});
	std::optional<TerrainView> ground;
	CollectTerrain(wood.Store, ground);
	wood.View.Terrain = ground ? &*ground : nullptr;
	effects::DecalFrame decals;
	effects::DecalInstance decal;
	const core::Vector3 painted = place(Painted);
	decal.Frame = core::CFrame::LookAt(painted, painted + core::Vector3{0.0f, 1.0f, 0.001f});
	decal.HalfExtent = {0.6f, 0.6f, 0.2f};
	decal.Colour = {0.9f, 0.9f, 0.9f};
	decal.Emission = {0, 0, 0};
	decals.Instances = {decal};
	decals.Revision = 1;
	wood.View.Decals = &decals;

	scene::SurfacePane pane;
	pane.Centre = {0.0f, 3.0f, -3.0f};
	pane.Normal = {0.0f, 0.0f, 1.0f};
	pane.First = {7.0f, 0.0f, 0.0f};
	pane.Second = {0.0f, 3.0f, 0.0f};
	scene::DrawInstance mirror;
	mirror.Source = 900;
	mirror.Frame.Position = {0.0f, 3.0f, -3.05f};
	mirror.HalfExtent = {7.0f, 3.0f, 0.05f};
	mirror.Surface = 0;
	wood.Rows.push_back(mirror);
	SurfaceView surface;
	surface.PaneCentre = pane.Centre, surface.PaneNormal = pane.Normal;
	surface.PaneFirst = pane.First, surface.PaneSecond = pane.Second;
	surface.Width = 1400, surface.Height = 600;

	// What is left of each tile's light with the crowns.
	const auto shares = [&](const core::CFrame &eye, bool mirrored, const char *name) {
		wood.View.CameraFrame = eye;
		const auto seen = scene::ReflectCamera(pane, eye, {});
		surface.Frame = seen.Frame;
		surface.Projection = scene::SurfaceProjection(seen.Lens, seen.Frame);
		wood.View.Surfaces = std::span(&surface, mirrored ? 1 : 0);
		std::array<std::array<double, COUNT>, 2> light{};
		for (const float shade : {0.0f, 1.0f}) {
			wood.Settle(shade);
			for (int tries = 0; !RendererAccess::State(wood.Fixture.Render)->Terrain->Counts().Settled;
				 ++tries) {
				REQUIRE(tries < 6000);
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
				wood.Draw();
			}
			const HdrImage image = wood.Capture("image-export");
			image.Save(std::string("crown-tiles-") + name + (shade > 0.0f ? "-shaded" : ""));
			for (int tile = 0; tile < COUNT; ++tile) {
				core::Vector3 at = place(tile);
				if (tile == Smooth) at.Y = 0.5f;
				if (mirrored) at.Z = 2.0f * pane.Centre.Z - at.Z;
				light[shade > 0.0f][size_t(tile)] = LightAt(image, wood.PixelOf(at, eye));
			}
		}
		std::array<double, COUNT> left{};
		for (size_t tile = 0; tile < COUNT; ++tile) {
			INFO(name << ", " << NAMES[tile] << ": " << light[0][tile]);
			CHECK(light[0][tile] > 0.02);
			left[tile] = light[1][tile] / light[0][tile];
		}
		return left;
	};
	const auto straight = shares(core::CFrame::LookAt({1, 6, -3}, {1, 0, 4.5f}), false, "straight");
	const auto glass = shares(core::CFrame::LookAt({1, 5, 0}, {1, 1.5f, -6}), true, "glass");
	for (size_t tile = 0; tile < COUNT; ++tile) {
		INFO(NAMES[tile] << ": " << straight[tile] << " straight, " << glass[tile] << " in the glass");
		CHECK(straight[tile] < 0.85);
		CHECK(glass[tile] == Catch::Approx(straight[tile]).epsilon(0.05));
	}
	// Seen straight, these two are the only ones lit as they are drawn. They stand between
	// two that are not.
	for (const size_t tile : {size_t(Toon), size_t(Glass)}) {
		INFO(NAMES[tile]);
		CHECK(straight[tile] == Catch::Approx((straight[tile - 1] + straight[tile + 1]) / 2).epsilon(0.05));
	}
}

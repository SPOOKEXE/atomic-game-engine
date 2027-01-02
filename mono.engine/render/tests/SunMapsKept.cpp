// The sun's wide maps are kept from frame to frame while nothing in them changes. Here
// everything that may change does: the map it is in is drawn again in that very frame, the
// other one is not, and the picture is the one that maps drawn from scratch show.

#include "RendererAccess.hpp"
#include "StageFixture.hpp"
#include "foliage/FoliageDevice.hpp"
#include "foliage/FoliageShapes.hpp"
#include "terrain/GroundWorld.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/groups/InstanceGroupView.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <ostream>
#include <string>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.sunmapskept")
TEST_DEPENDS("engine.render.suncasters")

namespace {
	// The wide maps some frames drew.
	struct Drawn {
		size_t Far = 0, Middle = 0;
		bool operator==(const Drawn &) const = default;
	};
	std::ostream &operator<<(std::ostream &out, const Drawn &drawn) {
		return out << "far " << drawn.Far << ", middle " << drawn.Middle;
	}

	Drawn DrawnBy(Renderer &renderer, const std::function<void()> &frames) {
		AskRenderHooks(renderer, core::HookConsumer::Host, core::HookMask(core::HookFamily::Render));
		const uint64_t before = LatestRenderRecord(renderer);
		frames();
		Drawn drawn;
		for (const RenderNodeRecord &node : RenderNodeRecords(renderer, before)) {
			if (node.Boundary != RenderBoundary::Pass) continue;
			drawn.Far += node.Name == core::Name("shadow.far");
			drawn.Middle += node.Name == core::Name("shadow.middle");
		}
		return drawn;
	}

	// Two boxes, or one with a step in it, of the same size on every side and too light for a
	// coarse copy.
	assets::MeshData House(bool stepped) {
		test::FoliageShape shape;
		const test::FoliageShape::Colour wall{0.8f, 0.8f, 0.8f};
		shape.Box({-1.0f, 0.0f, -1.0f}, {1.0f, stepped ? 0.4f : 1.0f, 1.0f}, wall);
		shape.Box({-1.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 1.0f}, wall);
		return shape.Finish().Mesh;
	}

	// A wide land under a slanting sun, whose far map is too coarse for a house.
	struct WideStage : test::Stage {
		enum Thing : size_t { FLOOR, POST, HOUSE, TOWER };

		WideStage() : Stage(480, 270) {
			Use(test::Raster());
			// In the middle of a step on every axis.
			View.CameraFrame = core::CFrame::LookAt({0.0f, 128.0f, 504.0f}, {0.0f, 0.0f, 60.0f});
			View.Camera.FarPlane = 6000.0f;
			View.Camera.FieldOfViewRadians = 0.6f;
			View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
			View.Lighting.Direction = core::Vector3{0.62f, -0.55f, -0.35f}.Unit();
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = {0.2f, 0.22f, 0.26f};
			REQUIRE(Fixture.Render.AddMesh(core::Name("kept.house"), House(false)));
			Put({0.0f, -0.5f, 0.0f}, {3000.0f, 0.5f, 3000.0f});
			// Wider than a texel of the middle map, and less than one of the far map.
			Put({0.0f, 1.0f, 100.0f}, {0.7f, 1.0f, 0.7f});
			Put({60.0f, 12.0f, 140.0f}, {9.0f, 12.0f, 7.0f}).Mesh = core::Name("kept.house");
			// Past the middle map.
			Put({700.0f, 60.0f, -2200.0f}, {60.0f, 60.0f, 60.0f});
		}

		scene::DrawInstance &Put(core::Vector3 at, core::Vector3 half) {
			scene::DrawInstance row;
			row.Source = Rows.size() + 1;
			row.Texture = core::Name("stage.white");
			row.Frame.Position = at;
			row.HalfExtent = half;
			row.Tint = {0.7f, 0.7f, 0.6f};
			row.SpecularFactor = 0.0f;
			row.LodImpostorDistance = -1.0f;
			return Rows.emplace_back(row);
		}

		Drawn Frames(int count) {
			return DrawnBy(Fixture.Render, [&] {
				for (int frame = 0; frame < count; ++frame)
					REQUIRE(Draw().Submitted);
			});
		}

		// How far the picture is from one whose maps are drawn from scratch.
		float Stale() {
			for (int frame = 0; frame < 2; ++frame)
				Draw();
			const test::HdrImage kept = Capture("image-export");
			RendererAccess::State(Fixture.Render)->ForgetSunMaps();
			for (int frame = 0; frame < 2; ++frame)
				Draw();
			return test::DisplayError(kept, Capture("image-export"));
		}
	};
}

TEST_CASE("a wide map of the sun is drawn again only for what changes in it", "[render][shadow][gpu]") {
	WideStage stage;
	stage.Frames(4);
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	REQUIRE(state->Beams.SunCascade.z == 1.0f);

	struct Change {
		const char *Says;
		std::function<void()> Make;
		Drawn Draws;
	};
	auto &rows = stage.Rows;
	const std::vector<Change> changes{
		{"nothing", [] {}, {0, 0}},
		{"the camera turns",
		 [&] { stage.View.CameraFrame = stage.View.CameraFrame * core::CFrame::Angles(0.0f, -0.05f, 0.0f); },
		 {0, 0}},
		{"it takes a step", [&] { stage.View.CameraFrame.Position.X += 0.7f; }, {0, 0}},
		{"it walks on", [&] { stage.View.CameraFrame.Position.X += 9.0f; }, {0, 1}},
		{"a house gets other paint", [&] { rows[WideStage::HOUSE].Tint = {0.9f, 0.3f, 0.2f}; }, {0, 0}},
		{"a post moves", [&] { rows[WideStage::POST].Frame.Position.X += 3.0f; }, {0, 1}},
		{"it rocks a little", [&] { rows[WideStage::POST].Frame.Position.X += 0.08f; }, {0, 0}},
		{"and back", [&] { rows[WideStage::POST].Frame.Position.X -= 0.08f; }, {0, 0}},
		{"it creeps on", [&] { rows[WideStage::POST].Frame.Position.X += 0.16f; }, {0, 1}},
		// Whoever has a map drawn takes the others that are off their places along.
		{"it rocks again", [&] { rows[WideStage::POST].Frame.Position.X += 0.08f; }, {0, 0}},
		{"a house moves", [&] { rows[WideStage::HOUSE].Frame.Position.X += 3.0f; }, {1, 1}},
		{"and the post rocks as far", [&] { rows[WideStage::POST].Frame.Position.X += 0.08f; }, {0, 0}},
		{"a house turns by a hair",
		 [&] {
			 rows[WideStage::HOUSE].Frame =
				 rows[WideStage::HOUSE].Frame * core::CFrame::Angles(0.0f, 0.004f, 0.0f);
		 },
		 {0, 0}},
		{"a tower far off moves", [&] { rows[WideStage::TOWER].Frame.Position.X -= 200.0f; }, {1, 0}},
		{"a house grows", [&] { rows[WideStage::HOUSE].HalfExtent.X = 14.0f; }, {1, 1}},
		{"a house turns",
		 [&] {
			 rows[WideStage::HOUSE].Frame =
				 rows[WideStage::HOUSE].Frame * core::CFrame::Angles(0.0f, 0.7f, 0.0f);
		 },
		 {1, 1}},
		{"its mesh is another",
		 [&] { REQUIRE(stage.Fixture.Render.AddMesh(core::Name("kept.house"), House(true))); },
		 {1, 1}},
		{"it casts no shadow any more", [&] { rows[WideStage::HOUSE].CastShadow = false; }, {1, 1}},
		{"it does again", [&] { rows[WideStage::HOUSE].CastShadow = true; }, {1, 1}},
		{"a second one is built", [&] { stage.Put({-80.0f, 12.0f, 160.0f}, {9.0f, 12.0f, 7.0f}); }, {1, 1}},
		{"it is gone", [&] { rows.pop_back(); }, {1, 1}},
		{"the sun turns",
		 [&] { stage.View.Lighting.Direction = core::Vector3{0.60f, -0.57f, -0.35f}.Unit(); },
		 {1, 1}},
	};
	for (const Change &change : changes) {
		INFO(change.Says);
		change.Make();
		CHECK(stage.Frames(1) == change.Draws);
		CHECK(stage.Frames(2) == Drawn{0, 0});
		CHECK(stage.Stale() < 0.001f);
		CHECK(stage.Frames(1) == Drawn{0, 0});
	}

	// The pictures above say nothing if no shadow shows in them.
	const test::HdrImage with = stage.Capture("image-export");
	for (scene::DrawInstance &row : rows)
		row.CastShadow = false;
	stage.Frames(2);
	CHECK(test::DisplayError(with, stage.Capture("image-export")) > 0.005f);
}

// A town of houses with levels would else have both maps drawn in every frame.
TEST_CASE("a part with levels of detail leaves the sun's wide maps alone", "[render][shadow][gpu]") {
	WideStage stage;
	const core::Name far("kept.house.far");
	REQUIRE(stage.Fixture.Render.AddMesh(far, House(false)));
	scene::DrawInstance &house = stage.Rows[WideStage::HOUSE];
	house.LodStrategyMode = scene::LodStrategy::Authored;
	house.LodLevels = 2;
	house.LodMeshes[0] = far;
	const auto turn = [&](float by) {
		stage.View.CameraFrame = stage.View.CameraFrame * core::CFrame::Angles(0.0f, by, 0.0f);
	};
	stage.Frames(4);
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	const auto slot = std::ranges::find(state->SceneOrder, uint32_t(WideStage::HOUSE));
	REQUIRE(slot != state->SceneOrder.end());
	REQUIRE(state->LevelsAt(uint32_t(slot - state->SceneOrder.begin())) != nullptr);
	CHECK(stage.Frames(3) == Drawn{0, 0});
	turn(-0.05f);
	CHECK(stage.Frames(2) == Drawn{0, 0});
	house.Frame.Position.X += 4.0f;
	CHECK(stage.Frames(3) == Drawn{1, 1});
	CHECK(stage.Stale() < 0.001f);
	// The maps hold the finest mesh, whatever the camera shows.
	REQUIRE(stage.Fixture.Render.AddMesh(far, House(true)));
	CHECK(stage.Frames(3) == Drawn{0, 0});
	CHECK(stage.Stale() < 0.001f);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("kept.house"), House(true)));
	CHECK(stage.Frames(3) == Drawn{1, 1});
	CHECK(stage.Stale() < 0.001f);
}

// The wide maps hold plants up to some way off, counted from an eye that goes in steps.
TEST_CASE(
	"the shade of a far wood does not come all at once when the eye goes on", "[render][shadow][foliage][gpu]"
) {
	WideStage stage;
	stage.Rows.resize(1);
	scene::RegisterSceneClasses();
	ecs::Store store("far-wood");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	const core::Name mesh("far-wood.tree");
	auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
	look.Meshes[0] = mesh;
	look.AlphaCutoff = 0.0f;
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, test::FoliageTreeShape(60).Mesh));
	// Every tree by itself, from well within the maps to past them.
	std::vector<scene::FoliageInstance> plants;
	for (float z = -330.0f; z > -620.0f; z -= 24.0f)
		for (float x = -96.0f; x <= 96.0f; x += 24.0f) {
			core::CFrame frame = core::CFrame::Angles(0.0f, x + z, 0.0f);
			frame.Position = {x, 0.0f, z};
			plants.push_back(scene::MakeFoliageInstance(frame, 3.0f));
		}
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	stage.View.Camera.FieldOfViewRadians = 0.32f;

	// A centimetre to either side of where the eye's place is rounded.
	const auto from = [&](float z) {
		stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 160.0f, z}, {0.0f, 0.0f, z - 440.0f});
		stage.Frames(4);
		return stage.Capture("image-export");
	};
	const auto light = [](const test::HdrImage &image, uint32_t left, uint32_t top) {
		double sum = 0.0;
		for (uint32_t y = top; y < top + 8; ++y)
			for (uint32_t x = left; x < left + 8; ++x)
				sum += glm::dot(image.At(x, y), glm::vec3(1.0f / 3.0f));
		return float(sum / 64.0);
	};
	const test::HdrImage before = from(-3.99f), after = from(-4.01f);
	before.Save("far-wood-before");
	after.Save("far-wood-after");
	stage.View.Foliage = {};
	const test::HdrImage bare = from(-4.01f);
	float step = 0.0f, shade = 0.0f;
	for (uint32_t y = 0; y + 8 <= after.Height; y += 8)
		for (uint32_t x = 0; x + 8 <= after.Width; x += 8) {
			const float open = light(bare, x, y);
			step = std::max(step, std::abs(light(after, x, y) - light(before, x, y)) / open);
			shade = std::max(shade, 1.0f - light(after, x, y) / open);
		}
	INFO("a block of the picture changes by " << step << " in one step, and shade takes " << shade);
	CHECK(shade > 0.2f);
	CHECK(step < 0.12f);
}

// The near map has the shadow of somebody beside the eye. Further off only the middle one does,
// and it is drawn in every frame, for a pose may change without the row.
TEST_CASE("somebody who walks beside the eye leaves the sun's wide maps alone", "[render][shadow][gpu]") {
	WideStage stage;
	assets::MeshData bent = House(true);
	bent.JointCount = 1;
	for (assets::MeshVertex &vertex : bent.Vertices)
		vertex.Weights[0] = 65535;
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("kept.walker"), bent));
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 8.0f, 504.0f}, {0.0f, 0.0f, 460.0f});
	scene::DrawInstance &walker = stage.Put({0.0f, 1.2f, 470.0f}, {0.7f, 1.2f, 0.7f});
	walker.Mesh = core::Name("kept.walker");
	walker.SkinCount = 1;
	std::array<core::CFrame, 1> pose;
	stage.View.JointFrames = pose;
	const auto walk = [&] {
		pose[0].Position.X += 0.05f;
		return stage.Frames(1);
	};
	stage.Frames(4);
	REQUIRE(RendererAccess::State(stage.Fixture.Render)->Beams.SunCascade.z == 1.0f);
	CHECK(walk() == Drawn{0, 0});
	CHECK(walk() == Drawn{0, 0});
	stage.Rows.back().Frame.Position.Z = 300.0f;
	CHECK(walk() == Drawn{0, 1});
	CHECK(walk() == Drawn{0, 1});
	// Gone from there, and with it its shadow.
	stage.Rows.back().Frame.Position.Z = 470.0f;
	CHECK(walk() == Drawn{0, 1});
	CHECK(walk() == Drawn{0, 0});
	CHECK(stage.Stale() < 0.001f);
}

// A herd past the near map has shade of a few texels in the middle one. It is not worth drawing all
// that stands about it again in every frame, so it has none until it rests.
TEST_CASE(
	"a group whose small points move leaves the sun's wide maps alone", "[render][shadow][groups][gpu]"
) {
	WideStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 40.0f, 504.0f}, {0.0f, 0.0f, 400.0f});
	const auto points = [](std::vector<scene::InstancePoint> all) {
		scene::InstanceBlock block;
		static uint64_t key = 0;
		block.Key = ++key;
		block.Minimum = block.Maximum = all[0].Position;
		for (const scene::InstancePoint &point : all) {
			const core::Vector3 &to = point.Position;
			core::Vector3 &low = block.Minimum, &high = block.Maximum;
			low = {std::min(low.X, to.X), std::min(low.Y, to.Y), std::min(low.Z, to.Z)};
			high = {std::max(high.X, to.X), std::max(high.Y, to.Y), std::max(high.Z, to.Z)};
		}
		block.LargestScale = 20.0f;
		block.Points = std::make_shared<const std::vector<scene::InstancePoint>>(std::move(all));
		return block;
	};
	// One beside the eye and one far past the near map.
	InstanceGroupView group;
	group.Source = ecs::Entity{900};
	group.Meshes.reserve(2);
	InstanceMeshView &mesh = group.Meshes.emplace_back();
	// The look of a part that stands beside it, which must not be drawn with the group's box.
	mesh.Look = stage.Rows[WideStage::HOUSE];
	mesh.Look.Frame = {};
	mesh.Choice.Index = 1;
	// Another kind in the same group, whose size does not count for the first.
	InstanceMeshView &pebble = group.Meshes.emplace_back(mesh);
	pebble.Look.HalfExtent = {0.05f, 0.05f, 0.05f};
	pebble.Choice.Index = 2;
	scene::InstancePoint boulder =
		scene::MakeInstancePoint(core::CFrame({-10.0f, 0.5f, 440.0f}), {20.0f, 20.0f, 20.0f});
	boulder.Mesh = 2;
	float at = 0.0f;
	const std::array<float, 2> weights{1.0f, 0.0f};
	const auto place = [&](core::Vector3 half) {
		group.Meshes[0].Look.HalfExtent = half;
		group.Blocks = {points(
			{scene::MakeInstancePoint(core::CFrame({at, half.Y, 455.0f})),
			 scene::MakeInstancePoint(core::CFrame({at - 40.0f, half.Y, 100.0f})),
			 boulder}
		)};
		group.Finish(weights);
		stage.View.Groups = {&group, 1};
	};
	const auto walk = [&](core::Vector3 half, int frames) {
		Drawn drawn;
		for (int frame = 0; frame < frames; ++frame) {
			at += 0.05f;
			place(half);
			const Drawn one = stage.Frames(1);
			drawn.Far += one.Far;
			drawn.Middle += one.Middle;
		}
		return drawn;
	};
	constexpr core::Vector3 DEER{0.4f, 1.0f, 1.2f}, SHIP{4.0f, 5.0f, 12.0f};
	const auto shade = [&] { return stage.Capture("image-export"); };
	const test::HdrImage empty = shade();
	stage.Frames(4);
	REQUIRE(RendererAccess::State(stage.Fixture.Render)->Beams.SunCascade.z == 1.0f);
	walk(DEER, 4);
	CHECK(walk(DEER, 8) == Drawn{0, 0});
	// The one beside the eye keeps its shade, which the near map has.
	const test::HdrImage walking = shade();
	group.Meshes[0].Look.CastShadow = false;
	place(DEER);
	CHECK(test::DisplayError(shade(), walking) > 0.0005f);
	group.Meshes[0].Look.CastShadow = true;
	// At rest it comes into the middle map, once.
	walk(DEER, 4);
	CHECK(stage.Frames(40).Middle == 1);
	CHECK(stage.Frames(8) == Drawn{0, 0});
	CHECK(stage.Stale() < 0.001f);
	// What is long enough to be seen from there has its shade all the time.
	walk(SHIP, 4);
	CHECK(walk(SHIP, 8).Middle == 8);
}

// A script with a `Vertex` is told by what that does: one that only hands the place on is as
// still as any, and one that bends the shape or slides its holes is drawn in every frame.
TEST_CASE(
	"a surface that leaves its vertices alone leaves the sun's wide maps alone", "[render][shadow][gpu]"
) {
	WideStage stage;
	const auto install = [&](const char *name, const std::string &vertex) {
		const ShaderAssembly assembled = AssembleShader(
			name,
			"void Vertex(inout VertexInput v) { " + vertex +
				" }\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n",
			{}
		);
		INFO(name << ": " << assembled.Error);
		REQUIRE(assembled.Error.empty());
		ShaderCompiler compiler;
		const auto words = [&](const std::string &text, ShaderStage stageOf) {
			return text.empty() ? std::vector<uint32_t>{} : compiler.Compile(text, stageOf, name).SpirV;
		};
		std::vector<std::vector<uint32_t>> stages;
		for (const std::string &text : assembled.Vertex)
			stages.push_back(words(text, ShaderStage::Vertex));
		REQUIRE(stage.Fixture.Render.AddMaterialShader(
			core::Name(name),
			words(assembled.Forward, ShaderStage::Fragment),
			{},
			words(assembled.GBuffer, ShaderStage::Fragment),
			stages
		));
	};
	install("kept.stone", "PassObjectSpace(v);");
	install("kept.bent", "PassObjectSpace(v); MoveLocal(v, vec3(0.0, 0.3 * sin(v.Time), 0.0));");
	install("engine.Vegetation", "PassObjectSpace(v); MoveLocal(v, vec3(0.02 * sin(v.Time), 0.0, 0.0));");
	install("kept.coat", "GrowShell(v, 0.3, vec3(sin(v.Time + v.Position.x), 0.0, 0.0));");
	install("kept.sliding", "v.UV.x += v.Time;");

	scene::DrawInstance &house = stage.Rows[WideStage::HOUSE];
	const auto wears = [&](const char *shader) {
		house.Shader = core::Name(shader);
		stage.Frames(3);
		return stage.Frames(2);
	};
	REQUIRE(wears("kept.bent") == Drawn{2, 2});
	CHECK(wears("kept.stone") == Drawn{0, 0});
	CHECK(stage.Stale() < 0.001f);
	CHECK(wears("kept.sliding") == Drawn{0, 0});
	// What else changes in it still counts.
	house.Frame.Position.X += 5.0f;
	CHECK(stage.Frames(1) == Drawn{1, 1});
	CHECK(stage.Stale() < 0.001f);
	// A coat stirs, and casts nothing.
	CHECK(wears("kept.coat") == Drawn{0, 0});
	CHECK(stage.Stale() < 0.001f);
	// A grown plant sways, by less than a texel, and has to count when it is moved.
	CHECK(wears("engine.Vegetation") == Drawn{0, 0});
	house.Frame.Position.X -= 5.0f;
	CHECK(stage.Frames(1) == Drawn{1, 1});
	CHECK(stage.Stale() < 0.001f);
	house.Alpha = scene::AlphaMode::Transparency;
	CHECK(wears("kept.sliding") == Drawn{2, 2});
	CHECK(wears("kept.stone") == Drawn{0, 0});
	CHECK(stage.Stale() < 0.001f);
}

// Plants stand still in the wide maps, so wind is no change. Growing and going is.
TEST_CASE("the sun's wide maps keep a wood in the wind until it changes", "[render][shadow][foliage][gpu]") {
	WideStage stage;
	scene::RegisterSceneClasses();
	ecs::Store store("sun-maps-kept");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Wood");
	store.Set(field, scene::Transform{});
	const ecs::Entity oak = store.CreateInstance(scene::FoliageSpeciesClass(), "Oak");
	store.SetParent(oak, field);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("kept.oak"), test::FoliageTreeShape(24).Mesh));
	auto &look = *store.GetMutable<scene::FoliageSpecies>(oak);
	look.Meshes[0] = core::Name("kept.oak");
	look.AlphaCutoff = 0.0f;
	look.ImpostorDistance = -1.0f;
	look.WindStrength = 0.5f;
	const auto rowOf = [](float z) {
		std::vector<scene::FoliageInstance> trees;
		for (float x = -90.0f; x <= 90.0f; x += 12.0f) {
			core::CFrame at;
			at.Position = {x, 0.0f, z};
			trees.push_back(scene::MakeFoliageInstance(at, 1.6f, {1.0f, 1.0f, 1.0f}, 1.0f, 0.3f));
		}
		return trees;
	};
	REQUIRE(scene::AddFoliage(store, field, core::Name("Oak"), rowOf(200.0f)));
	std::vector<FoliageFieldView> fields;
	double seconds = 0.0;
	stage.View.Wind = core::Vector3{6.0f, 0.0f, 1.0f};
	const auto frames = [&](int count) {
		CollectFoliage(store, fields);
		stage.View.Foliage = fields;
		Drawn drawn;
		for (int frame = 0; frame < count; ++frame) {
			stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 30.0);
			const Drawn one = stage.Frames(1);
			drawn.Far += one.Far, drawn.Middle += one.Middle;
		}
		return drawn;
	};
	frames(4);
	const auto &plants = RendererAccess::State(stage.Fixture.Render)->Foliage;
	REQUIRE(plants != nullptr);
	for (const FoliageEye eye : {FoliageEye::SunMiddle, FoliageEye::SunFar}) {
		CHECK(plants->Counts().Candidates[size_t(eye)] == 16);
		CHECK(plants->Draws(eye));
	}
	CHECK(frames(10) == Drawn{0, 0});
	CHECK(stage.Stale() < 0.001f);
	// Nor are its trees looked through again for them, wherever the camera turns.
	CHECK(plants->Counts().WideFiled);
	const core::CFrame ahead = stage.View.CameraFrame;
	stage.View.CameraFrame = ahead * core::CFrame::Angles(0.0f, -0.05f, 0.0f);
	CHECK(frames(1) == Drawn{0, 0});
	CHECK(plants->Counts().WideFiled);
	CHECK(plants->Counts().Candidates[size_t(FoliageEye::SunFar)] == 16);
	stage.View.CameraFrame = ahead;
	frames(1);
	// @param trees Whether the trees are others, and not only what stands beside them.
	const auto changed = [&](const char *says, bool trees = true) {
		INFO(says);
		CHECK(frames(1) == Drawn{1, 1});
		CHECK(plants->Counts().WideFiled != trees);
		CHECK(frames(3) == Drawn{0, 0});
		CHECK(plants->Counts().WideFiled);
		CHECK(stage.Stale() < 0.001f);
	};
	REQUIRE(scene::AddFoliage(store, field, core::Name("Oak"), rowOf(260.0f)));
	changed("a second row grows");
	REQUIRE(scene::EraseFoliage(store, field, {0.0f, 0.0f, 200.0f}, 30.0f) > 0);
	changed("a clearing is cut");
	store.Set(field, scene::Transform{.Frame = core::CFrame({20.0f, 0.0f, 0.0f})});
	changed("the field moves");
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("kept.oak"), test::FoliageTreeShape(40).Mesh));
	changed("its mesh is another");
	// A part that moves has the map drawn, and the plants in it with what the device kept.
	stage.Rows[WideStage::HOUSE].Frame.Position.X += 20.0f;
	changed("a house beside it moves", false);
	// A nearer field takes all that one frame brings to the device, so its new trees come a
	// frame after they are asked for.
	const ecs::Entity crowd = store.CreateInstance(scene::FoliageFieldClass(), "Crowd");
	store.Set(crowd, scene::Transform{.Frame = core::CFrame(stage.View.CameraFrame.Position)});
	std::vector<scene::FoliageInstance> many;
	many.reserve(MAXIMUM_PLANTS_UPLOADED);
	// Batches of the same plants would share a place.
	while (many.size() < MAXIMUM_PLANTS_UPLOADED) {
		const core::CFrame at({float(many.size() / 8192) * 16.0f, 0.0f, 0.0f});
		many.resize(many.size() + 8192, scene::MakeFoliageInstance(at, 1.0f, {1.0f, 1.0f, 1.0f}, 1.0f, 0.0f));
	}
	REQUIRE(scene::AddFoliage(store, crowd, core::Name("Nobody"), many));
	REQUIRE(scene::AddFoliage(store, field, core::Name("Oak"), rowOf(320.0f)));
	frames(1);
	CHECK(plants->Waiting() > 0);
	changed("they are there");
	const test::HdrImage with = stage.Capture("image-export");
	store.GetMutable<scene::FoliageSpecies>(oak)->CastShadow = false;
	changed("it casts no shadow any more");
	CHECK(test::DisplayError(with, stage.Capture("image-export")) > 0.001f);
}

// The maps follow the eye in steps, and both would be drawn again in the same frame.
TEST_CASE("one wide map of the sun a frame follows the eye", "[render][shadow][foliage][gpu]") {
	WideStage stage;
	scene::RegisterSceneClasses();
	ecs::Store store("sun-maps-step");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Wood");
	store.Set(field, scene::Transform{});
	const ecs::Entity oak = store.CreateInstance(scene::FoliageSpeciesClass(), "Oak");
	store.SetParent(oak, field);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("step.oak"), test::FoliageTreeShape(24).Mesh));
	auto &look = *store.GetMutable<scene::FoliageSpecies>(oak);
	look.Meshes[0] = core::Name("step.oak");
	look.AlphaCutoff = 0.0f;
	look.ImpostorDistance = -1.0f;
	std::vector<scene::FoliageInstance> trees;
	for (float z = 0.0f; z <= 240.0f; z += 24.0f)
		for (float x = -96.0f; x <= 96.0f; x += 24.0f) {
			core::CFrame at;
			at.Position = {x, 0.0f, z};
			trees.push_back(scene::MakeFoliageInstance(at, 1.6f, {1.0f, 1.0f, 1.0f}, 1.0f, 0.3f));
		}
	REQUIRE(scene::AddFoliage(store, field, core::Name("Oak"), trees));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	stage.Frames(4);
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	REQUIRE(state->Beams.SunCascade.z == 1.0f);
	REQUIRE(stage.Frames(3) == Drawn{0, 0});
	core::Vector3 &eye = stage.View.CameraFrame.Position;
	core::Vector3 &house = stage.Rows[WideStage::HOUSE].Frame.Position;
	const auto settled = [&] {
		CHECK(stage.Frames(3) == Drawn{0, 0});
		CHECK(stage.Stale() < 0.001f);
	};

	{
		INFO("a step: the finer map, and then the other");
		const glm::mat4 far = state->Beams.SunFar, middle = state->Beams.SunMiddle;
		eye.X += 8.0f;
		CHECK(stage.Frames(1) == Drawn{0, 1});
		CHECK(state->Beams.SunFar == far);
		CHECK(state->Beams.SunMiddle != middle);
		CHECK(stage.Frames(1) == Drawn{1, 0});
		settled();
	}
	{
		INFO("the picture meanwhile");
		eye.X += 8.0f;
		const test::HdrImage first = stage.Capture("image-export");
		stage.Frames(3);
		CHECK(test::DisplayError(first, stage.Capture("image-export")) < 0.001f);
	}
	{
		INFO("a step along each axis, a frame apart");
		eye.X -= 8.0f;
		CHECK(stage.Frames(1) == Drawn{0, 1});
		eye.Z -= 8.0f;
		CHECK(stage.Frames(1) == Drawn{0, 1});
		CHECK(stage.Frames(1) == Drawn{1, 0});
		settled();
	}
	{
		INFO("a step in every frame: the far map waits for two of them");
		Drawn drawn;
		for (int frame = 0; frame < 6; ++frame) {
			eye.X += frame % 2 == 0 ? 8.0f : -8.0f;
			const Drawn one = stage.Frames(1);
			drawn.Far += one.Far, drawn.Middle += one.Middle;
		}
		CHECK(drawn.Middle == 6);
		CHECK(drawn.Far <= 2);
		stage.Frames(1);
		settled();
	}
	{
		INFO("nothing changes after the step");
		eye.X += 8.0f;
		CHECK(stage.Frames(1) == Drawn{0, 1});
		CHECK(DrawnBy(stage.Fixture.Render, [&] { stage.Draw(false); }) == Drawn{1, 0});
		CHECK(DrawnBy(stage.Fixture.Render, [&] { stage.Draw(false); }) == Drawn{0, 0});
		settled();
	}
	{
		INFO("a house moves in the frame of the step");
		eye.X -= 8.0f;
		house.X += 20.0f;
		CHECK(stage.Frames(1) == Drawn{1, 1});
		CHECK(stage.Frames(1) == Drawn{1, 0});
		settled();
	}
	{
		INFO("the sun turns in it");
		eye.X += 8.0f;
		stage.View.Lighting.Direction = core::Vector3{0.60f, -0.57f, -0.35f}.Unit();
		CHECK(stage.Frames(1) == Drawn{1, 1});
		settled();
	}
	{
		INFO("the eye jumps");
		eye.X -= 40.0f;
		CHECK(stage.Frames(1) == Drawn{1, 1});
		settled();
	}
	{
		INFO("the frame of the step is read back");
		eye.X += 8.0f;
		const uint64_t token = RequestSceneCapture(stage.Fixture.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(token != 0);
		CHECK(stage.Frames(1) == Drawn{1, 1});
		CHECK(TakeSceneCapture(stage.Fixture.Render, token).has_value());
		settled();
	}
}

TEST_CASE("the sun's wide maps keep the ground until it is another", "[render][shadow][terrain][gpu]") {
	test::GroundWorld world(480, 270);
	world.Recipe().Generator = core::Name("Flat");
	world.Recipe().Enabled = true;
	world.Settings().Horizon = 8000.0f;
	world.AddLayer("Ground", {.Colour = {0.6f, 0.6f, 0.6f}, .Index = 0});
	world.Seen.Camera.FarPlane = 8000.0f;
	world.Seen.CameraFrame = core::CFrame::LookAt({0.0f, 400.0f, 904.0f}, {0.0f, 0.0f, 0.0f});
	auto &renderer = world.Device.Render;
	const auto frames = [&](int count) {
		return DrawnBy(renderer, [&] {
			for (int frame = 0; frame < count; ++frame)
				world.Frame();
		});
	};
	const auto stale = [&] {
		const std::vector<uint8_t> kept = world.Take("sun-kept.bmp");
		RendererAccess::State(renderer)->ForgetSunMaps();
		const std::vector<uint8_t> fresh = world.Take("sun-fresh.bmp");
		REQUIRE(kept.size() == fresh.size());
		size_t apart = 0;
		for (size_t at = 0; at < kept.size(); ++at)
			apart += kept[at] != fresh[at];
		return apart;
	};
	world.Settle();
	REQUIRE(RendererAccess::State(renderer)->Beams.SunCascade.z == 1.0f);
	frames(2);
	CHECK(frames(4) == Drawn{0, 0});

	const std::vector<uint8_t> flat = world.Take("sun-flat.bmp");
	REQUIRE(
		scene::EditTerrain(
			world.Store,
			{.Shape = scene::TerrainBrushShape::Box, .Centre = {0.0, 60.0, 0.0}, .Extent = {110, 120, 110}}
		)
	);
	const Drawn raised = DrawnBy(renderer, [&] { world.Settle(); });
	CHECK(raised.Far > 0);
	CHECK(raised.Middle > 0);
	frames(2);
	CHECK(frames(4) == Drawn{0, 0});
	CHECK(stale() == 0);
	CHECK((world.Take("sun-raised.bmp") != flat));

	// Other chunks come in, and some of the old ones in another size.
	world.Seen.CameraFrame.Position.X += 800.0f;
	const Drawn walked = DrawnBy(renderer, [&] { world.Settle(); });
	CHECK(walked.Far > 0);
	CHECK(walked.Middle > 0);
	frames(2);
	CHECK(frames(4) == Drawn{0, 0});
	CHECK(stale() == 0);
}

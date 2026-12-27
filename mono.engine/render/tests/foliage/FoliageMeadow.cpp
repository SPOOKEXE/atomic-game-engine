#include "../RenderFixture.hpp"
#include "FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.foliagemeadow");

namespace {
	// Plants strewn over a square, one a cell, with a clearing in the middle.
	std::vector<scene::FoliageInstance>
	StrewMeadow(float side, float spacing, float clearing, float low, float high, uint32_t seed) {
		test::FoliageChance chance{seed};
		std::vector<scene::FoliageInstance> plants;
		const int cells = int(side / spacing);
		for (int row = 0; row < cells; ++row)
			for (int column = 0; column < cells; ++column) {
				const float x = (float(column) + chance(0.0f, 1.0f)) * spacing - side * 0.5f;
				const float z = (float(row) + chance(0.0f, 1.0f)) * spacing - side * 0.5f;
				const float turn = chance(0.0f, 2.0f * std::numbers::pi_v<float>), scale = chance(low, high);
				const core::Color3 tint{chance(0.75f, 1.0f), chance(0.85f, 1.0f), chance(0.6f, 1.0f)};
				const float phase = chance(0.0f, 1.0f);
				if (std::hypot(x, z) < clearing) continue;
				core::CFrame frame = core::CFrame::Angles(0.0f, turn, 0.0f);
				frame.Position = {x, 0.0f, z};
				plants.push_back(scene::MakeFoliageInstance(frame, scale, tint, 1.0f, phase));
			}
		return plants;
	}
}

TEST_CASE("a wood and its meadow are a few draws, near and far", "[render][foliage][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("foliage-meadow");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(pipeline, graph));

	scene::RegisterSceneClasses();
	ecs::Store store("foliage-meadow");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Meadow");
	store.Set(field, scene::Transform{});
	const auto species = [&](const char *name, std::initializer_list<test::FoliageShape> levels) {
		const ecs::Entity made = store.CreateInstance(scene::FoliageSpeciesClass(), name);
		store.SetParent(made, field);
		auto &look = *store.GetMutable<scene::FoliageSpecies>(made);
		look.AlphaCutoff = 0.0f;
		look.ImpostorDistance = -1.0f;
		size_t level = 0;
		for (const test::FoliageShape &shape : levels) {
			const core::Name mesh(std::string("foliage-meadow.") + name + std::to_string(level));
			// A crown leans with the square of its height, and its leaves shake.
			assets::MeshData swaying = shape.Mesh;
			for (size_t vertex = 0; vertex < swaying.Vertices.size(); ++vertex) {
				auto &sway = swaying.Attributes[1][vertex];
				const float height = swaying.Vertices[vertex].Position[1];
				sway[0] = 0.01f * height * height, sway[1] = sway[3] >= 0.95f ? 0.02f : 0.0f;
			}
			REQUIRE(device.Render.AddMesh(mesh, swaying));
			look.Meshes[level++] = mesh;
		}
		return made;
	};
	const ecs::Entity oak = species(
		"Oak", {test::FoliageTreeShape(48), test::FoliageTreeShape(48, 3), test::FoliageTreeShape(48, 10)}
	);
	const ecs::Entity grass = species("Grass", {test::FoliageGrassShape(14), test::FoliageGrassShape(6)});
	auto &tuft = *store.GetMutable<scene::FoliageSpecies>(grass);
	tuft.CullDistance = 90.0f;
	tuft.CastShadow = false;
	const auto trees = StrewMeadow(900.0f, 7.0f, 11.0f, 0.8f, 1.9f, 5);
	const auto tufts = StrewMeadow(160.0f, 0.4f, 0.0f, 0.6f, 1.3f, 9);
	REQUIRE(scene::AddFoliage(store, field, core::Name("Oak"), trees));
	REQUIRE(scene::AddFoliage(store, field, core::Name("Grass"), tufts));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);

	scene::DrawInstance ground;
	ground.Source = 1;
	ground.Frame.Position = {0.0f, -0.5f, 0.0f};
	ground.HalfExtent = {600.0f, 0.5f, 600.0f};
	ground.Tint = {0.07f, 0.13f, 0.03f};

	SceneTarget target{1280, 720};
	OverlayImage overlay;
	View view;
	view.World = 51;
	view.WorldName = core::Name("foliage-meadow-world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FarPlane = 4000.0f;
	view.Instances = {&ground, 1};
	view.Foliage = fields;
	view.OverrideLighting = true;
	view.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Compute;
	view.Lighting.Direct = {1.9f, 1.75f, 1.4f};
	view.Lighting.Direction = core::Vector3{-0.62f, -0.55f, -0.35f}.Unit();
	view.Lighting.Ambient = {0.1f, 0.12f, 0.16f};
	view.Lighting.OutdoorAmbient = {0.16f, 0.2f, 0.26f};
	view.Wind = core::Vector3{4.0f, 0.0f, 1.0f};

	const auto &counts = RendererAccess::State(device.Render)->Foliage;
	double seconds = 0.0;
	const auto take = [&](const core::CFrame &eye, const char *name) {
		view.CameraFrame = eye;
		for (int frame = 0; frame < 3; ++frame) {
			device.Render.SetAnimationTime(seconds += 1.0 / 60.0);
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		}
		device.Render.SetAnimationTime(seconds += 1.0 / 60.0);
		if (const char *folder = std::getenv("FOLIAGE_PICTURES"))
			RequestSceneCapture(device.Render, std::filesystem::path(folder) / name, 0);
		const uint64_t token = RequestSceneCapture(device.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		auto taken = TakeSceneCapture(device.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	// Pixels whose green is clearly the most, which only plants and ground are.
	const auto near = take(core::CFrame::LookAt({0.0f, 1.7f, 9.0f}, {3.0f, 1.9f, -20.0f}), "meadow-near.bmp");
	REQUIRE(counts != nullptr);
	CHECK(counts->Counts().ResidentPlants == trees.size() + tufts.size());
	// Every level of both species, whatever the number of plants.
	CHECK(counts->Counts().Draws[size_t(FoliageEye::Camera)] <= 5);
	CHECK(counts->Counts().Candidates[size_t(FoliageEye::SunNear)] > 0);
	const auto far = take(core::CFrame::LookAt({0.0f, 95.0f, 420.0f}, {0.0f, 0.0f, 90.0f}), "meadow-far.bmp");
	CHECK(counts->Counts().Draws[size_t(FoliageEye::Camera)] <= 5);
	CHECK(counts->Counts().Candidates[size_t(FoliageEye::SunFar)] > 0);
	// From far off the wood is still drawn, and no map of the sun is asked for it.
	(void)take(core::CFrame::LookAt({0.0f, 300.0f, 1700.0f}, {0.0f, 0.0f, 0.0f}), "meadow-away.bmp");
	CHECK(counts->Counts().Candidates[size_t(FoliageEye::Camera)] > 0);
	for (const FoliageEye sun : {FoliageEye::SunNear, FoliageEye::SunMiddle, FoliageEye::SunFar})
		CHECK(counts->Counts().Candidates[size_t(sun)] == 0);
	(void)take(core::CFrame::LookAt({0.0f, 7.0f, 46.0f}, {0.0f, 4.0f, -60.0f}), "meadow-middle.bmp");

	// A mirror in the clearing shows the wood behind the camera for as few draws.
	{
		scene::SurfacePane pane;
		pane.Centre = {0.0f, 2.4f, -3.0f};
		pane.Normal = {0.0f, 0.0f, 1.0f};
		pane.First = {5.0f, 0.0f, 0.0f};
		pane.Second = {0.0f, 2.2f, 0.0f};
		const core::CFrame stand = core::CFrame::LookAt({1.5f, 2.2f, 8.0f}, {0.0f, 2.3f, -3.0f});
		const auto eye = scene::ReflectCamera(pane, stand, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.Width = 1280;
		surface.Height = 564;
		scene::DrawInstance mirror;
		mirror.Source = 2;
		mirror.Frame.Position = {0.0f, 2.4f, -3.05f};
		mirror.HalfExtent = {5.0f, 2.2f, 0.05f};
		mirror.Surface = 0;
		const std::array rows{ground, mirror};
		view.Instances = rows;
		view.Surfaces = {&surface, 1};
		(void)take(stand, "meadow-mirror.bmp");
		// The wind moves them, so the mirror is drawn every frame.
		CHECK(counts->Counts().Pictures == 1);
		CHECK(counts->Counts().PictureDraws <= 5);
		// Whole fields are left out here. What of one is out of sight the cull shader drops.
		CHECK(counts->Counts().PictureCandidates > 0);
		view.Instances = {&ground, 1};
		view.Surfaces = {};
	}

	// Without their shadows the far wood is lighter: the sun's far map holds it.
	const auto light = [](const std::vector<uint8_t> &pixels) {
		double total = 0.0;
		for (size_t at = 0; at < pixels.size(); at += 4)
			total += pixels[at + 1];
		return total;
	};
	store.GetMutable<scene::FoliageSpecies>(oak)->CastShadow = false;
	CollectFoliage(store, fields);
	view.Foliage = fields;
	const auto bright =
		take(core::CFrame::LookAt({0.0f, 95.0f, 420.0f}, {0.0f, 0.0f, 90.0f}), "meadow-far-unshadowed.bmp");
	CHECK(light(bright) > light(far) * 1.02);
	CHECK(light(near) > 0.0);
}

// The same turned fields twice, each with two specks kilometres away: first in a field of their
// own, then in the piece's. Its box is then in sight of every eye, so each batch is looked at
// for itself. The sun's maps are fitted to all boxes, which are as wide both times.
TEST_CASE("a field left out by its box takes no plant along that an eye sees", "[render][foliage][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("foliage-left-out");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(pipeline, graph));
	const core::Name crown("foliage-left-out.tree"), tuft("foliage-left-out.grass");
	REQUIRE(device.Render.AddMesh(crown, test::FoliageTreeShape(3).Mesh));
	REQUIRE(device.Render.AddMesh(tuft, test::FoliageGrassShape(1).Mesh));

	scene::RegisterSceneClasses();
	const auto fieldsOf = [&](ecs::Store &store, bool within) {
		test::FoliageChance chance{31};
		for (int piece = 0; piece < 64; ++piece) {
			const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Piece");
			scene::Transform place;
			place.Frame = core::CFrame::Angles(chance(-0.3f, 0.3f), chance(0.0f, 6.28f), 0.0f);
			place.Frame.Position = {float(piece % 8 - 4) * 70.0f, 0.0f, float(piece / 8 - 4) * 70.0f};
			store.Set(field, place);
			const auto species = [&](ecs::Entity owner, const char *name, const core::Name &mesh, float end) {
				const ecs::Entity made = store.CreateInstance(scene::FoliageSpeciesClass(), name);
				store.SetParent(made, owner);
				auto &look = *store.GetMutable<scene::FoliageSpecies>(made);
				look.Meshes[0] = mesh;
				look.AlphaCutoff = 0.0f;
				look.ImpostorDistance = -1.0f;
				look.CullDistance = end;
				look.CastShadow = end != 60.0f || piece % 2 == 0;
			};
			species(field, "Tree", crown, 0.0f);
			species(field, "Grass", tuft, 60.0f);
			// Every third piece has nothing that is seen from far.
			if (piece % 3 != 0)
				REQUIRE(
					scene::AddFoliage(
						store,
						field,
						core::Name("Tree"),
						StrewMeadow(60.0f, 9.0f, 0.0f, 0.4f, 2.5f, 40 + piece)
					)
				);
			REQUIRE(
				scene::AddFoliage(
					store, field, core::Name("Grass"), StrewMeadow(60.0f, 6.0f, 0.0f, 0.5f, 1.5f, 140 + piece)
				)
			);
			ecs::Entity marks = field;
			if (!within) {
				marks = store.CreateInstance(scene::FoliageFieldClass(), "Specks");
				store.Set(marks, place);
			}
			species(marks, "Speck", tuft, 0.01f);
			std::vector<scene::FoliageInstance> corners;
			for (const float side : {-1.0f, 1.0f}) {
				core::CFrame frame;
				frame.Position = core::Vector3{side, side, side} * 9000.0f;
				corners.push_back(scene::MakeFoliageInstance(frame, 1.0f));
			}
			REQUIRE(scene::AddFoliage(store, marks, core::Name("Speck"), corners));
		}
		std::vector<FoliageFieldView> fields;
		CollectFoliage(store, fields);
		return fields;
	};
	ecs::Store plain("foliage-left-out"), marked("foliage-left-out-marked");
	const std::array<std::vector<FoliageFieldView>, 2> sets{fieldsOf(plain, false), fieldsOf(marked, true)};

	SceneTarget target{64, 36};
	OverlayImage overlay;
	View view;
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FarPlane = 700.0f;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	view.Lighting.Direction = core::Vector3{-0.62f, -0.35f, -0.35f}.Unit();
	view.Wind = {4.0f, 0.0f, 1.0f};
	const auto &counts = RendererAccess::State(device.Render)->Foliage;
	// The camera, the sun's three maps, and the batches and draws of all.
	using Asked = std::array<uint32_t, 2 * size_t(FoliageEye::Count) + 1>;
	const auto ask = [&](size_t set) {
		view.World = 91 + set;
		view.WorldName = core::Name(set == 0 ? "foliage-left-out-plain" : "foliage-left-out-marked");
		view.Foliage = sets[set];
		REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		const FoliageCounts &last = counts->Counts();
		Asked asked{};
		std::ranges::copy(last.Candidates, asked.begin());
		std::ranges::copy(last.Draws, asked.begin() + last.Candidates.size());
		asked.back() = last.Batches;
		return asked;
	};
	uint32_t most = 0, least = ~0u;
	for (const auto projection :
		 {scene::CameraProjection::Perspective, scene::CameraProjection::Orthographic}) {
		view.Camera.Projection = projection;
		view.Camera.OrthographicSize = 60.0f;
		view.Camera.ObliqueDistance = 90.0f;
		for (int turn = 0; turn < 12; ++turn) {
			const float angle = float(turn) * 0.83f, away = float(turn % 6) * 80.0f;
			const core::Vector3 eye{
				std::sin(angle) * away, 2.0f + float(turn % 4) * 25.0f, std::cos(angle) * away
			};
			const core::Vector3 way{std::cos(angle * 3.0f), -0.1f * float(turn % 5), std::sin(angle * 3.0f)};
			view.CameraFrame = core::CFrame::LookAt(eye, eye + way);
			CAPTURE(int(projection), turn);
			const Asked seen = ask(0);
			CHECK(seen == ask(1));
			most = std::max(most, seen[0]);
			least = std::min(least, seen[0]);
		}
	}
	// The eyes were not all in the middle of everything, nor all outside.
	CHECK(most > 2 * least);
}

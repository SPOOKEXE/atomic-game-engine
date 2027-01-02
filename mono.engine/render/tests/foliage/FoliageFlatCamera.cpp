#include "../RenderFixture.hpp"
#include "FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <numbers>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.foliageflatcamera");

namespace {
	// The share of pixels a channel of which differs by more than `least`.
	double FlatViewsApart(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int least) {
		REQUIRE(a.size() == b.size());
		size_t count = 0;
		for (size_t at = 0; at < a.size(); at += 4) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(int(a[at + channel]) - int(b[at + channel])));
			count += most > least ? 1 : 0;
		}
		return double(count) / double(a.size() / 4);
	}
}

// Each level has a colour of its own, so a plant drawn as another level shows.
TEST_CASE("under a flat camera only the size on the screen picks a plant's level", "[render][foliage][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("foliage-flat");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(pipeline, graph));

	scene::RegisterSceneClasses();
	ecs::Store store("foliage-flat");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity tree = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(tree, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(tree);
		look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
		look.LodDistances = {16.0f, 22.0f, 0.0f};
		look.ImpostorDistance = 30.0f;
		look.CullDistance = 42.0f;
		constexpr std::array<int, 3> KEEP{1, 3, 10};
		constexpr std::array<std::array<float, 3>, 3> COLOURS{{{1, 1, 1}, {4, 0.7f, 0.3f}, {0.5f, 0.5f, 6}}};
		for (size_t level = 0; level < KEEP.size(); ++level) {
			assets::MeshData mesh = test::FoliageTreeShape(48, KEEP[level]).Mesh;
			for (auto &colour : mesh.Attributes[0])
				for (size_t channel = 0; channel < 3; ++channel)
					colour[channel] = std::min(colour[channel] * COLOURS[level][channel], 1.0f);
			look.Meshes[level] = core::Name("foliage-flat.tree" + std::to_string(level));
			REQUIRE(device.Render.AddMesh(look.Meshes[level], mesh));
		}
	}
	// From too large for the second level to too small to be drawn, in every row.
	std::vector<scene::FoliageInstance> plants;
	test::FoliageChance chance{23};
	for (int row = -3; row <= 3; ++row)
		for (int column = -3; column <= 3; ++column) {
			core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
			frame.Position = {float(column) * 5.5f, 0.0f, float(row) * 6.0f};
			plants.push_back(
				scene::MakeFoliageInstance(frame, 0.35f + 0.175f * float((column + row + 9) % 7))
			);
		}
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);

	scene::DrawInstance ground;
	ground.Source = 1;
	ground.Frame.Position = {0.0f, -0.5f, 0.0f};
	ground.HalfExtent = {60.0f, 0.5f, 60.0f};
	ground.Tint = {0.5f, 0.48f, 0.42f};

	SceneTarget target{640, 400};
	OverlayImage overlay;
	View view;
	view.World = 77;
	view.WorldName = core::Name("foliage-flat-world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Instances = {&ground, 1};
	view.Foliage = fields;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.9f, 1.75f, 1.4f};
	view.Lighting.Direction = core::Vector3{-0.62f, -0.55f, -0.35f}.Unit();
	view.Lighting.Ambient = {0.25f, 0.27f, 0.3f};
	view.Camera.FarPlane = 4000.0f;

	const auto frames = [&](int count) {
		for (int frame = 0; frame < count; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
	};
	const auto take = [&](const std::string &name) {
		frames(3);
		if (const char *folder = std::getenv("FOLIAGE_PICTURES"))
			RequestSceneCapture(device.Render, std::filesystem::path(folder) / (name + ".bmp"), 0);
		const uint64_t token = RequestSceneCapture(device.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		auto taken = TakeSceneCapture(device.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	// The same patch of ground from each distance.
	const core::Vector3 back = core::Vector3{0.0f, 0.75f, 1.0f}.Unit();
	const auto stand = [&](float distance) {
		view.CameraFrame = core::CFrame::LookAt(back * distance, {});
		view.Camera.ObliqueDistance = distance;
	};

	// The impostor is baked over some frames, once a view may need it.
	stand(40.0f);
	frames(2);
	const RendererAccess::Impl &state = *RendererAccess::State(device.Render);
	for (int tries = 0; tries < 900 && state.Impostors->WorkSignature() != 0; ++tries) {
		frames(1);
		SDL_Delay(1);
	}
	(void)take("perspective-near");
	REQUIRE(state.Foliage->Counts().Impostors == 1);
	stand(20.0f);
	(void)take("perspective-close");

	for (const auto projection : {scene::CameraProjection::Orthographic, scene::CameraProjection::Oblique}) {
		const std::string mode(scene::Describe(projection));
		INFO(mode);
		view.Camera.Projection = projection;
		view.Camera.OrthographicSize = 24.0f;
		std::array<std::vector<uint8_t>, 3> seen;
		constexpr std::array<int, 3> DISTANCES{50, 300, 2000};
		for (size_t at = 0; at < DISTANCES.size(); ++at) {
			stand(float(DISTANCES[at]));
			seen[at] = take(mode + "-" + std::to_string(DISTANCES[at]));
		}
		CHECK(FlatViewsApart(seen[0], seen[1], 12) < 0.004);
		CHECK(FlatViewsApart(seen[0], seen[2], 12) < 0.004);

		// Four times as small, every plant is past where the species ends.
		view.Foliage = {};
		view.Camera.OrthographicSize = 96.0f;
		const auto bare = take(mode + "-bare");
		view.Foliage = fields;
		CHECK(FlatViewsApart(bare, take(mode + "-small"), 2) == 0.0);
	}
}

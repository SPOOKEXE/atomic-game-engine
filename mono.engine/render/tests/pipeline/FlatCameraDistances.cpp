#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.flatcameradistances")
TEST_DEPENDS("engine.scene.activecamera")

// A picture 24 metres high is what a lens of 70 degrees sees from 17.1 metres, and
// everything here changes at 18.5. Three things side by side: a box that hides, a panel
// whose second level is another shape, and a ball that turns coarse.
TEST_CASE(
	"where a flat camera stands changes no distance a part is drawn by", "[render][gpu][view-modes][.]"
) {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("flat-distances");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(pipeline, graph));

	constexpr float CHANGES = 18.5f;
	const core::Name cube(assets::BuiltinName(assets::BuiltinMesh::Cube));
	const core::Name sphere(assets::BuiltinName(assets::BuiltinMesh::Sphere));
	std::vector<scene::DrawInstance> rows(3);
	rows[0].Source = 1;
	rows[0].Frame.Position = {0.0f, 0.0f, -4.0f};
	rows[0].HalfExtent = {40.0f, 40.0f, 0.5f};
	rows[0].Tint = {0.5f, 0.5f, 0.5f};
	rows[1].Source = 2;
	rows[1].Mesh = cube;
	rows[1].Frame.Position = {-12.0f, 0.0f, 0.0f};
	rows[1].HalfExtent = {3.0f, 3.0f, 0.5f};
	rows[1].Tint = {0.9f, 0.1f, 0.1f};
	rows[1].LodHideDistance = CHANGES;
	rows[2] = rows[1];
	rows[2].Source = 3;
	rows[2].Frame.Position.X = 0.0f;
	rows[2].Tint = {0.1f, 0.8f, 0.1f};
	rows[2].LodHideDistance = 0.0f;
	rows[2].LodStrategyMode = scene::LodStrategy::Authored;
	rows[2].LodLevels = 2;
	rows[2].LodMeshes[0] = sphere;
	rows[2].LodTargetQuadArea = 0.001f;
	device.Render.SetMeshLodDefaults({CHANGES, 60.0f, 120.0f}, true);

	// A body turns coarse forty of its radii away.
	GpuBodyFieldView field;
	field.Source = ecs::Entity{9};
	field.DefinitionRevision = 1;
	field.Field.MaxBodies = 64;
	field.Field.HalfExtent = {20.0f, 20.0f, 20.0f};
	field.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Sphere;
	field.Field.Shapes[0].HalfExtent = core::Vector3{1.0f, 1.0f, 1.0f} * (CHANGES / 40.0f);
	field.Field.Shapes[0].Colour = {0.1f, 0.2f, 0.9f};
	scene::GpuBodyCommand command;
	command.Count = 1;
	command.Sequence = field.Field.NextCommand++;
	command.Frame.Position = {12.0f, 0.0f, 0.0f};
	field.Field.Commands.push_back(command);

	SceneTarget target{960, 600};
	OverlayImage overlay;
	View view;
	view.World = 9450;
	view.WorldName = core::Name("flat-distances");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Instances = rows;
	view.Bodies = {&field, 1};
	view.ParticleDelta = GPU_BODY_STEP_SECONDS;
	view.Camera.FarPlane = 4000.0f;
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.2f, 1.1f, 1.0f};
	view.Lighting.Direction = core::Vector3{-0.3f, -0.4f, -1.0f}.Unit();
	view.Lighting.Ambient = {0.3f, 0.3f, 0.3f};

	const auto take = [&](const std::string &name, float distance) {
		// Off the middles of the pixels, where rounding alone would move an edge.
		view.CameraFrame.Position = {0.013f, 0.009f, distance};
		view.Camera.ObliqueDistance = distance;
		view.Damage.Scene = true;
		for (int frame = 0; frame < 6; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		if (const char *folder = std::getenv("FLAT_CAMERA_PICTURES"))
			RequestSceneCapture(device.Render, std::filesystem::path(folder) / (name + ".bmp"), 0);
		const uint64_t token = RequestSceneCapture(device.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		auto taken = TakeSceneCapture(device.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	// Changed pixels in each third of the picture: the box, the panel and the ball.
	const auto apart = [&](const std::vector<uint8_t> &a, const std::vector<uint8_t> &b) {
		REQUIRE(a.size() == b.size());
		std::array<size_t, 3> count{};
		for (size_t pixel = 0; pixel < a.size() / 4; ++pixel) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(int(a[pixel * 4 + channel]) - int(b[pixel * 4 + channel])));
			count[pixel % target.Width * 3 / target.Width] += most > 12 ? 1 : 0;
		}
		return count;
	};

	// Kept for comparing two builds: through a lens nothing here may change by a pixel.
	view.Camera.FieldOfViewRadians = 1.4f;
	(void)take("distances-perspective-17", 17.0f);
	(void)take("distances-perspective-20", 20.0f);

	for (const auto projection : {scene::CameraProjection::Orthographic, scene::CameraProjection::Oblique}) {
		const std::string mode(scene::Describe(projection));
		view.Camera.Projection = projection;
		view.Camera.OrthographicSize = 24.0f;
		const auto close = take("distances-" + mode + "-50", 50.0f);
		const auto away = take("distances-" + mode + "-2000", 2000.0f);
		const auto moved = apart(close, away);
		INFO(mode << ": box " << moved[0] << ", panel " << moved[1] << ", ball " << moved[2]);
		CHECK(moved[0] < 5);
		CHECK(moved[1] < 5);
		CHECK(moved[2] < 5);
		// Zoomed out past the change all three do change, so the test can see them.
		view.Camera.OrthographicSize = 27.0f;
		const auto wide = take("distances-" + mode + "-wide", 50.0f);
		device.Render.SetMeshLodDefaults({60.0f, 80.0f, 120.0f}, true);
		rows[1].LodHideDistance = 60.0f;
		view.Damage.Objects = true;
		const auto kept = apart(wide, take("distances-" + mode + "-kept", 50.0f));
		CHECK(kept[0] > 1000);
		CHECK(kept[1] > 1000);
		device.Render.SetMeshLodDefaults({CHANGES, 60.0f, 120.0f}, true);
		rows[1].LodHideDistance = CHANGES;
		view.Damage.Objects = true;
	}
}

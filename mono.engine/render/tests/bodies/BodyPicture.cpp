#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.bodypicture");

namespace {
	struct Pictures {
		test::FixtureDevice Device;
		core::Name Pipeline{"body-picture"};
		SceneTarget Target{320, 240};
		OverlayImage Overlay;

		Pictures() {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(Pipeline, graph));
		}

		View Look() {
			View view;
			view.World = 21;
			view.WorldName = core::Name("body-picture-world");
			view.Pipeline = Pipeline;
			view.Target = &Target;
			view.CameraFrame = core::CFrame::LookAt({0.0f, 5.0f, 9.0f}, {0.0f, 0.5f, 0.0f});
			return view;
		}

		// The picture after `frames` frames, and in `BODY_PICTURES` when set.
		std::vector<uint8_t> Take(View view, uint32_t frames, const char *name) {
			const uint64_t token = [&] {
				for (uint32_t frame = 0; frame + 1 < frames; ++frame)
					REQUIRE(Device.Render.Render({&view, 1}, Overlay, nullptr, false).Submitted);
				if (const char *folder = std::getenv("BODY_PICTURES"))
					RequestSceneCapture(Device.Render, std::filesystem::path(folder) / name, 0);
				return RequestSceneCapture(Device.Render, SceneCaptureRequest{.ViewSlot = 0});
			}();
			REQUIRE(Device.Render.Render({&view, 1}, Overlay, nullptr, true).Submitted);
			auto taken = TakeSceneCapture(Device.Render, token);
			REQUIRE(taken);
			return std::move(taken->Pixels);
		}
	};

	// Pixels whose channels differ by more than `least`.
	size_t Differing(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int least) {
		REQUIRE(a.size() == b.size());
		size_t count = 0;
		for (size_t pixel = 0; pixel + 3 < a.size(); pixel += 4) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(int(a[pixel + channel]) - int(b[pixel + channel])));
			count += most > least ? 1 : 0;
		}
		return count;
	}
}

TEST_CASE("device bodies are drawn, shaded and shadowed as parts are", "[render][bodies][gpu]") {
	Pictures pictures;
	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {8.0f, 0.5f, 8.0f};

	// The same ball and the same box, once as parts and once as bodies.
	// The pebble is too small to hide anything, so the occlusion cull runs too.
	scene::DrawInstance pebble;
	pebble.Source = 4;
	pebble.Frame.Position = {0.0f, 0.1f, 4.0f};
	pebble.HalfExtent = {0.05f, 0.05f, 0.05f};
	std::vector<scene::DrawInstance> parts{floor, pebble, floor, floor};
	parts[2].Source = 2;
	parts[2].Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Sphere));
	parts[2].Frame.Position = {-1.5f, 1.5f, 0.0f};
	parts[2].HalfExtent = {1.0f, 1.0f, 1.0f};
	parts[2].Tint = {0.8f, 0.1f, 0.1f};
	parts[3].Source = 3;
	parts[3].Frame.Position = {1.5f, 1.5f, 0.0f};
	parts[3].HalfExtent = {0.5f, 1.0f, 0.75f};
	parts[3].Tint = {0.1f, 0.2f, 0.8f};

	GpuBodyFieldView field;
	field.Source = ecs::Entity{9};
	field.DefinitionRevision = 1;
	field.Field.MaxBodies = 64;
	field.Field.HalfExtent = {8.0f, 8.0f, 8.0f};
	for (size_t shape = 0; shape < 2; ++shape) {
		const scene::DrawInstance &part = parts[shape + 2];
		field.Field.Shapes[shape].Kind =
			shape == 0 ? scene::GpuBodyShapeKind::Sphere : scene::GpuBodyShapeKind::Box;
		field.Field.Shapes[shape].HalfExtent = part.HalfExtent;
		field.Field.Shapes[shape].Colour = part.Tint;
		scene::GpuBodyCommand command;
		command.Count = 1;
		command.Sequence = field.Field.NextCommand++;
		command.Shape = uint8_t(shape);
		command.Frame = part.Frame;
		field.Field.Commands.push_back(command);
	}

	View view = pictures.Look();
	view.ParticleDelta = GPU_BODY_STEP_SECONDS;
	view.Instances = std::span(parts).first(2);
	const auto bare = pictures.Take(view, 3, "bare.bmp");
	view.Instances = parts;
	const auto asParts = pictures.Take(view, 3, "parts.bmp");
	view.Instances = std::span(parts).first(2);
	view.Bodies = {&field, 1};
	const auto asBodies = pictures.Take(view, 8, "bodies.bmp");
	const size_t seen = Differing(bare, asParts, 12);
	CHECK(seen > 2000);
	CHECK(Differing(bare, asBodies, 12) > seen * 95 / 100);
	// The balls' outlines differ by their facets.
	CHECK(Differing(asParts, asBodies, 24) < seen / 50);

	// A retained picture is drawn again while they may move, and kept once they
	// sleep.
	Renderer &renderer = pictures.Device.Render;
	CHECK(renderer.TextureAnimationSignature(1.0) != renderer.TextureAnimationSignature(2.0));
	(void)pictures.Take(view, 60, "asleep.bmp");
	CHECK(renderer.TextureAnimationSignature(1.0) == renderer.TextureAnimationSignature(2.0));
	// And a world that has no such field any more draws none.
	view.Bodies = {};
	CHECK(Differing(bare, pictures.Take(view, 2, "gone.bmp"), 12) == 0);
}

TEST_CASE("a world's body fields reach its view, copied again only when asked for more", "[render][bodies]") {
	scene::RegisterSceneClasses();
	ecs::Store store("body-fields");
	store.SetResource(scene::Gravity{{0.0f, -3.0f, 0.0f}});
	const auto place = [&](const char *name, core::Vector3 at) {
		const ecs::Entity made = store.CreateInstance(ecs::Classes::Find(core::Name("GpuBodyField")), name);
		store.Set(made, scene::Transform{core::CFrame(at)});
		return made;
	};
	const ecs::Entity first = place("First", {1.0f, 0.0f, 0.0f}),
					  second = place("Second", {2.0f, 0.0f, 0.0f});
	std::vector<GpuBodyFieldView> fields;
	CollectGpuBodyFields(store, fields);
	REQUIRE(fields.size() == 2);
	CHECK(fields[0].Source == first);
	CHECK(fields[1].Frame.Position == core::Vector3{2.0f, 0.0f, 0.0f});
	CHECK(fields[1].Gravity == core::Vector3{0.0f, -3.0f, 0.0f});

	View view;
	view.WorldName = core::Name("body-fields");
	const auto signature = [&] {
		view.Bodies = fields;
		return ScenePresentationSignature(view, {});
	};
	const uint64_t still = signature();
	const uint64_t revision = fields[0].DefinitionRevision;
	fields[0].Field.Friction = 0.123f;
	CollectGpuBodyFields(store, fields);
	CHECK(fields[0].DefinitionRevision == revision);
	CHECK(fields[0].Field.Friction == 0.123f);
	CHECK(signature() == still);

	scene::GpuBodyShape ball;
	ball.Kind = scene::GpuBodyShapeKind::Sphere;
	REQUIRE(scene::SetGpuBodyShape(store, second, 0, ball));
	scene::GpuBodyCommand burst;
	burst.Count = 8;
	REQUIRE(scene::BurstGpuBodies(store, second, burst));
	CollectGpuBodyFields(store, fields);
	CHECK(fields[0].DefinitionRevision != revision);
	CHECK(fields[0].Field.Friction != 0.123f);
	CHECK(fields[1].Field.Commands.size() == 1);
	CHECK(signature() != still);

	auto off = *store.Get<scene::GpuBodyField>(first);
	off.Enabled = false;
	store.Set(first, off);
	CollectGpuBodyFields(store, fields);
	REQUIRE(fields.size() == 1);
	CHECK(fields[0].Source == second);
}

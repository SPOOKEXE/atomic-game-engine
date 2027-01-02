// Drawing a scene small and building it back up (R07): what finding the moved rows
// costs the CPU, what each upscaling method costs the device, and what the motion of
// device bodies does. Run with `just bench suite.engine.render.bench.upscale`.

#include "FrameDevice.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/testing/Bench.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

TEST_SUITE_ID("engine.render.bench.upscale")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using engine::render::bench::Gpu;
	using engine::testing::Consume;

	constexpr uint32_t ROWS = 100'000;

	// A view's rows, one in `every` of which moved since the frame before.
	void FindMoved(uint32_t every) {
		static std::vector<GpuInstance> rows(ROWS);
		static std::unordered_map<uint32_t, RowMotion> motions;
		RowMotion &motion = motions[every];
		if (every != 0)
			for (uint32_t row = 0; row < ROWS; row += every)
				rows[row].Position.x += 0.01f;
		motion.Begin(true);
		InstanceKey key{.World = core::Name("bench"), .Source = 0, .Variant = 0, .Fallback = 0};
		for (uint32_t row = 0; row < ROWS; ++row) {
			key.Source = row + 1;
			motion.Visit(row, key, rows[row], UINT32_MAX, 0, {});
		}
		motion.End({});
		Consume(motion.Words().data());
	}

	// The default frame, its scene drawn at `scale` and enlarged by `method`.
	std::string Upscaled(const std::string &method, const std::string &scale) {
		std::string text = graph::Write(graph::DefaultPbrDocument());
		const size_t post = text.find("node \"post\"");
		const std::string drawn = "reads \"wormholed\" \"colour\"";
		text.replace(text.find(drawn, post), drawn.size(), "reads \"upscaled\" \"colour\"");
		text.insert(
			post,
			"node \"temporal\" \"composite\" view\nset \"graph\" \"engine.upscale\"\n"
			"reads \"wormholed\" \"colour\"\nreads \"volume-lit\" \"opaque\"\nreads \"depth\"\n"
			"reads \"ordered-entities\"\nreads \"lod-instances\"\nwrites \"upscaled\" \"result\"\n"
		);
		return text + "set \"method\" \"" + method + "\" \"upscale\"\nset \"scale\" \"" + scale +
			   "\" \"upscale\"\n";
	}
}

BENCH("RowMotion · 100,000 rows, none moved", 1) {
	FindMoved(0);
}

BENCH("RowMotion · 100,000 rows, one in a hundred moved", 1) {
	FindMoved(100);
}

BENCH("RowMotion · 100,000 rows, all moved", 1) {
	FindMoved(1);
}

BENCH("Frame · 1280x720 drawn at full size", 1) {
	Gpu().Frames({"velocity", "upscale"}, "full size", graph::Write(graph::DefaultPbrDocument()), 1);
}

BENCH("Frame · 1280x720 from half, temporal", 1) {
	Gpu().Frames({"velocity", "upscale"}, "temporal", Upscaled("temporal", "0.5"), 1);
}

BENCH("Frame · 1280x720 from half, fsr1", 1) {
	Gpu().Frames({"velocity", "upscale"}, "fsr1", Upscaled("fsr1", "0.5"), 1);
}

BENCH("Frame · 1280x720 from half, fsr2", 1) {
	Gpu().Frames({"velocity", "upscale"}, "fsr2", Upscaled("fsr2", "0.5"), 1);
}

BENCH("Frame · 1280x720 from half, neural", 1) {
	Gpu().Frames({"velocity", "upscale"}, "neural", Upscaled("neural", "0.5"), 1);
}

// The bodies drift on their own. Standing still they have no motion to draw, so the
// difference is what their motion costs.
BENCH("Frame · 1280x720 temporal, 20,000 device bodies", 1) {
	static bench::Device device;
	static GpuBodyFieldView field;
	if (field.DefinitionRevision == 0) {
		field.Source = ecs::Entity{9000};
		field.DefinitionRevision = 1;
		field.Field.MaxBodies = 20'000;
		field.Field.HalfExtent = {200.0f, 60.0f, 200.0f};
		field.Field.LinearDamping = field.Field.AngularDamping = 0.0f;
		field.Field.CanSleep = field.Field.CollideWithWorld = false;
		field.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Box;
		field.Field.Shapes[0].HalfExtent = {0.15f, 0.15f, 0.15f};
		scene::GpuBodyCommand burst;
		burst.Count = 20'000;
		burst.Sequence = field.Field.NextCommand++;
		burst.Frame.Position = {0.0f, 12.0f, 0.0f};
		burst.Region = {60.0f, 10.0f, 40.0f};
		burst.Velocity = {0.5f, 0.0f, 0.0f};
		burst.AngularVelocity = {0.0f, 1.0f, 0.0f};
		field.Field.Commands.push_back(burst);
		device.Seen.Bodies = {&field, 1};
		device.Step = [](bench::Device &) {};
	}
	device.Seen.ParticleDelta = GPU_BODY_STEP_SECONDS;
	device.Frames({"velocity", "opaque"}, "bodies in flight", Upscaled("temporal", "1"), 1);
	device.Seen.ParticleDelta = 0.0f;
	device.Frames({"velocity", "opaque"}, "bodies held still", Upscaled("temporal", "1"), 1);
}

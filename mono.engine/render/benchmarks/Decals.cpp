// What projected decals cost a view: the CPU that culls, sorts and records them and
// the device time of the pass, from none to a full pool of stamps in sight.
//
// `MONO_DECAL_REPORT=1` prints one line per case.
#include <engine/assets/Builtin.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.render.bench.decals")

namespace {
	using namespace engine;
	constexpr uint32_t FRAMES = 32;
	constexpr uint32_t WARM_FRAMES = 8;
	constexpr uint32_t PARTS = 2'000;
	const core::Name PART_MESH("decal-bench-cube");

	// A wall of parts seen square on, with marks scattered over it.
	struct Scene {
		std::vector<scene::DrawInstance> Parts;
		effects::DecalFrame Decals;
		render::View View;

		// @param tracked Whether each mark paints one part alone, which costs the
		//                receiver mask.
		Scene(uint32_t marks, bool tracked) {
			for (uint32_t index = 0; index < PARTS; ++index) {
				scene::DrawInstance part;
				part.Source = index + 1;
				part.Mesh = PART_MESH;
				part.Frame.Position = {float(index % 50) - 24.5f, float(index / 50) - 19.5f, 0};
				part.HalfExtent = {0.49f, 0.49f, 0.5f};
				Parts.push_back(part);
			}
			for (uint32_t index = 0; index < marks; ++index) {
				// A sunflower's spacing: even, and never in rows.
				const float turn = float(index) * 2.39996323f;
				const float reach = std::sqrt((float(index) + 0.5f) / float(marks)) * 18.0f;
				effects::DecalInstance mark;
				mark.Frame = core::CFrame::Angles(0, 3.14159265f, 0);
				mark.Frame.Position = {reach * std::cos(turn), reach * std::sin(turn), 0.5f};
				mark.HalfExtent = {0.35f, 0.35f, 0.25f};
				mark.Colour = {0.1f, 0.1f, 0.1f};
				mark.SurfaceWeight = 1.0f;
				mark.Shape = effects::DecalShape::Ellipse;
				if (tracked) {
					mark.Receivers = effects::DecalReceivers::ParentOnly;
					// The part under it, as a stamp on a hit part has.
					mark.Owner = uint64_t(std::floor(mark.Frame.Position.Y + 20.0f)) * 50 +
								 uint64_t(std::floor(mark.Frame.Position.X + 25.0f)) + 1;
				}
				Decals.Instances.push_back(mark);
			}
			Decals.Revision = marks == 0 ? 0 : 1;
			View.CameraFrame.Position = {0, 0, 40};
			View.Instances = Parts;
			View.Decals = &Decals;
		}
	};

	void Measure(uint32_t marks, bool tracked = false) {
		if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
		struct Restore {
			bool Profiling = core::FrameGraph::IsEnabled();
			~Restore() {
				core::FrameGraph::SetEnabled(Profiling);
				SDL_QuitSubSystem(SDL_INIT_VIDEO);
			}
		} restore;
		core::FrameGraph::SetEnabled(true);
		render::Renderer renderer;
		if (!renderer.Initialise(nullptr)) throw std::runtime_error("decal renderer unavailable");
		renderer.SetProfiling(render::ProfilingTier::Full);
		const core::Name pipeline("decal-bench");
		graph::RenderGraph graph;
		core::Name offender;
		if (graph::Build(graph::DefaultPbrDocument(), graph, offender) != graph::PipelineDocumentStatus::Ok ||
			!renderer.SetPipeline(pipeline, graph) ||
			!renderer.AddMesh(PART_MESH, assets::MakeBuiltin(assets::BuiltinMesh::Cube)))
			throw std::runtime_error("decal bench scene refused");
		auto *const device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		render::SceneTarget target{1280, 720};
		render::OverlayImage overlay;
		Scene scene(marks, tracked);
		scene.View.Target = &target;
		scene.View.Pipeline = pipeline;
		scene.View.Damage.Scene = true;
		static const core::Name PASS("decals");
		render::RenderPassTimes times(renderer);
		render::RenderCounterReader work(renderer);
		double cpu = 0, gpu = 0;
		uint32_t reads = 0, painted = 0;
		for (uint32_t frame = 0; frame < WARM_FRAMES + FRAMES; ++frame) {
			// A new camera each frame, so nothing is kept from the last one.
			scene.View.CameraFrame.Position.X = (frame & 1u) != 0 ? 0.01f : 0.0f;
			if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
			core::FrameGraph::BeginFrame();
			const auto result = renderer.Render(std::span(&scene.View, 1), overlay, nullptr, false);
			core::FrameGraph::EndFrame();
			if (!result.Submitted) throw std::runtime_error("decal submission failed");
			const bool timed = times.Update();
			if (frame < WARM_FRAMES) {
				work.Reset();
				continue;
			}
			for (const auto &span : core::FrameGraph::Spans())
				if (span.Name == std::string_view("decals")) cpu += span.Milliseconds;
			if (timed) {
				gpu += times.Gpu(PASS);
				++reads;
			}
			painted = static_cast<uint32_t>(work[render::RenderCounter::DecalsDrawn]);
		}
		if (std::getenv("MONO_DECAL_REPORT") != nullptr)
			std::cout << "decal-report marks=" << marks << " drawn=" << painted / FRAMES
					  << " tracked=" << tracked << " parts=" << PARTS
					  << " extent=1280x720 cpu_us=" << cpu * 1000 / FRAMES
					  << " gpu_us=" << (reads == 0 ? 0 : gpu * 1000 / reads) << " gpu_reads=" << reads
					  << '\n';
		testing::Consume(marks);
		renderer.Shutdown();
	}
}

BENCH("Projected decals | none", FRAMES) {
	Measure(0);
}
BENCH("Projected decals | 256 marks", FRAMES) {
	Measure(256);
}
BENCH("Projected decals | 1,024 marks", FRAMES) {
	Measure(1'024);
}
BENCH("Projected decals | 1,024 marks, each on one part", FRAMES) {
	Measure(1'024, true);
}

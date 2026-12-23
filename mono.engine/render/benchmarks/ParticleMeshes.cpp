// What mesh particles cost a view: the CPU that culls and records them, and the
// device time of the surface pass, against the same emitters drawing pictures.
//
// `MONO_PARTICLE_MESH_REPORT=1` prints one line per case.
#include <engine/assets/Builtin.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Bench.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.render.bench.particle_meshes")

namespace {
	using namespace engine;
	constexpr uint32_t FRAMES = 32;
	constexpr uint32_t WARM_FRAMES = 40;
	constexpr float STEP = 1.0f / 60.0f;
	const core::Name SOLID("particle-mesh-bench-cube");

	enum class Kind { Picture, Solid, Shaded };

	// A wall of emitters seen square on, each with a puff of ten particles.
	struct Scene {
		ecs::Store Store{"particle-mesh-bench"};
		render::ParticleFrame Particles;
		render::View View;

		Scene(uint32_t emitters, Kind kind) {
			effects::RegisterEffectClasses();
			effects::InstallParticles(Store, 1u << 18, 1u << 18);
			Store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
			const auto type = ecs::Classes::Find(core::Name("ParticleEmitter"));
			for (uint32_t index = 0; index < emitters; ++index) {
				scene::PartDesc part;
				part.Simulated = false;
				part.Size = {0.2f, 0.2f, 0.2f};
				part.Frame.Position = {float(index % 50) - 24.5f, float(index / 50) - 19.5f, 0};
				const ecs::Entity host = scene::MakePart(Store, part);
				const ecs::Entity emitter = Store.CreateInstance(type);
				if (!Store.SetParent(emitter, host)) throw std::runtime_error("emitter refused");
				auto &settings = *Store.GetMutable<effects::ParticleEmitter>(emitter);
				settings.Rate = 20.0f;
				settings.Lifetime = core::NumberRange{0.5f, 0.5f};
				settings.Speed = core::NumberRange{0.5f, 1.0f};
				settings.SpreadAngle = {180.0f, 180.0f};
				settings.Size = core::NumberSequence{0.2f};
				if (kind == Kind::Picture) continue;
				effects::ParticleMesh mesh;
				mesh.Mesh = SOLID;
				mesh.CastShadow = kind == Kind::Shaded;
				Store.Set(emitter, mesh);
			}
			View.World = 9;
			View.WorldName = core::Name("particle-mesh-bench");
			View.CameraFrame.Position = {0, 0, 32};
			View.Camera.FarPlane = 100;
			View.Camera.FieldOfViewRadians = 1.2f;
		}

		void Step() {
			scene::ResolveAttachments(Store);
			effects::RefreshEmitters(Store);
			(void)effects::StepParticles(Store, STEP);
			Store.ClearChanges();
			render::CollectParticleBatches(Store, Particles);
			View.Particles = Particles.Batches;
			View.ParticleRevision = Particles.Revision;
			View.ParticleLayoutRevision = Particles.LayoutRevision;
			View.ParticleResidentRevision = Particles.ResidentRevision;
			View.ParticleBlocks = Particles.BlockCount;
			View.ParticlePool = Particles.Pool;
			View.ParticleOrigin = Particles.Origin;
			View.ParticleDelta = STEP;
		}
	};

	void Measure(uint32_t emitters, Kind kind) {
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
		if (!renderer.Initialise(nullptr)) throw std::runtime_error("particle renderer unavailable");
		renderer.SetProfiling(render::ProfilingTier::Full);
		const core::Name pipeline("particle-mesh-bench");
		graph::RenderGraph graph;
		core::Name offender;
		if (graph::Build(graph::DefaultPbrDocument(), graph, offender) != graph::PipelineDocumentStatus::Ok ||
			!renderer.SetPipeline(pipeline, graph) ||
			!renderer.AddMesh(SOLID, assets::MakeBuiltin(assets::BuiltinMesh::Cube)))
			throw std::runtime_error("particle mesh bench scene refused");
		auto *const device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		render::SceneTarget target{1280, 720};
		render::OverlayImage overlay;
		Scene scene(emitters, kind);
		scene.View.Target = &target;
		scene.View.Pipeline = pipeline;
		scene.View.Damage.Scene = true;
		static const core::Name PASS("particle-meshes");
		render::RenderPassTimes times(renderer);
		double cpu = 0, gpu = 0;
		uint32_t reads = 0;
		uint64_t draws = 0, drawn = 0;
		for (uint32_t frame = 0; frame < WARM_FRAMES + FRAMES; ++frame) {
			scene.Step();
			if (!SDL_WaitForGPUIdle(device)) throw std::runtime_error(SDL_GetError());
			core::FrameGraph::BeginFrame();
			const auto result = renderer.Render(std::span(&scene.View, 1), overlay, nullptr, false);
			core::FrameGraph::EndFrame();
			if (!result.Submitted) throw std::runtime_error("particle submission failed");
			const bool timed = times.Update();
			if (frame < WARM_FRAMES) continue;
			for (const auto &span : core::FrameGraph::Spans())
				if (span.Name == std::string_view("draw mesh particles")) cpu += span.Milliseconds;
			if (timed) {
				gpu += times.Gpu(PASS);
				++reads;
			}
			draws = result.DrawCalls;
			drawn = result.ParticlesDrawn;
		}
		if (std::getenv("MONO_PARTICLE_MESH_REPORT") != nullptr)
			std::cout << "particle-mesh-report emitters=" << emitters << " kind=" << int(kind)
					  << " drawn=" << drawn << " draws=" << draws
					  << " extent=1280x720 cpu_us=" << cpu * 1000 / FRAMES
					  << " gpu_us=" << (reads == 0 ? 0 : gpu * 1000 / reads) << " gpu_reads=" << reads
					  << '\n';
		testing::Consume(emitters);
		renderer.Shutdown();
	}
}

BENCH("Mesh particles | 2,000 emitters of pictures", FRAMES) {
	Measure(2'000, Kind::Picture);
}
BENCH("Mesh particles | 200 emitters of ten cubes", FRAMES) {
	Measure(200, Kind::Solid);
}
BENCH("Mesh particles | 2,000 emitters of ten cubes", FRAMES) {
	Measure(2'000, Kind::Solid);
}
BENCH("Mesh particles | 2,000 emitters of ten cubes that cast shadows", FRAMES) {
	Measure(2'000, Kind::Shaded);
}

// ClothBench played through a Studio Play link, with the authority drawing
// its cloth (a panel shows the server) and without (a real server).
//
// **The two rows should cost the link the same.** A presenting authority
// writes meshes, transforms and boxes for its cloth, soft bodies and strands
// only so the server panel can draw them; its client steps and draws its own.
// Whatever the link sends beyond the non-presenting row is drawing nobody
// across the link needed.
//
// Each fixture prints one `detail` line when it closes: bytes and messages a
// tick (all, and snapshot chunks, which carry the oversized overlays), the
// mean milliseconds of the link's spans and of each world's tick, read off the
// frame graph: every span, so each world's tick is there by its name.

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/deform/ClothSystem.hpp>
#include <engine/deform/SoftBodySystem.hpp>
#include <engine/deform/StrandSystem.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/Universe.hpp>

#include <client/Scene.hpp>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <studio/PlayLink.hpp>

TEST_SUITE_ID("studio.bench.clothplay")

namespace {
	constexpr double TICK_RATE = 60.0;
	constexpr float TICK_SECONDS = 1.0f / static_cast<float>(TICK_RATE);
	// ClothBench builds its scene over its first second; this lets every
	// sheet, strand and soft body be built and swinging before measuring.
	constexpr int WARM_TICKS = 240;

	struct Engine {
		Engine() {
			engine::parallel::Jobs::Start(1);
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
			// The bench binary sits beside the build's `assets` folder.
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}
		~Engine() {
			engine::parallel::Jobs::Stop();
		}
	};

	struct Fixture {
		std::string Label;
		engine::world::Universe Worlds;
		engine::world::WorldId Authority;
		studio::PlayLink Link;
		bool Measuring = false;
		uint64_t Measured = 0;
		uint64_t Bytes = 0;
		uint64_t Messages = 0;
		uint64_t ChunkBytes = 0;
		uint64_t Chunks = 0;
		std::map<std::string, double> Spans;

		// The authority as `Editor::PrepareWorld` builds a Play server, with its
		// cloth, soft bodies and strands drawn when `present`.
		Fixture(std::string label, bool present) : Label(std::move(label)) {
			static Engine started;
			engine::world::WorldSettings settings;
			settings.Name = engine::core::Name("ClothBench");
			settings.TickRate = TICK_RATE;
			Authority = Worlds.Create(settings);
			Worlds.Enter(Authority, [present](engine::ecs::Store &store, engine::ecs::Scheduler &systems) {
				client::InstallPresentation(store, systems, 256);
				engine::scene::InstallServices(store);
				(void)engine::script::InstallDefaultPlayerScripts(store);
				engine::physics::PreparePhysicsWorld(store);
				engine::physics::RegisterPhysicsSystems(systems);
				engine::scene::PrepareGravity(store);
				engine::scene::RegisterGravitySystem(systems);
				engine::deform::RegisterClothSystem(systems, present);
				engine::deform::RegisterSoftBodySystem(systems, present);
				engine::deform::RegisterStrandSystem(systems, present);
				engine::scene::RegisterOwnershipSystem(systems);
				const std::string script = "ClothBench.luau";
				const auto program =
					engine::script::MakeScript(store, engine::examples::ExamplePath(script), script);
				if (program == engine::ecs::NULL_ENTITY ||
					!store.SetParent(program, store.FindFirstRoot("ServerScriptService")))
					throw std::runtime_error("ClothBench.luau could not be mounted");
				if (engine::examples::MountDemoCamera(store, engine::examples::ExamplePath(script)) ==
					engine::ecs::NULL_ENTITY)
					throw std::runtime_error("ClothBench's camera could not be mounted");
				engine::script::RuntimeLimits limits;
				limits.Role = engine::script::HostRole{.Server = true, .Client = true, .Studio = true};
				std::string error;
				if (engine::game::StartWorldScripts(store, systems, limits, error) == nullptr)
					throw std::runtime_error("ClothBench scripts did not start: " + error);
			});
			std::string error;
			if (!Link.Start(Worlds, Authority, TICK_RATE, error)) throw std::runtime_error(error);
			for (int warm = 0; warm < WARM_TICKS; ++warm)
				Step();
			Measuring = true;
		}

		~Fixture() {
			const double ticks = Measured == 0 ? 1.0 : static_cast<double>(Measured);
			std::cout << "detail\tstudio.bench.clothplay\t" << Label << "\tbytes_per_tick\t"
					  << static_cast<double>(Bytes) / ticks << "\tmessages_per_tick\t"
					  << static_cast<double>(Messages) / ticks << "\tchunk_bytes_per_tick\t"
					  << static_cast<double>(ChunkBytes) / ticks << "\tchunks_per_tick\t"
					  << static_cast<double>(Chunks) / ticks;
			for (const auto &[name, spent] : Spans)
				std::cout << "\t" << name << "_ms\t" << spent / ticks;
			std::cout << "\n";
			Link.Stop(Worlds);
		}

		void Step() {
			engine::core::FrameGraph::SetEnabled(Measuring);
			if (Measuring) engine::core::FrameGraph::BeginFrame();
			{
				// As `Editor::Simulate` names the link's share of a frame.
				ENGINE_PROFILE_CAT("replication links", engine::core::ProfileCategory::Network);
				Link.Step(Worlds);
			}
			Worlds.Tick(TICK_SECONDS);
			if (!Measuring) return;
			engine::core::FrameGraph::EndFrame();
			++Measured;
			Bytes += Link.Report().Bytes;
			Messages += Link.Report().Messages;
			// The traffic breakdown is the last step's.
			const auto chunk = static_cast<size_t>(engine::replication::MessageKind::SnapshotChunk);
			ChunkBytes += Link.Report().Downstream.Bytes[chunk];
			Chunks += Link.Report().Downstream.Messages[chunk];
			for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans())
				Spans[std::string(span.Name)] += span.Milliseconds;
		}
	};
}

BENCH("ClothBench Play · authority draws its cloth (server panel open)", 8) {
	static Fixture fixture("presenting", true);
	for (int iteration = 0; iteration < 8; ++iteration)
		fixture.Step();
}

BENCH("ClothBench Play · authority draws nothing (a real server)", 8) {
	static Fixture fixture("server", false);
	for (int iteration = 0; iteration < 8; ++iteration)
		fixture.Step();
}

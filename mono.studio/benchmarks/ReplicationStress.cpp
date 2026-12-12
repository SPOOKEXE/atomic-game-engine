// A furnished Studio authority with the moving population of ReplicationStress.
// The measured step uses the real link, including replica delivery and ACKs.
//
// Each fixture prints two `detail` lines when it closes. The first has bytes
// and deferred rows a tick per client and the mean milliseconds of
// `Authority::Publish` (one client) or `Authority::PublishMany` (several),
// `play links.deliver`, `replica.delta` and `replica.structure`, read off the
// frame graph. The second has every `Authority::`, `replica`, `physics.` and
// `play links` span.

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/Universe.hpp>

#include <array>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <studio/PlayLink.hpp>
#include <vector>

TEST_SUITE_ID("studio.bench.replicationstress")

namespace {
	constexpr size_t PARTS = 20000;
	constexpr float TICK_SECONDS = 1.0f / 60.0f;

	// The spans each fixture totals, in the order the detail line prints them.
	// One client publishes through `Authority::Publish`, several through `PublishMany`.
	constexpr std::array<std::string_view, 5> SPANS = {
		"Authority::Publish",
		"Authority::PublishMany",
		"play links.deliver",
		"replica.delta",
		"replica.structure"
	};

	// The job system and scene classes, once for every fixture in the process.
	struct Engine {
		Engine() {
			engine::parallel::Jobs::Start(1);
			engine::scene::RegisterSceneClasses();
		}
		~Engine() {
			engine::parallel::Jobs::Stop();
		}
	};

	struct Fixture {
		std::string Label;
		size_t Moving = 0;
		size_t Churn = 0;
		size_t ChurnAt = 0;
		engine::world::Universe Worlds;
		engine::world::WorldId Authority;
		std::vector<std::unique_ptr<studio::PlayLink>> Links;
		std::vector<studio::PlayLink *> Stepped;
		std::vector<engine::ecs::Entity> Parts;
		uint64_t Tick = 0;
		bool Measuring = false;
		uint64_t Measured = 0;
		uint64_t Bytes = 0;
		uint64_t Deferred = 0;
		std::array<double, SPANS.size()> Spent{};
		// Every span the phase breakdown line prints.
		std::map<std::string, double> Phases;

		// `moving` of the 20,000 parts move every tick, seen by `clients` Play
		// clients. `churn` of them are destroyed and replaced every tick instead,
		// one in eight by a model with six parts under it, as StressChurn does.
		Fixture(std::string label, size_t moving, size_t clients, size_t churn = 0)
			: Label(std::move(label)), Moving(moving), Churn(churn) {
			static Engine started;
			Authority = Worlds.Create({.Name = engine::core::Name("studio-replication-stress-bench")});
			Worlds.Enter(Authority, [](engine::ecs::Store &store) {
				engine::scene::InstallServices(store);
				store.Observe<engine::scene::Transform>();
			});
			for (size_t client = 0; client < clients; ++client) {
				auto link = std::make_unique<studio::PlayLink>();
				std::string error;
				if (!link->Start(Worlds, Authority, 60.0, error, "client " + std::to_string(client + 1)))
					throw std::runtime_error(error);
				Stepped.push_back(link.get());
				Links.push_back(std::move(link));
			}
			// The demo builds after admission, so creations use the steady path.
			for (int warm = 0; warm < 4; ++warm) {
				studio::PlayLink::StepMany(Worlds, Stepped);
				Worlds.Tick(TICK_SECONDS);
			}
			Worlds.Enter(Authority, [&](engine::ecs::Store &store) {
				const auto workspace = engine::scene::WorkspaceOf(store);
				Parts.reserve(PARTS);
				for (size_t index = 0; index < PARTS; ++index) {
					const auto part = store.CreateInstance(engine::scene::PartClass());
					store.SetInstanceName(part, "Mover");
					store.Set<engine::scene::Transform>(part, {Home(index, 0.0f)});
					if (!store.SetParent(part, workspace))
						throw std::runtime_error("replication benchmark part could not be parented");
					Parts.push_back(part);
				}
			});
			// Until the creations have drained, so only the movers contend for the
			// budget. Recovery offers 512 rows a component a tick, which drains
			// twenty thousand new parts in about 300 ticks.
			for (int warm = 0; warm < 600; ++warm)
				Step();
			Measuring = true;
		}

		~Fixture() {
			const double ticks = Measured == 0 ? 1.0 : static_cast<double>(Measured);
			const double perClient = ticks * static_cast<double>(Links.size());
			std::cout << "detail\tstudio.bench.replicationstress\t" << Label << "\tclients\t" << Links.size()
					  << "\tmoving\t" << Moving << "\tbytes_per_tick\t"
					  << static_cast<double>(Bytes) / perClient << "\tdeferred_per_tick\t"
					  << static_cast<double>(Deferred) / perClient;
			for (size_t span = 0; span < SPANS.size(); ++span)
				std::cout << "\t" << SPANS[span] << "_ms\t" << Spent[span] / ticks;
			std::cout << "\tserver_poses\t" << Links.front()->Report().ServerEntities << "\tclient_poses\t"
					  << Links.front()->Report().ClientEntities << "\n";
			std::cout << "detail\tstudio.bench.replicationstress\t" << Label << "\tphases_ms";
			for (const auto &[name, spent] : Phases)
				std::cout << "\t" << name << "\t" << spent / ticks;
			std::cout << "\n";
			for (auto &link : Links)
				link->Stop(Worlds);
		}

		// Where part `index` rests: a 200 by 100 grid, half a metre apart.
		static engine::core::CFrame Home(size_t index, float offset) {
			const float x = (static_cast<float>(index % 200) - 99.5f) * 0.55f;
			const float z = (static_cast<float>(index / 200) - 49.5f) * 0.55f;
			return engine::core::CFrame(engine::core::Vector3{x + offset, 2.0f, z});
		}

		// Destroys the next `Churn` instances in the ring and puts new ones in their place.
		void Replace(engine::ecs::Store &store) {
			const auto workspace = engine::scene::WorkspaceOf(store);
			const auto model = engine::ecs::Classes::Find(engine::core::Name("Model"));
			for (size_t count = 0; count < Churn; ++count) {
				const size_t index = ChurnAt;
				ChurnAt = (ChurnAt + 1) % PARTS;
				store.DestroyInstance(Parts[index]);
				if (index % 8 == 0 && model.IsValid()) {
					const auto parent = store.CreateInstance(model, "Group");
					for (int child = 0; child < 6; ++child) {
						const auto part = store.CreateInstance(engine::scene::PartClass(), "Piece");
						store.Set<engine::scene::Transform>(part, {Home(index, static_cast<float>(child))});
						(void)store.SetParent(part, parent);
					}
					(void)store.SetParent(parent, workspace);
					Parts[index] = parent;
					continue;
				}
				const auto part = store.CreateInstance(engine::scene::PartClass(), "Churned");
				store.Set<engine::scene::Transform>(part, {Home(index, 0.0f)});
				(void)store.SetParent(part, workspace);
				Parts[index] = part;
			}
		}

		void Step() {
			++Tick;
			engine::core::FrameGraph::SetEnabled(Measuring);
			if (Measuring) engine::core::FrameGraph::BeginFrame();
			Worlds.Enter(Authority, [&](engine::ecs::Store &store) {
				if (Churn > 0 && Measuring) {
					Replace(store);
					return;
				}
				if (Moving == 0) return;
				const float offset = (Tick % 2 == 0 ? 1.0f : -1.0f) * 0.25f;
				// Spread the movers across the grid so a few movers are not one corner.
				const size_t stride = PARTS / Moving;
				for (size_t index = 0; index < PARTS; index += stride)
					store.Set<engine::scene::Transform>(Parts[index], {Home(index, offset)});
			});
			studio::PlayLink::StepMany(Worlds, Stepped);
			Worlds.Tick(TICK_SECONDS);
			if (!Measuring) return;
			engine::core::FrameGraph::EndFrame();
			++Measured;
			for (const auto &link : Links) {
				Bytes += link->Report().Bytes;
				Deferred += link->Report().Deferred;
			}
			for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans())
				for (size_t index = 0; index < SPANS.size(); ++index)
					if (span.Name == SPANS[index]) Spent[index] += span.Milliseconds;
			for (const engine::core::FrameSpan &span : engine::core::FrameGraph::Spans())
				if (span.Name.starts_with("Authority::") || span.Name.starts_with("replica") ||
					span.Name.starts_with("physics.") || span.Name.starts_with("play links"))
					Phases[std::string(span.Name)] += span.Milliseconds;
			engine::testing::Consume(Links.front()->Report().Bytes);
		}
	};
}

BENCH("PlayLink · 20k moving Parts · actual Studio interest and replica", 8) {
	static Fixture fixture("all-moving", PARTS, 1);
	for (int iteration = 0; iteration < 8; ++iteration)
		fixture.Step();
}

BENCH("PlayLink · 200 of 20k Parts moving · actual Studio interest and replica", 8) {
	static Fixture fixture("few-moving", 200, 1);
	for (int iteration = 0; iteration < 8; ++iteration)
		fixture.Step();
}

BENCH("PlayLink · 20k moving Parts · 4 Play clients", 4) {
	static Fixture fixture("all-moving-4-clients", PARTS, 4);
	for (int iteration = 0; iteration < 4; ++iteration)
		fixture.Step();
}

BENCH("PlayLink · 20k Parts, 60 replaced a tick · actual Studio interest and replica", 8) {
	static Fixture fixture("churn", 0, 1, 60);
	for (int iteration = 0; iteration < 8; ++iteration)
		fixture.Step();
}

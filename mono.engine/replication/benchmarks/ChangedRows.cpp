// What a publish costs against how many rows changed, at a fixed world size.
//
// **The world never grows down the ladder, only the number of rows written a
// tick does**, so a row that stays expensive at zero changes is work that
// follows what a client can see rather than what it is owed. The shape is the
// `StressScripts` demo's: every entity holds a pose, a moving one also rewrites
// an attribute, three clients score by distance, and an acknowledgement comes
// back two ticks after the publication it covers.
//
// The timed body includes the world writes and the acknowledgements. The
// `detail` line is `Authority::Publish` alone, with its phases and counters.

#include <engine/core/Bytes.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Poses.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <map>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.replication.bench.changed-rows")

namespace changed_rows_bench {
	using namespace engine;
	using replication::Authority;
	using replication::AuthoritySettings;
	using replication::ClientId;

	constexpr size_t ENTITIES = 10'000;
	constexpr size_t CLIENTS = 3;
	constexpr size_t ACKNOWLEDGEMENT_DELAY = 2;

	// The layout `Poses.hpp` reads: three int16 axes and a rotation word.
	struct Pose {
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
		uint32_t Rotation = 0;
	};

	// A second component a quiet world still replicates.
	struct Look {
		float Colour[3] = {};
	};

	constexpr float GRID = 64.0f;
	constexpr const char *POSE = "engine.bench.changed_rows.Pose";
	constexpr const char *LOOK = "engine.bench.changed_rows.Look";

	void WritePoses(core::ByteWriter &writer, const void *source, size_t count) {
		const auto *poses = static_cast<const Pose *>(source);
		for (size_t index = 0; index < count; index++) {
			for (const float axis : {poses[index].X, poses[index].Y, poses[index].Z})
				writer.WriteInt16(static_cast<int16_t>(std::lround(axis * GRID)));
			writer.WriteUInt32(poses[index].Rotation);
		}
	}

	void ReadPoses(core::ByteReader &reader, void *destination, size_t count) {
		auto *poses = static_cast<Pose *>(destination);
		for (size_t index = 0; index < count; index++) {
			for (float *axis : {&poses[index].X, &poses[index].Y, &poses[index].Z})
				*axis = static_cast<float>(reader.ReadInt16()) / GRID;
			poses[index].Rotation = reader.ReadUInt32();
		}
	}

	struct Fixture {
		ecs::Store World{"engine.bench.changed-rows"};
		Authority Server;
		std::vector<ClientId> Clients;
		std::vector<ecs::Entity> Entities;
		std::array<std::vector<uint64_t>, CLIENTS> Issued;
		uint64_t Tick = 0;
		size_t Cursor = 0;
		uint64_t PublishNanoseconds = 0;

		Fixture() {
			static const bool registered = [] {
				ecs::Components::Register<Pose>(POSE, ecs::WireFormat{WritePoses, ReadPoses, 10});
				ecs::Components::Register<Look>(LOOK);
				ecs::RegisterAttributeComponents();
				return true;
			}();
			(void)registered;

			AuthoritySettings settings;
			settings.PoseComponent = core::Name(POSE);
			settings.ChunksPerTick = 65536;
			settings.JoinsPerTick = 0;
			settings.ParallelClientThreshold = SIZE_MAX;
			Server = Authority(settings);
			Server.Replicate(core::Name(POSE));
			Server.Replicate(core::Name(LOOK));
			Server.Replicate(core::Name("ecs.AttributeTable"), replication::ChangeDetection::Observed, true);
			Server.SetInterestBatch(
				[](ClientId, const ecs::Store &, std::span<const ecs::Entity>, std::span<uint8_t> accepted) {
					std::fill(accepted.begin(), accepted.end(), uint8_t{1});
				}
			);
			Server.SetPriority([this](ClientId client, ecs::Entity entity) {
				const Pose *pose = World.Get<Pose>(entity);
				if (pose == nullptr) return 0.0f;
				const float x = pose->X - static_cast<float>(client.Index) * 20.0f;
				return std::clamp(1.0f - std::sqrt(x * x + pose->Z * pose->Z) / 64.0f, 0.0f, 1.0f);
			});
			Server.SetPriorityRefinement([](ClientId, ecs::Entity, float hint) { return hint; });

			World.SetResource(ecs::AttributeTable{});
			for (size_t index = 0; index < ENTITIES; index++) {
				const ecs::Entity entity = World.Create();
				World.Set(
					entity,
					Pose{
						static_cast<float>(index % 100) - 50.0f, 1.0f, static_cast<float>(index / 100) - 50.0f
					}
				);
				World.Set(entity, Look{});
				SetPhase(entity, 0.0);
				Entities.push_back(entity);
			}
			for (size_t at = 0; at < CLIENTS; at++)
				Clients.push_back(Server.Admit());
			for (int warm = 0; warm < 8; warm++)
				Step(0);
		}

		void SetPhase(ecs::Entity entity, double value) {
			ecs::AttributeValue phase;
			phase.Type = ecs::PropertyType::Double;
			phase.Double = value;
			ecs::SetAttribute(World, entity, core::Name("Phase"), phase);
		}

		void Acknowledge() {
			for (size_t at = 0; at < CLIENTS; at++) {
				uint64_t revision = 0;
				for (const auto &bytes : Server.Outgoing(Clients[at])) {
					core::ByteReader reader(bytes);
					replication::Message message;
					if (!replication::ReadMessage(reader, message)) continue;
					if (message.Kind == replication::MessageKind::Delta)
						revision = std::max(revision, message.Delta.Revision);
					if (message.Kind == replication::MessageKind::SnapshotChunk)
						revision = std::max(revision, message.Chunk.Revision);
				}
				Issued[at].push_back(revision);
				if (Issued[at].size() <= ACKNOWLEDGEMENT_DELAY) continue;
				const uint64_t due = Issued[at].front();
				Issued[at].erase(Issued[at].begin());
				if (due == 0) continue;
				core::ByteWriter writer;
				WriteMessage(writer, replication::Applied{Tick, 0, due, replication::LANE_POSES});
				Server.Receive(Clients[at], writer.Bytes());
			}
		}

		void Step(size_t changed) {
			Tick++;
			for (size_t at = 0; at < changed; at++) {
				const ecs::Entity entity = Entities[(Cursor + at * 7) % ENTITIES];
				Pose pose = *World.Get<Pose>(entity);
				pose.Y = 1.0f + 0.6f * std::sin(static_cast<float>(Tick) * 0.07f + static_cast<float>(at));
				World.Set(entity, pose);
				SetPhase(entity, static_cast<double>(Tick));
			}
			Cursor = (Cursor + changed) % ENTITIES;
			const uint64_t began = core::Clock::Nanoseconds();
			Server.Publish(World, Tick);
			PublishNanoseconds += core::Clock::Nanoseconds() - began;
			Acknowledge();
			World.ClearChanges();
		}

		// `Publish` alone over a run of ticks, printed once before the samples.
		void Report(size_t changed) {
			constexpr size_t TICKS = 64;
			for (size_t tick = 0; tick < 32; tick++)
				Step(changed);
			const bool heap = core::HeapProfile::IsCompiledIn();
			core::Metrics::Clear();
			PublishNanoseconds = 0;
			size_t bytes = 0, deferred = 0;
			const auto before = core::HeapProfile::Totals();
			for (size_t tick = 0; tick < TICKS; tick++) {
				Step(changed);
				bytes += Server.Stats().Bytes;
				deferred += Server.Stats().Deferred;
			}
			const auto after = core::HeapProfile::Totals();
			std::cout << "detail\tchanged-rows\tentities=" << ENTITIES << "\tclients=" << CLIENTS
					  << "\tchanged=" << changed
					  << "\tpublish_us=" << static_cast<double>(PublishNanoseconds) / TICKS / 1e3
					  << "\tbytes=" << bytes / TICKS << "\tdeferred=" << deferred / TICKS;
			if (heap)
				std::cout << "\tstep_blocks=" << (after.TotalBlocks - before.TotalBlocks) / TICKS
						  << "\tstep_allocated=" << (after.TotalBytes - before.TotalBytes) / TICKS
						  << "\tlive=" << after.LiveBytes;
			std::cout << '\n';
			for (const core::Histogram &histogram : core::Metrics::Snapshot().Histograms) {
				const std::string_view name = histogram.Name.Text();
				if (name.starts_with("replication.publish.") && name != "replication.publish.bytes" &&
					name != "replication.publish.lanes")
					std::cout << "detail\tchanged-rows-phase\tchanged=" << changed << '\t'
							  << name.substr(std::string_view("replication.publish.").size())
							  << "_us=" << histogram.Mean / 1e3 << '\n';
			}
			core::Metrics::Clear();
		}
	};

	void Run(size_t changed) {
		static std::map<size_t, std::unique_ptr<Fixture>> built;
		auto &fixture = built[changed];
		if (!fixture) {
			fixture = std::make_unique<Fixture>();
			fixture->Report(changed);
		}
		fixture->Step(changed);
	}
}

BENCH("Changed rows · 10k entities · 3 clients · none", 1) {
	changed_rows_bench::Run(0);
}

BENCH("Changed rows · 10k entities · 3 clients · 10", 1) {
	changed_rows_bench::Run(10);
}

BENCH("Changed rows · 10k entities · 3 clients · 100", 1) {
	changed_rows_bench::Run(100);
}

BENCH("Changed rows · 10k entities · 3 clients · 1,000", 1) {
	changed_rows_bench::Run(1'000);
}

BENCH("Changed rows · 10k entities · 3 clients · 5,000", 1) {
	changed_rows_bench::Run(5'000);
}

BENCH("Changed rows · 10k entities · 3 clients · all", 1) {
	changed_rows_bench::Run(changed_rows_bench::ENTITIES);
}

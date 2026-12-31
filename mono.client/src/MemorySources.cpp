#include <engine/core/HeapProfile.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/script/Runtime.hpp>

#include <algorithm>
#include <client/MemorySources.hpp>
#include <client/Sounds.hpp>
#include <client/Videos.hpp>
#include <string>

namespace client {
	using engine::core::MemoryRow;
	using engine::core::ProfileCategory;

	bool HeapTagsCountAll() {
		return engine::core::HeapProfile::IsCompiledIn();
	}

	void AddWorldMemory(engine::ecs::Store &store, std::string_view world, std::vector<MemoryRow> &rows) {
		const auto storage = static_cast<uint32_t>(rows.size());
		rows.push_back({.Name = std::string(world), .System = ProfileCategory::ECS});
		size_t columns = 0;
		for (const auto &usage : store.ComponentUsages()) {
			columns += usage.ResidentBytes;
			rows.push_back(
				{.Name = std::string(engine::ecs::Components::Describe(usage.Component).Name.Text()),
				 .Parent = storage,
				 .System = ProfileCategory::ECS,
				 .Bytes = usage.ResidentBytes,
				 .Count = usage.Rows}
			);
		}
		// What is no column: the entity ids and the directory.
		const size_t resident = store.ResidentStorageBytes();
		rows[storage].Bytes = resident - std::min(resident, columns);

		// Asked first, as reading a resource nobody registered registers it.
		if (!engine::physics::HasPhysicsWorld(store)) return;
		const engine::physics::PhysicsMemoryStats held =
			store.Resource<engine::physics::PhysicsWorld>()->MemoryStats();
		const auto bodies = static_cast<uint32_t>(rows.size());
		rows.push_back({.Name = std::string(world), .System = ProfileCategory::Physics});
		const auto add = [&](const char *name, const engine::physics::PhysicsMemoryBytes &bytes) {
			rows.push_back(
				{.Name = name,
				 .Parent = bodies,
				 .System = ProfileCategory::Physics,
				 .Bytes = bytes.RetainedBytes}
			);
		};
		add("broad phase", held.BroadphaseBuffers);
		add("moving grid", held.DynamicGrid);
		add("still grid", held.StaticGrid);
		add("moving tree", held.DynamicTree);
		add("solver", held.Solver);
		add("kept contacts", held.Persistent);
	}

	void AddScriptMemory(
		const engine::script::Runtime &runtime, std::string_view world, std::vector<MemoryRow> &rows
	) {
		const engine::script::VmMemorySnapshot held = runtime.MemorySnapshot();
		if (held.LiveBytes == 0) return;
		rows.push_back(
			{.Name = "vm of " + std::string(world),
			 .System = ProfileCategory::Script,
			 .Bytes = held.LiveBytes,
			 .Count = held.LiveBlocks}
		);
	}

	void AddSoundMemory(const SoundCatalogue &sounds, std::vector<MemoryRow> &rows) {
		rows.push_back(
			{.Name = "decoded sounds",
			 .System = ProfileCategory::Audio,
			 .Bytes = sounds.HeldBytes(),
			 .Count = sounds.Count()}
		);
	}

	void AddVideoMemory(const VideoCatalogue &videos, std::vector<MemoryRow> &rows) {
		rows.push_back(
			{.Name = "opened videos",
			 .System = ProfileCategory::Images,
			 .Bytes = videos.HeldBytes(),
			 .Count = videos.Count()}
		);
	}

	engine::core::MemoryReading
	ReadCpuMemory(std::string_view program, std::vector<MemoryRow> rows, bool precise) {
		engine::core::AddHeapMemory(rows);
		std::vector<MemoryRow> rest;
		if (precise) {
			const engine::parallel::ResidentKinds kinds = engine::parallel::ReadResidentKinds();
			rest.push_back({.Name = "program and library files", .Bytes = kinds.FileBytes});
			rest.push_back({.Name = "shared memory", .Bytes = kinds.SharedBytes});
		}
		return engine::core::BuildMemoryReading(
			program, engine::parallel::ResidentBytes(), rows, precise, rest
		);
	}
}

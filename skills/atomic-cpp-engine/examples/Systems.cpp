// A resource, two ordered systems and a parallel walk that replays the same.
// Pattern: mono.engine/scene/src/environment/Gravity.cpp (RegisterGravitySystem) and
// mono.engine/scene/src/characters/Characters.cpp (Store::EachParallel).

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>

#include <cstddef>
#include <vector>

namespace example {

	struct Height {
		float Metres = 0.0f;
	};

	struct Speed {
		float MetresPerSecond = 0.0f;
	};

	// One value for the whole world, so a resource and not a column.
	struct Pull {
		float MetresPerSecondSquared = -9.81f;
	};

	void RegisterFallSystems(engine::ecs::Scheduler &scheduler) {
		scheduler.Add("example.pull", engine::ecs::Phase::Simulation, [](engine::ecs::Store &store) {
			const Pull *pull = store.Resource<Pull>();
			if (pull == nullptr) return;
			// Read once, outside the walk. The delta is the tick's, never a wall clock.
			const float change = pull->MetresPerSecondSquared * store.Time().Delta;
			store.EachParallel<Speed>([change](engine::ecs::Entity, Speed &speed) {
				speed.MetresPerSecond += change;
			});
		});
		scheduler.Add(
			"example.fall",
			engine::ecs::Phase::Simulation,
			[](engine::ecs::Store &store) {
				ENGINE_PROFILE_CAT("example.fall", engine::core::ProfileCategory::Physics);
				const float delta = store.Time().Delta;
				store.Query<const Speed, Height>().EachParallel(
					[delta](engine::ecs::Entity, const Speed &speed, Height &height) {
						height.Metres += speed.MetresPerSecond * delta;
					}
				);
			},
			// {before, after}: names in the same phase only.
			engine::ecs::SystemOrder{{}, {"example.pull"}}
		);
		scheduler.SetCategory("example.fall", engine::core::ProfileCategory::Physics);
	}

	// Outside a store: each index writes only its own slot, then one thread combines
	// the slots in order, so the answer does not depend on the worker count.
	float Total(const std::vector<float> &values) {
		constexpr size_t GRAIN = 1024;
		const size_t ranges = (values.size() + GRAIN - 1) / GRAIN;
		std::vector<float> sums(ranges);
		engine::parallel::Jobs::For(
			ranges,
			1,
			[&](size_t first, size_t end) {
				for (size_t range = first; range < end; range++) {
					for (size_t index = range * GRAIN; index < values.size() && index < (range + 1) * GRAIN;
						 index++)
						sums[range] += values[index];
				}
			},
			2
		);
		float total = 0.0f;
		for (const float sum : sums)
			total += sum;
		return total;
	}
}

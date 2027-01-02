// See `GroundGrowth.hpp`.

#include "GroundGrowth.hpp"

#include "IsleMap.hpp"

#include <engine/core/Log.hpp>
#include <engine/parallel/Tasks.hpp>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <optional>
#include <vector>

namespace engine::scene::detail {
	struct GroundGrowth::Work {
		using Clock = std::chrono::steady_clock;

		GroundRecipe Recipe;
		// One thread at a time may join or poll a scope.
		std::mutex Lock;
		Clock::time_point Began = Clock::now();
		std::optional<GrownGround> Made;
		parallel::TaskScope Scope{"ground", parallel::TaskLane::Background, core::ProfileCategory::Terrain};
		parallel::Arrival<GrownGround> Result;

		explicit Work(const GroundRecipe &recipe)
			: Recipe(recipe), Result(Scope.Start("ground", [this]() -> parallel::Task<GrownGround> {
				  GrownGround grown;
				  RiverRecipe rivers = Recipe.Rivers;
				  if (Recipe.Isles != 0) {
					  // Each island on a worker of its own, and held until all are there.
					  std::vector<parallel::Arrival<>> parts;
					  std::vector<std::shared_ptr<const IsleMap>> maps(Recipe.Islands.size());
					  for (size_t index = 0; index < maps.size(); ++index)
						  parts.push_back(Scope.Start("ground.island", [this, &maps, index] {
							  maps[index] = IsleMap::Of(SanitizedIsland(Recipe.Islands[index]));
						  }));
					  co_await parallel::WhenAll(std::move(parts));
					  rivers.Isles = grown.Isles = TerrainIsles::Grow(Recipe.Islands, rivers.Seed);
				  }
				  grown.Rivers = co_await GrowRivers(Scope, rivers);
				  co_return grown;
			  })) {}
	};

	std::shared_ptr<GroundGrowth> GroundGrowth::Of(const GroundRecipe &recipe) {
		static std::mutex lock;
		static std::vector<std::weak_ptr<GroundGrowth>> growing;
		const std::lock_guard guard(lock);
		std::erase_if(growing, [](const auto &row) { return row.expired(); });
		for (const std::weak_ptr<GroundGrowth> &row : growing)
			if (auto held = row.lock(); held != nullptr && held->Recipe() == recipe) return held;
		auto made = std::make_shared<GroundGrowth>(recipe);
		growing.push_back(made);
		return made;
	}

	GroundGrowth::GroundGrowth(const GroundRecipe &recipe) : Held(std::make_unique<Work>(recipe)) {}
	GroundGrowth::~GroundGrowth() = default;

	const GroundRecipe &GroundGrowth::Recipe() const {
		return Held->Recipe;
	}

	const GrownGround *GroundGrowth::Take(bool wait) {
		std::unique_lock guard(Held->Lock, std::defer_lock);
		if (wait)
			guard.lock();
		else if (!guard.try_lock())
			return nullptr;
		if (Held->Made) return &*Held->Made;
		if (wait)
			Held->Scope.Join();
		else
			Held->Scope.Poll();
		if (!Held->Result.Ready()) return nullptr;
		const GrownGround &made = Held->Made.emplace(Held->Result.Value());
		const double took =
			std::chrono::duration<double, std::milli>(Work::Clock::now() - Held->Began).count();
		ENGINE_INFO(
			"ground: {} islands, {} streams and {} ponds of seed {} in {:.0f} ms, {:.1f} MB",
			made.Isles != nullptr ? std::max<size_t>(Held->Recipe.Islands.size(), 1) : 0,
			made.Rivers != nullptr ? made.Rivers->Stretches().size() : 0,
			made.Rivers != nullptr ? made.Rivers->Ponds().size() : 0,
			Held->Recipe.Rivers.Seed,
			took,
			double(
				(made.Isles != nullptr ? made.Isles->Bytes() : 0) +
				(made.Rivers != nullptr ? made.Rivers->Bytes() : 0)
			) * 1.0e-6
		);
		return &made;
	}
}

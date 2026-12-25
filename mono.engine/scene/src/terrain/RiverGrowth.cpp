// See `RiverGrowth.hpp`.

#include "RiverGrowth.hpp"

#include <engine/core/Log.hpp>
#include <engine/parallel/Tasks.hpp>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <vector>

namespace engine::scene::detail {
	struct RiverGrowth::Work {
		using Clock = std::chrono::steady_clock;

		RiverRecipe Recipe;
		// One thread at a time may join or poll a scope.
		std::mutex Lock;
		Clock::time_point Began = Clock::now();
		std::shared_ptr<const RiverNetwork> Made;
		parallel::TaskScope Scope{"rivers", parallel::TaskLane::Background, core::ProfileCategory::Terrain};
		parallel::Arrival<std::shared_ptr<const RiverNetwork>> Result;

		explicit Work(const RiverRecipe &recipe)
			: Recipe(recipe),
			  Result(Scope.Start("rivers", [this]() -> parallel::Task<std::shared_ptr<const RiverNetwork>> {
				  co_return co_await GrowRivers(Scope, Recipe);
			  })) {}
	};

	std::shared_ptr<RiverGrowth> RiverGrowth::Of(const RiverRecipe &recipe) {
		static std::mutex lock;
		static std::vector<std::weak_ptr<RiverGrowth>> growing;
		const std::lock_guard guard(lock);
		std::erase_if(growing, [](const auto &row) { return row.expired(); });
		for (const std::weak_ptr<RiverGrowth> &row : growing)
			if (auto held = row.lock(); held != nullptr && held->Recipe() == recipe) return held;
		auto made = std::make_shared<RiverGrowth>(recipe);
		growing.push_back(made);
		return made;
	}

	RiverGrowth::RiverGrowth(const RiverRecipe &recipe) : Held(std::make_unique<Work>(recipe)) {}
	RiverGrowth::~RiverGrowth() = default;

	const RiverRecipe &RiverGrowth::Recipe() const {
		return Held->Recipe;
	}

	std::shared_ptr<const RiverNetwork> RiverGrowth::Take(bool wait) {
		std::unique_lock guard(Held->Lock, std::defer_lock);
		if (wait)
			guard.lock();
		else if (!guard.try_lock())
			return nullptr;
		if (Held->Made != nullptr) return Held->Made;
		if (wait)
			Held->Scope.Join();
		else
			Held->Scope.Poll();
		if (!Held->Result.Ready()) return nullptr;
		Held->Made = Held->Result.Value();
		const double took =
			std::chrono::duration<double, std::milli>(Work::Clock::now() - Held->Began).count();
		ENGINE_INFO(
			"rivers: {} streams and {} ponds of seed {} in {:.0f} ms, {:.1f} MB",
			Held->Made->Stretches().size(),
			Held->Made->Ponds().size(),
			Held->Recipe.Seed,
			took,
			double(Held->Made->Bytes()) * 1.0e-6
		);
		return Held->Made;
	}
}

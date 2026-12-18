// See `ClothHandoff.hpp`.

#include "ClothHandoff.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>

#include <map>
#include <mutex>

namespace engine::deform::detail {

	namespace {
		std::mutex &HandoffLock() {
			static std::mutex lock;
			return lock;
		}

		std::map<uint64_t, ClothHandoff> &Handoffs() {
			static std::map<uint64_t, ClothHandoff> handoffs;
			return handoffs;
		}
	}

	void LeaveCloth(uint64_t world, ClothHandoff handoff) {
		std::lock_guard guard(HandoffLock());
		Handoffs()[world] = std::move(handoff);
	}

	std::optional<ClothHandoff> TakeCloth(uint64_t world) {
		std::lock_guard guard(HandoffLock());
		const auto found = Handoffs().find(world);
		if (found == Handoffs().end()) return std::nullopt;
		ClothHandoff handoff = std::move(found->second);
		Handoffs().erase(found);
		return handoff;
	}

	void FinishLeftCloth(uint64_t world) {
		if (std::optional<ClothHandoff> cloth = TakeCloth(world)) RunCloth(*cloth);
	}

	void RunCloth(ClothHandoff &cloth) {
		{
			ENGINE_PROFILE_CAT("cloth solve", core::ProfileCategory::Cloth);
			parallel::Jobs::For(
				cloth.Groups,
				1,
				[&](size_t begin, size_t end) {
					for (size_t k = begin; k < end; ++k)
						cloth.Solve(k);
				},
				2
			);
		}
		cloth.Finish();
	}
}

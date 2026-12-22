// See `Presentation.hpp`.

#include <engine/deform/Presentation.hpp>
#include <engine/ecs/Store.hpp>

#include <map>
#include <mutex>

namespace engine::deform {

	namespace {
		std::mutex &WithheldLock() {
			static std::mutex lock;
			return lock;
		}

		// The last tick each withheld world, by `Store::Identity`, draws nothing.
		std::map<uint64_t, uint64_t> &Withheld() {
			static std::map<uint64_t, uint64_t> withheld;
			return withheld;
		}
	}

	void WithholdPresentation(const ecs::Store &store, bool withheld) {
		const uint64_t tick = store.Time().Tick;
		std::lock_guard guard(WithheldLock());
		std::map<uint64_t, uint64_t> &all = Withheld();
		if (withheld)
			all[store.Identity()] = tick + PRESENTATION_LEASE_TICKS;
		else
			all.erase(store.Identity());
	}

	bool Presents(const ecs::Store &store, bool present) {
		if (!present) return false;
		std::lock_guard guard(WithheldLock());
		std::map<uint64_t, uint64_t> &all = Withheld();
		if (all.empty()) return true;
		const auto found = all.find(store.Identity());
		if (found == all.end()) return true;
		if (store.Time().Tick <= found->second) return false;
		// Lapsed. A world that closed while withheld keeps its entry, a few
		// bytes, since no other world's ticks say when its lease ended.
		all.erase(found);
		return true;
	}

}

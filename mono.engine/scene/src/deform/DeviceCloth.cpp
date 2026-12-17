// See `engine/scene/deform/DeviceCloth.hpp`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>

#include <mutex>
#include <utility>

namespace engine::scene {
	namespace {
		// Steps an offer lasts.
		constexpr uint32_t OFFER_STEPS = 30;

		struct Board {
			uint32_t StepsLeft = 0;
			std::map<uint64_t, DeviceClothPart> Parts;
			// The latest of each group.
			std::map<uint64_t, DeviceClothReturn> Returns;
		};

		std::mutex &BoardsLock() {
			static std::mutex lock;
			return lock;
		}

		// Never destroyed, since a world in a static outlives statics made after
		// it and forgets itself here as it goes.
		std::map<uint64_t, Board> &Boards() {
			static auto &boards = *new std::map<uint64_t, Board>;
			return boards;
		}
	}

	void OfferDeviceCloth(const ecs::Store &store) {
		std::lock_guard guard(BoardsLock());
		Boards()[store.Identity()].StepsLeft = OFFER_STEPS;
	}

	void ReturnDeviceCloth(const ecs::Store &store, DeviceClothReturn &&moved) {
		std::lock_guard guard(BoardsLock());
		const uint64_t group = moved.Group;
		Boards()[store.Identity()].Returns[group] = std::move(moved);
	}

	bool TakeDeviceClothOffer(const ecs::Store &store) {
		std::lock_guard guard(BoardsLock());
		const auto found = Boards().find(store.Identity());
		if (found == Boards().end() || found->second.StepsLeft == 0) return false;
		--found->second.StepsLeft;
		return true;
	}

	std::vector<DeviceClothReturn> TakeDeviceClothReturns(const ecs::Store &store) {
		std::lock_guard guard(BoardsLock());
		std::vector<DeviceClothReturn> taken;
		const auto found = Boards().find(store.Identity());
		if (found == Boards().end()) return taken;
		for (auto &[group, moved] : found->second.Returns)
			taken.push_back(std::move(moved));
		found->second.Returns.clear();
		return taken;
	}

	void SetDeviceCloth(const ecs::Store &store, std::map<uint64_t, DeviceClothPart> &&parts) {
		std::lock_guard guard(BoardsLock());
		const auto found = Boards().find(store.Identity());
		if (found != Boards().end()) found->second.Parts = std::move(parts);
	}

	void ForgetDeviceCloth(uint64_t storeIdentity) {
		std::lock_guard guard(BoardsLock());
		Boards().erase(storeIdentity);
	}

	std::map<uint64_t, DeviceClothPart> DeviceClothOf(const ecs::Store &store) {
		std::lock_guard guard(BoardsLock());
		const auto found = Boards().find(store.Identity());
		return found != Boards().end() ? found->second.Parts : std::map<uint64_t, DeviceClothPart>{};
	}
}

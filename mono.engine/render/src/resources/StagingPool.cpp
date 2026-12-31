#include "resources/StagingPool.hpp"

#include <algorithm>

namespace engine::render {
	StagingPool::Buffer StagingPool::Take(uint32_t size) {
		const uint64_t most = std::max(uint64_t(size) * 2, uint64_t(64) << 10);
		size_t best = Parked.size();
		for (size_t index = 0; index < Parked.size(); ++index) {
			const Entry &entry = Parked[index];
			// The rest was set aside later still.
			if (Frame - entry.Frame < QUIET_FRAMES) break;
			if (entry.Kept.Capacity < size || entry.Kept.Capacity > most) continue;
			if (best == Parked.size() || entry.Kept.Capacity <= Parked[best].Kept.Capacity) best = index;
		}
		if (best == Parked.size()) return {};
		const Buffer taken = Parked[best].Kept;
		Held -= taken.Capacity;
		Parked.erase(Parked.begin() + static_cast<ptrdiff_t>(best));
		return taken;
	}

	void StagingPool::DropOldest(size_t count, std::vector<SDL_GPUTransferBuffer *> &drop) {
		for (size_t index = 0; index < count; ++index) {
			drop.push_back(Parked[index].Kept.Handle);
			Held -= Parked[index].Kept.Capacity;
		}
		Parked.erase(Parked.begin(), Parked.begin() + static_cast<ptrdiff_t>(count));
	}

	void StagingPool::Park(const Buffer &buffer, std::vector<SDL_GPUTransferBuffer *> &drop) {
		if (buffer.Handle == nullptr) return;
		if (buffer.Capacity > MOST_EACH) {
			drop.push_back(buffer.Handle);
			return;
		}
		size_t over = 0;
		for (uint64_t left = Held; left + buffer.Capacity > MOST_BYTES; ++over)
			left -= Parked[over].Kept.Capacity;
		DropOldest(over, drop);
		Parked.push_back({buffer, Frame});
		Held += buffer.Capacity;
	}

	void StagingPool::NextFrame(std::vector<SDL_GPUTransferBuffer *> &drop) {
		++Frame;
		const auto young = std::ranges::find_if(Parked, [&](const Entry &entry) {
			return Frame - entry.Frame <= MOST_FRAMES;
		});
		DropOldest(static_cast<size_t>(young - Parked.begin()), drop);
	}

	void StagingPool::Clear(std::vector<SDL_GPUTransferBuffer *> &drop) {
		DropOldest(Parked.size(), drop);
	}
}

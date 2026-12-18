#include <engine/world/ViewChannel.hpp>

#include <algorithm>
#include <cstring>

namespace engine::world {

	ViewChannel::ViewChannel(size_t maximumPayload) : Maximum(maximumPayload) {
		for (Slot &slot : Slots) {
			// Reserved up front, so publishing a frame that fits never
			// allocates. A producer that hit the allocator inside its own
			// render phase would be paying for it every frame.
			slot.Payload.reserve(maximumPayload);
		}
	}

	void ViewChannel::Reserve(size_t maximumPayload) {
		// **The number moves and no buffer is touched.** The slots grow on
		// their next write, each on the producer's own thread, and `Publish`
		// only ever writes the slot that is neither published nor held.
		// Reserving all three here would resize a vector the consumer may be
		// copying out of.
		if (maximumPayload <= Maximum.load(std::memory_order_relaxed)) {
			return;
		}
		Maximum.store(maximumPayload, std::memory_order_relaxed);
		Grown.fetch_add(1, std::memory_order_relaxed);
	}

	uint32_t ViewChannel::FreeSlot() const {
		// With three slots and at most one published and one held, there is
		// always exactly one left.
		const uint32_t published = Published_.load(std::memory_order_acquire);
		const uint32_t holding = Holding.load(std::memory_order_acquire);
		for (uint32_t index = 0; index < SLOTS; index++) {
			if (index != published && index != holding) return index;
		}
		return 0;
	}

	void ViewChannel::Commit(uint32_t write, const ViewHeader &header, size_t bytes) {
		Slot &slot = Slots[write];
		slot.Header = header;
		slot.Header.Serial = NextSerial++;
		slot.Header.PayloadBytes = static_cast<uint32_t>(bytes);

		// The release pairs with the consumer's acquire: everything written
		// into the slot is visible to whoever takes it.
		const uint32_t previous = Published_.exchange(write, std::memory_order_release);

		Count.fetch_add(1, std::memory_order_relaxed);
		if (previous != NONE) {
			// A frame was sitting published and nobody took it. Dropping is the
			// design - a slow compositor must not throttle a simulation - but
			// it is counted, because a figure that climbs is worth seeing.
			Drops.fetch_add(1, std::memory_order_relaxed);
		}
	}

	bool ViewChannel::Publish(const ViewHeader &header, std::span<const std::byte> payload) {
		return PublishInPlace(header, payload.size(), [&](std::span<std::byte> slot) {
			if (!payload.empty()) std::memcpy(slot.data(), payload.data(), payload.size());
		});
	}

	std::span<std::byte> ViewChannel::Open(size_t bytes) {
		Opened = NONE;
		if (bytes > Maximum.load(std::memory_order_relaxed)) return {};
		Opened = FreeSlot();
		OpenedBytes = bytes;
		std::vector<std::byte> &payload = Slots[Opened].Payload;
		payload.resize(bytes);
		return payload;
	}

	bool ViewChannel::Close(const ViewHeader &header) {
		if (Opened == NONE) return false;
		Commit(Opened, header, OpenedBytes);
		Opened = NONE;
		return true;
	}

	bool ViewChannel::Acquire(ViewHeader &header, std::vector<std::byte> &payload) {
		for (;;) {
			const uint32_t ready = Published_.load(std::memory_order_acquire);
			if (ready == NONE) {
				return false;
			}

			// Claimed *before* the published slot is cleared. The other order
			// would leave a window in which the slot belonged to neither side,
			// and the producer would be free to overwrite it mid-read.
			Holding.store(ready, std::memory_order_release);

			uint32_t expected = ready;
			if (Published_.compare_exchange_strong(
					expected, NONE, std::memory_order_acq_rel, std::memory_order_acquire
				)) {
				const Slot &slot = Slots[ready];
				header = slot.Header;
				payload.assign(slot.Payload.begin(), slot.Payload.end());

				Holding.store(NONE, std::memory_order_release);
				return true;
			}

			// The producer published again between the load and the exchange,
			// so the slot we claimed is stale. Release it and take the newer
			// one - which is the right answer anyway, since the contract is
			// "the newest frame" rather than "some frame".
			Holding.store(NONE, std::memory_order_release);
		}
	}

	bool ViewChannel::Borrow(ViewHeader &header, std::span<const std::byte> &payload) {
		for (;;) {
			const uint32_t ready = Published_.load(std::memory_order_acquire);
			if (ready == NONE) {
				return false;
			}

			// Claim the new slot before clearing it from Published_. The previous
			// borrowed slot is released by this store, but the caller promised not
			// to use its old span after entering this call.
			Holding.store(ready, std::memory_order_release);

			uint32_t expected = ready;
			if (Published_.compare_exchange_strong(
					expected, NONE, std::memory_order_acq_rel, std::memory_order_acquire
				)) {
				const Slot &slot = Slots[ready];
				header = slot.Header;
				payload = slot.Payload;
				return true;
			}

			// A newer publish won the race. The old ready slot is protected by
			// Holding until the next loop claims the newer one.
		}
	}
}

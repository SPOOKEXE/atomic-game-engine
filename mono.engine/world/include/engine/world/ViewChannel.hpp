#pragma once

// One view of one world, published for a compositor to draw.
//
// Three consumers on the roadmap are the same object underneath: a surface
// camera for mirrors, split-screen across two worlds, and any view whose
// producer is not the compositor. All of them are a *view* - produced
// somewhere, buffered, and composited by the client at its own frame rate.
//
// **Three slots and one atomic publish index, not a lock.** A lock is correct
// and couples the two rates: a compositor that stalled a producer would be a
// client stalling a simulation, and the frame budget cannot absorb that. With a
// triple buffer a slow consumer **drops frames instead of throttling the
// world**, which is the behaviour you want - and it makes the remote case
// behave exactly like the local one. The atomics are lock-free and sit inside
// the region, so identical code works across a process boundary with no named
// mutex.
//
// **No backpressure and no queue.** The consumer always takes the newest frame.
// Dropped frames are counted rather than hidden, because a starved view should
// be visible on F5 rather than mysterious.
//
// **The payload is opaque here.** This layer moves bytes, exactly as
// `Envelope` does; L7's `scene::DrawInstance` gives them meaning and the tier
// check keeps L4 from learning what a draw instance is. Carrying a *draw list*
// rather than pixels is what lets a `server`-tier host publish at all - a host
// that published pixels would need a GPU and would stop being server tier.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::world {

	// What a view frame says about itself.
	//
	// Presentation only: nothing here is read by simulation, so none of it has
	// to be deterministic. Letting a view back into the tick would make the
	// simulation depend on the frame rate of whoever was watching.
	//
	// @since v0.2
	struct ViewHeader {
		// The world this is a view of. A name, because it crosses.
		core::Name World;

		// The tick that produced it. A compositor uses this and `Alpha` to
		// interpolate, and to notice a producer that has stopped.
		uint64_t SourceTick = 0;

		// The interpolation position the producer used, 0..1.
		float Alpha = 0.0f;

		// Where the view was taken from.
		core::CFrame Camera;

		// Monotonic per channel. A consumer that sees the same serial twice has
		// been handed a repeat and can skip the work.
		uint32_t Serial = 0;

		// How many payload bytes accompany this header.
		uint32_t PayloadBytes = 0;
	};

	// A triple-buffered slot for one view.
	//
	// One producer and one consumer. Two producers would need a lock, and there
	// is never more than one: a view is published by the world it views.
	//
	// @since v0.2
	class ViewChannel {
	  public:
		// The number of slots. Three is the smallest number that lets a
		// producer write while a consumer reads and still have somewhere to put
		// the next frame.
		static constexpr uint32_t SLOTS = 3;

		// Creates a channel sized for one payload.
		//
		// Slots are reserved at this size, so publishing a frame that fits
		// never allocates - which is what keeps a producer off the allocator
		// inside its own render phase. A frame that does not fit is `Reserve`'s
		// business rather than a refusal; see there for what that costs.
		//
		// @param maximumPayload The payload size to reserve for.
		explicit ViewChannel(size_t maximumPayload);

		// A channel is a rendezvous between two threads and is never copied.
		ViewChannel(const ViewChannel &) = delete;

		// A channel is a rendezvous between two threads and is never assigned.
		ViewChannel &operator=(const ViewChannel &) = delete;

		// Publishes one frame. Never blocks and never fails for want of room.
		//
		// The `Serial` field is filled in here rather than by the caller, so it
		// is monotonic whatever the producer does.
		//
		// @param header  What the frame is. `Serial` is overwritten.
		// @param payload The bytes. Refused when larger than the maximum.
		// @return `false` only when the payload is too large.
		bool Publish(const ViewHeader &header, std::span<const std::byte> payload);

		// Publishes one frame whose bytes are written straight into the slot.
		//
		// For a producer that would otherwise assemble the payload in a buffer
		// of its own only for `Publish` to copy it again: `fill` receives the
		// free slot's `bytes` bytes and writes all of them. Same contract as
		// `Publish` otherwise.
		//
		// @param header What the frame is. `Serial` is overwritten.
		// @param bytes  The payload size. Refused when larger than the maximum.
		// @param fill   Called once with the slot's bytes, on this thread.
		// @return `false` only when the payload is too large.
		template <typename Fill> bool PublishInPlace(const ViewHeader &header, size_t bytes, Fill &&fill) {
			if (bytes > Maximum.load(std::memory_order_relaxed)) return false;
			const uint32_t write = FreeSlot();
			std::vector<std::byte> &payload = Slots[write].Payload;
			payload.resize(bytes);
			fill(std::span<std::byte>(payload));
			Commit(write, header, bytes);
			return true;
		}

		// Opens the free slot for a producer that fills it over several calls,
		// such as a collector that copies rows straight into it. `Close`
		// publishes it; opening again first abandons it. The consumer never
		// sees an open slot. The bytes stay where they are through the next
		// publish (the slot is then published or held), so the producer may
		// keep reading them until the publish after that one.
		//
		// @param bytes The payload size. Refused when larger than the maximum.
		// @return The slot's bytes, or an empty span when refused.
		// @since v0.27
		std::span<std::byte> Open(size_t bytes);

		// Which of the `SLOTS` slots `Open` returned, for a producer that notes what it
		// left in each of them. `SLOTS` when none is open. A slot opened again at the size
		// it had holds the bytes it was closed with.
		//
		// @since v0.28
		uint32_t OpenedSlot() const {
			return Opened == NONE ? SLOTS : Opened;
		}

		// Publishes the slot `Open` returned.
		//
		// @param header What the frame is. `Serial` is overwritten.
		// @return `false` when no slot is open.
		// @since v0.27
		bool Close(const ViewHeader &header);

		// Takes the newest frame, if one has arrived since the last call.
		//
		// @param header  Filled with the frame's header.
		// @param payload Filled with the frame's bytes, keeping its capacity.
		// @return `false` when nothing new has been published.
		bool Acquire(ViewHeader &header, std::vector<std::byte> &payload);

		// Borrows the newest frame without copying its payload.
		//
		// The returned bytes stay valid until this consumer calls `Borrow` again
		// or destroys the channel. When no newer frame exists, `false` is
		// returned and both outputs stay unchanged.
		//
		// **One consumer, and it must not mix this with `Acquire`.** Borrowing
		// keeps one of the three slots claimed between calls. That is what the
		// third slot is for: the producer can still replace the published frame
		// without touching the frame the consumer is drawing. Calling `Acquire`
		// from a second consumer would release a slot while the first still holds
		// a pointer into it.
		//
		// @param header  Filled from the newest or retained frame.
		// @param payload Points at that frame's bytes until the next `Borrow`.
		// @return `true` when a newer frame was borrowed.
		// @since v0.22
		bool Borrow(ViewHeader &header, std::span<const std::byte> &payload);

		// Whether a frame is waiting.
		//
		// @return `true` when Acquire would return one.
		bool Ready() const {
			return Published_.load(std::memory_order_acquire) != NONE;
		}

		// How many frames have been published.
		//
		// @return The publish count.
		uint64_t Frames() const {
			return Count.load(std::memory_order_relaxed);
		}

		// How many frames were published and never taken.
		//
		// The number worth putting on F5: a figure that climbs is a compositor
		// that cannot keep up with a producer, which is a tuning problem rather
		// than a bug - but only if somebody can see it.
		//
		// @return The dropped count.
		uint64_t Dropped() const {
			return Drops.load(std::memory_order_relaxed);
		}

		// Raises the ceiling so larger frames are accepted.
		//
		// **The producer's to call, and only the producer's.** It moves a
		// number and reserves nothing: each slot grows on the next publish that
		// writes it, and `Publish` only ever writes the one slot that is
		// neither published nor being read. Reserving all three here would
		// touch a buffer the consumer may be copying out of, which is a data
		// race with a plausible-looking body.
		//
		// So the cost of a raise is at most three reallocations, one per slot,
		// spread over the next three publishes - and then never again at that
		// size. That is the trade this class was originally written to avoid,
		// taken deliberately: a fixed ceiling means a world that outgrows it
		// stops being drawn at all, and a frame nobody can see is worse than a
		// frame that cost an allocation.
		//
		// **Raise in steps, not to the exact size.** A caller that reserved
		// precisely what this frame needed would allocate again on the next
		// frame that added one instance, which is the per-frame allocation this
		// is trying not to have.
		//
		// @param maximumPayload The new ceiling. A smaller value is ignored:
		//        shrinking would mean freeing capacity a slot the consumer
		//        holds is still using.
		void Reserve(size_t maximumPayload);

		// The largest payload this channel accepts.
		//
		// @return The maximum in bytes.
		size_t MaximumPayload() const {
			return Maximum.load(std::memory_order_relaxed);
		}

		// How many times the ceiling has been raised.
		//
		// **Worth reading rather than merely being available.** A number that
		// settles is a world that found its size; one that keeps climbing is a
		// world whose draw list grows without bound, and the growth here is the
		// only place that is visible before the machine runs out of memory.
		//
		// @return The raise count.
		uint64_t Growths() const {
			return Grown.load(std::memory_order_relaxed);
		}

	  private:
		// The value meaning "no slot".
		static constexpr uint32_t NONE = 0xFFFFFFFFu;

		// The slot that is neither published nor being read.
		uint32_t FreeSlot() const;

		// Stamps a written slot's header and makes it the published frame.
		void Commit(uint32_t write, const ViewHeader &header, size_t bytes);

		struct Slot {
			ViewHeader Header;
			std::vector<std::byte> Payload;
		};

		// The slot holding the newest published frame, or NONE.
		std::atomic<uint32_t> Published_{NONE};

		// The slot the consumer is copying out of, or NONE. Claimed *before*
		// the published slot is cleared, so there is no window in which a slot
		// belongs to neither side and the producer could overwrite it mid-read.
		std::atomic<uint32_t> Holding{NONE};

		std::atomic<uint64_t> Count{0};
		std::atomic<uint64_t> Drops{0};

		uint32_t NextSerial = 1;

		// The slot `Open` handed out, and its size, until `Close`.
		uint32_t Opened = NONE;
		size_t OpenedBytes = 0;

		// Atomic because `MaximumPayload` is a question either side may ask,
		// even though only the producer answers `Reserve`. Relaxed on both: it
		// orders nothing, and a consumer reading a stale ceiling is reading a
		// number it does not act on.
		std::atomic<size_t> Maximum{0};
		std::atomic<uint64_t> Grown{0};
		Slot Slots[SLOTS];
	};
}

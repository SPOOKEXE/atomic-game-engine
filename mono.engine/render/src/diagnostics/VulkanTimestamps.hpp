#pragma once

// Nonblocking per-pass GPU timestamps for SDL's Vulkan backend.
//
// The private queue descriptor supplies native handles when enabled. Ordinary
// SDL uses pinned backend prefixes for the graphics queue only. A submodule
// update must revalidate that fallback. Failed probes disable GPU timing.

#include <cstddef>
#include <cstdint>
#include <unordered_map>

struct SDL_GPUCommandBuffer;
struct SDL_GPUDevice;
struct AtomicGpuQueuesV1;

namespace engine::render {

	// Which frames the device times: one in `rate` of each view's own. Hosts draw
	// their views in turn, so a count over all frames can fall on the same views for
	// ever and never on the others.
	class TimingTurns {
	  public:
		// The most views counted. One more starts every count again.
		static constexpr size_t MAXIMUM_VIEWS = 256;

		// Counts one frame of a view and says whether to time it. A view stays due
		// until `Taken`, so a frame that found no free query pool is made up for.
		bool Due(size_t view, uint32_t rate) {
			if (rate == 0) return false;
			if (Waited.size() >= MAXIMUM_VIEWS && !Waited.contains(view)) Waited.clear();
			const auto [waited, fresh] = Waited.try_emplace(view, rate);
			if (!fresh && waited->second < rate) waited->second++;
			return waited->second >= rate;
		}

		void Taken(size_t view) {
			if (const auto waited = Waited.find(view); waited != Waited.end()) waited->second = 0;
		}

	  private:
		// Frames of each view since its last timed one.
		std::unordered_map<size_t, uint32_t> Waited;
	};

	class VulkanTimestamps {
	  public:
		// Marks a slot's pool holds when first made. The eight-view recording
		// benchmark needs 202.
		static constexpr uint32_t INITIAL_MARKS = 256;
		// The most marks a pool grows to, and the "no mark" value `Mark` returns
		// when a write was dropped. A slot that overflowed doubles its pool the
		// next time `Begin` hands it out, so a dropped frame is followed by a
		// complete one instead of every later frame dropping the same marks.
		static constexpr uint32_t MARKS = 1024;
		static constexpr uint32_t SLOTS = 4;
		static constexpr uint32_t NO_SLOT = SLOTS;

		~VulkanTimestamps();
		// A failed backend teardown forgets handles without issuing calls on a destroyed device.
		void Shutdown(bool resourcesRetired = true);

		bool Probe(SDL_GPUDevice *device, uint32_t queue = 0);

		// The Vulkan device and a device-level function, for another query
		// type sharing this probe's access to SDL's Vulkan backend. Null until
		// `Probe` succeeds.
		void *DeviceHandle() const {
			return Device;
		}
		void *DeviceFunction(const char *name) const;

		// The `VkCommandBuffer` behind an SDL command buffer, or null.
		void *NativeCommand(SDL_GPUCommandBuffer *command) const;

		bool Ready() const {
			return Pools[0] != nullptr;
		}

		// Whether a `VkPhysicalDeviceType` is a processor that draws, and no card.
		static bool IsProcessor(uint32_t deviceType);

		// Whether the probed device said so of itself. False for a card, and for any
		// device that could not be asked.
		bool OnProcessor() const {
			return Processor;
		}

		// Collects one completed slot without waiting and makes it reusable. Times
		// are nanoseconds relative to the slot's first timestamp, including wrap.
		bool Collect(uint32_t slot, double *times, uint32_t &count);

		// Starts marks in a free slot. `avoid` names a slot whose reset is already
		// recorded in a later command buffer and therefore cannot carry earlier
		// work. Returns NO_SLOT when every usable slot is in flight.
		uint32_t Begin(SDL_GPUCommandBuffer *command, uint32_t avoid = NO_SLOT);
		uint32_t Mark(SDL_GPUCommandBuffer *command);
		void Submitted(uint32_t slot);
		// Discards recorded marks. Caller ensures no command using this slot remains
		// in GPU flight, either because none was submitted or the device was drained.
		void Abandon(uint32_t slot);

		// Marks the slot's pool holds now. Grows after an overflow, up to MARKS.
		uint32_t Capacity(uint32_t slot) const {
			return slot < SLOTS ? Capacities[slot] : 0;
		}

		bool Pending(uint32_t slot) const {
			return slot < SLOTS && InFlight[slot];
		}

		static double Between(const double *times, uint32_t from, uint32_t to);

	  private:
		bool Remake(uint32_t slot, uint32_t capacity);

		void *Device = nullptr;
		void *Pools[SLOTS]{};
		bool InFlight[SLOTS]{};
		uint32_t Counts[SLOTS]{};
		uint32_t Capacities[SLOTS]{};
		// Capacity the slot's pool is remade at on its next `Begin`.
		uint32_t Wanted[SLOTS]{};
		// The first tick `Collect` last read from the slot's pool. Until the device has
		// run the next command's reset, the pool still answers with those.
		uint64_t LastTicks[SLOTS]{};
		double Period = 0.0;
		uint64_t TimestampMask = ~uint64_t{0};
		uint32_t Queue = 0;
		bool Processor = false;
		const AtomicGpuQueuesV1 *QueueApi = nullptr;
		uint32_t Active = NO_SLOT;
		uint32_t Used = 0;

		void *CreateQueryPool = nullptr;
		void *DestroyQueryPool = nullptr;
		void *CmdResetQueryPool = nullptr;
		void *CmdWriteTimestamp = nullptr;
		void *GetQueryPoolResults = nullptr;
		void *GetDeviceProcAddr = nullptr;
	};
}

#pragma once

// A recording of what virtual devices committed, and its replay.
//
// A trace holds typed samples and cancellations by tick, and nothing that made them:
// no raw data, no callback, no socket. So a replay needs neither the producer nor the
// model behind it, and gives scripts and actions the same values on the same ticks.
//
// The devices themselves are not in it. The game makes them again, as it did when the
// trace was taken, and each entry finds its device by its names.
//
// @tier L7 · shared
// @since v0.28

#include <engine/scene/devices/VirtualDevices.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Most entries in one trace: an hour of one hand at 60 samples a second, and more.
	inline constexpr size_t MAX_DEVICE_TRACE_ENTRIES = 1u << 18;
	// Most devices one trace names, those that ended included.
	inline constexpr size_t MAX_DEVICE_TRACE_DEVICES = 1024;
	// Largest encoded trace that is read.
	inline constexpr size_t MAX_DEVICE_TRACE_BYTES = 64u * 1024u * 1024u;

	// A device as a trace names it.
	struct VirtualDeviceTraceDevice {
		// What it is found by.
		//@{
		std::string Definition;
		std::string Name;
		uint32_t LocalPlayer = 1;
		//@}
		// What its samples were checked against. A device with another shape plays nothing.
		//@{
		uint32_t SchemaRevision = 1;
		std::vector<std::pair<std::string, VirtualDeviceValueType>> Fields;
		//@}

		// Whether two are one device of one shape.
		bool operator==(const VirtualDeviceTraceDevice &other) const = default;
	};

	// One commit or one cancellation.
	struct VirtualDeviceTraceEntry {
		// Ticks after the trace began.
		uint64_t Tick = 0;
		// Which of the trace's devices.
		uint32_t Device = 0;
		// `Connected` for a sample, `Stale` or `Disconnected` for a cancellation.
		VirtualDeviceStatus Status = VirtualDeviceStatus::Connected;
		// Why, for a cancellation.
		std::string Reason;
		// The order it was taken in, for a sample.
		uint64_t Admission = 0;
		// What the producer said, for a sample.
		VirtualDeviceSource Source;
		// One value for each field, for a sample.
		std::vector<VirtualDeviceValue> Values;

		// Whether two say the same.
		bool operator==(const VirtualDeviceTraceEntry &other) const;
	};

	// Everything recorded.
	struct VirtualDeviceTrace {
		std::vector<VirtualDeviceTraceDevice> Devices;
		// In the order they happened.
		std::vector<VirtualDeviceTraceEntry> Entries;
		// How long it is.
		uint64_t Ticks = 0;
		// Whether a limit or a recorder that looked too seldom left something out.
		bool Incomplete = false;

		// Whether two are the same recording.
		bool operator==(const VirtualDeviceTrace &other) const = default;
	};

	// The bytes of a trace. The same trace gives the same bytes.
	std::vector<std::byte> EncodeVirtualDeviceTrace(const VirtualDeviceTrace &trace);

	// Reads a trace, or nothing when the bytes are not one. Safe on hostile bytes.
	std::optional<VirtualDeviceTrace> DecodeVirtualDeviceTrace(std::span<const std::byte> bytes);

	// Takes a trace of a world. The host calls `Follow` once per frame.
	//
	// @since v0.28
	class VirtualDeviceRecorder {
	  public:
		// Begins. A device that is connected already starts the trace with its values.
		void Start(const VirtualDeviceRegistry &registry, uint64_t tick);
		// Adds what happened since the last call.
		void Follow(const VirtualDeviceRegistry &registry);
		// Ends and gives the trace out.
		VirtualDeviceTrace Finish(uint64_t tick);
		// Whether it has begun and not ended.
		bool Recording() const {
			return Running;
		}
		// How much there is so far.
		size_t Entries() const {
			return Taken.Entries.size();
		}

	  private:
		VirtualDeviceTraceEntry *Add(const VirtualDevice &device, uint64_t tick);

		VirtualDeviceTrace Taken;
		// Which trace device each handle is.
		std::vector<std::pair<ecs::Entity, uint32_t>> Known;
		uint64_t Began = 0;
		uint64_t Cursor = 0;
		bool Running = false;
	};

	// The trace a world is playing. While it is there and not over, nothing else feeds,
	// ends or outlasts a device: what the trace says is all that happens.
	//
	// @since v0.28
	class VirtualDevicePlayback {
	  public:
		VirtualDevicePlayback() = default;
		// @param tick The tick that stands for the trace's first.
		VirtualDevicePlayback(VirtualDeviceTrace trace, uint64_t tick);

		// Plays the next entry that is due on a device of one runtime.
		//
		// @return False when there is none.
		bool Step(VirtualDeviceRegistry &registry, uint64_t runtime, uint64_t tick);

		// Whether the trace has come to its end. Its last tick is still a part of it.
		bool Finished(uint64_t tick) const {
			return tick >= Start && tick - Start > Trace.Ticks && First >= Trace.Entries.size();
		}
		// Entries played, and entries whose device was not there or had another shape.
		//@{
		size_t Played() const {
			return PlayedCount;
		}
		size_t Skipped() const {
			return SkippedCount;
		}
		//@}

	  private:
		VirtualDeviceTrace Trace;
		std::vector<bool> Done;
		uint64_t Start = 0;
		size_t First = 0;
		size_t PlayedCount = 0;
		size_t SkippedCount = 0;
	};

	// Begins to play a trace in a world, at the tick it is on. Replaces one that plays.
	void PlayVirtualDeviceTrace(ecs::Store &store, VirtualDeviceTrace trace);

	// The trace a world plays, or null when it has none or it is over.
	VirtualDevicePlayback *PlayingDeviceTrace(ecs::Store &store);
}

#pragma once

// `VirtualDeviceService`: raw data in, typed device state and signals out.
//
// `scene::VirtualDeviceRegistry` holds the devices. This file holds the three
// things around it that need a script runtime: the bounded queue of raw samples,
// the callbacks that turn raw data into typed values, and the pump that runs
// both at the start of a tick and tells every subscriber what changed.
//
// Nothing here knows which virtual machine it serves. An adapter gives the pump
// a `ScriptCall`, and the pump calls back through it.
// @tier L9 · shared
// @since v0.28

#include <engine/ecs/Entity.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/Signals.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::script {
	class ScriptCall;
	struct ServiceMethod;
	struct ServiceProperty;
	struct ServiceSurface;

	// Most raw samples one device may have waiting.
	inline constexpr size_t MAX_PENDING_DEVICE_SAMPLES = 32;
	// Most raw samples one runtime may have waiting.
	inline constexpr size_t MAX_PENDING_RUNTIME_SAMPLES = 256;
	// Largest raw sample, its metadata included, by `MeasureRawSample`.
	inline constexpr size_t MAX_RAW_SAMPLE_BYTES = 64u * 1024u;
	// Most raw bytes one runtime may have waiting.
	inline constexpr size_t MAX_PENDING_RUNTIME_BYTES = 1024u * 1024u;
	// Deepest table inside a table a raw sample may hold.
	inline constexpr uint32_t MAX_RAW_SAMPLE_DEPTH = 8;
	// Most values a raw sample may hold, counting every item and every entry.
	inline constexpr size_t MAX_RAW_SAMPLE_ENTRIES = 1024;
	// Most transitions one runtime delivers in one pump. The rest wait a tick.
	inline constexpr size_t MAX_DEVICE_DELIVERIES = 2048;

	// The size of a raw value by the rule the limits are written in.
	struct RawSampleSize {
		// One for each value, eight for each number, four for each float inside a
		// datatype, and the bytes of every string and every key.
		size_t Bytes = 0;
		// Every item and every entry, at any depth.
		size_t Entries = 0;
		// Tables inside tables. A plain value is 0.
		uint32_t Depth = 0;
	};

	// Measures a raw value.
	RawSampleSize MeasureRawSample(const ScriptValue &value);

	// One raw sample on its way to a device.
	struct PendingDeviceSample {
		// Where it goes.
		ecs::Entity Device;
		// The runtime that owns the device.
		uint64_t Runtime = 0;
		// The order it was taken in, across every device of the world.
		uint64_t Admission = 0;
		// What it counts against the runtime's limit.
		size_t Bytes = 0;
		// What the producer sent.
		ScriptValue Raw;
		// What the producer said about it, as the callback sees it.
		ScriptValue Metadata;
		// The parts of the metadata the registry understands.
		scene::VirtualDeviceSource Source;
	};

	// Raw samples waiting for the next pump of the runtime that owns their device.
	class VirtualDeviceIngress {
	  public:
		// Queues a sample, or says which limit refused it.
		//
		// The device's own counters are raised either way the registry can see.
		scene::VirtualDeviceRefusal Push(
			scene::VirtualDeviceRegistry &registry,
			const scene::VirtualDevice &device,
			ScriptValue raw,
			ScriptValue metadata,
			scene::VirtualDeviceSource source
		);

		// Takes everything a runtime has waiting, in admission order. What is
		// pushed afterwards waits for the next call.
		std::vector<PendingDeviceSample> Take(uint64_t runtime);

		// Drops everything a device has waiting.
		void Clear(ecs::Entity device);

		// How many samples a device has waiting.
		size_t Pending(ecs::Entity device) const;
		// Whether a sample of this source session waits for a device.
		bool WaitsFor(ecs::Entity device, std::string_view session) const;
		// How many raw bytes a device has waiting.
		size_t PendingBytes(ecs::Entity device) const;
		// How many samples are waiting in the world.
		size_t Size() const {
			return Waiting.size();
		}
		// The next admission number, for a sample that never waits here.
		uint64_t Admit() {
			return ++LastAdmission;
		}

		// Remembers a runtime that owns something here for as long as it lives.
		void Remember(uint64_t runtime, std::weak_ptr<const int> life);
		// Forgets the runtimes that are gone and says which they were.
		std::vector<uint64_t> TakeGone();

	  private:
		std::vector<std::pair<uint64_t, std::weak_ptr<const int>>> Owners;
		std::vector<PendingDeviceSample> Waiting;
		uint64_t LastAdmission = 0;
	};

	// What a script holds: a definition or a device, to write or only to read.
	struct VirtualDeviceHandle {
		// Which of the two it names.
		enum class Kind : uint8_t {
			// Nothing.
			None,
			// `Id` is a definition's serial.
			Definition,
			// `Id` is a device's entity.
			Device,
		};
		// What it names.
		Kind What = Kind::None;
		// Whether it may write. `CreateDevice` and `DefineDevice` give this one out.
		bool Producer = false;
		// Which one.
		uint64_t Id = 0;

		// Whether two handles name the same thing. The right to write is not part of it.
		bool operator==(const VirtualDeviceHandle &other) const {
			return What == other.What && Id == other.Id;
		}
	};

	// One argument of a device signal.
	using VirtualDeviceArgument = std::variant<ScriptValue, VirtualDeviceHandle>;

	// One runtime's callbacks and how far it has read the registry's transitions.
	class VirtualDeviceHost {
	  public:
		// The callback a device will use from the next pump.
		std::optional<CallbackRef> CallbackOf(ecs::Entity device) const;
		// Replaces it. The old one stays usable until the pump under way has ended.
		void SetCallback(ecs::Entity device, std::optional<CallbackRef> callback);
		// Forgets a callback the adapter is about to release itself.
		void DropCallback(CallbackRef callback);
		// The callbacks nobody needs any more, for the adapter to release. None while a pump runs.
		std::vector<CallbackRef> TakeReleased();
		// Marks what the pump under way still holds for a device as not to be used.
		void Discard(ecs::Entity device);
		// Whether `Discard` named this device during this pump.
		bool Discarded(ecs::Entity device) const;
		// Opens a pump: replaced callbacks are kept until `EndPump`.
		void BeginPump();
		// Closes it.
		void EndPump();

		// The last transition this runtime delivered.
		uint64_t Cursor = 0;
		// Transitions that went by before this runtime read them.
		uint64_t Missed = 0;

		// Places the cursor. A runtime calls this once as it opens, so that it hears
		// what happens from then on and nothing from before.
		void Start(ecs::Store &store);

		// Expires with the runtime, which is how a world learns that it is gone.
		std::weak_ptr<const int> Life() const {
			return Alive;
		}

	  private:
		std::vector<std::pair<ecs::Entity, CallbackRef>> Callbacks;
		std::vector<CallbackRef> Released;
		std::vector<ecs::Entity> Dropped;
		bool Pumping = false;
		std::shared_ptr<const int> Alive = std::make_shared<const int>(0);
	};

	// Queues a raw sample for a device, unless the world is out of focus or a limit refuses it.
	//
	// The one way in for a script and for a host bridge.
	scene::VirtualDeviceRefusal QueueDeviceSample(
		ecs::Store &store,
		ecs::Entity device,
		ScriptValue raw,
		ScriptValue metadata,
		scene::VirtualDeviceSource source
	);

	// Runs one runtime's share of the device work for one tick.
	//
	// Ends devices whose script has gone, cancels on focus loss, takes the raw
	// samples that were waiting, turns each into a committed sample, sends silent
	// devices stale and delivers every transition this runtime has not seen.
	//
	// @param call An adapter's call with no arguments, used to reach the runtime.
	// @return The first handler error, or empty.
	std::string PumpVirtualDevices(ScriptCall &call);

	// Ends everything a stopped script owns, at once.
	void StopVirtualDevices(ScriptCall &call, ecs::Entity script);

	// Ends everything that runtimes which are gone still own.
	//
	// A runtime may end on a thread that does not own the world, or after the world
	// has, so it cannot do this itself. Every pump does it, and so does a runtime as
	// it opens. A host that reads devices with no script running calls it first.
	void ReapEndedRuntimes(ecs::Store &store);

	// Makes `ReapEndedRuntimes` look after the calling runtime from now on. Everything a
	// runtime owns in the world's queues is claimed after this.
	void RememberRuntime(ScriptCall &call);

	// Turns the metadata a producer gave into what the registry understands.
	//
	// @param reason Set to words when the answer is false.
	bool ReadDeviceSource(const ScriptValue &metadata, scene::VirtualDeviceSource &out, std::string &reason);

	// Turns a record of named values into typed ones, or says which name is wrong.
	//
	// @param out Views into `record`, which has to outlive them.
	scene::VirtualDeviceResult
	ReadDeviceRecord(const ScriptValue &record, std::vector<scene::VirtualDeviceInput> &out);

	// The methods of a definition handle or of a device handle.
	std::span<const ServiceMethod> VirtualDeviceHandleMethods(VirtualDeviceHandle::Kind kind);
	// The readable, and sometimes writable, names of a handle. A signal is one of them.
	std::span<const ServiceProperty> VirtualDeviceHandleProperties(VirtualDeviceHandle::Kind kind);

	// Every signal a device handle has, for an adapter that drops a subject.
	std::span<const SignalKind> VirtualDeviceSignals();

	// Whether a handler of this signal has to answer at once and may not wait.
	bool AnswersAtOnce(SignalKind kind);

	// Names the queue resource. It is never saved.
	void RegisterVirtualDeviceComponents();

	// The service's row in the catalogue.
	const ServiceSurface &VirtualDeviceServiceSurface();
}

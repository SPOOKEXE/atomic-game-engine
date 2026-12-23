#pragma once

// Virtual devices: controllers a script or a host bridge feeds, held by the world.
//
// A definition names a schema of up to 32 typed values. A device is one instance
// of a definition with its own state, status and counters. Every script runtime
// of a world reads this one registry, so a second runtime cannot make a second
// `Singleton` or see other values than the first.
//
// This file holds typed state only. The queue of raw data and the callbacks that
// turn it into typed values belong to `script`, and a socket belongs to the host.
// Nothing here is saved or replicated.
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Most declared values in one definition, and so in one device and one sample.
	inline constexpr size_t MAX_VIRTUAL_DEVICE_VALUES = 32;
	// Most live devices in one world, disconnected ones included.
	inline constexpr size_t MAX_VIRTUAL_DEVICES = 32;
	// Most definitions in one world, unused ones included.
	inline constexpr size_t MAX_VIRTUAL_DEVICE_DEFINITIONS = 32;
	// Longest definition, device, field, profile or session name, in UTF-8 bytes.
	inline constexpr size_t MAX_VIRTUAL_DEVICE_NAME_BYTES = 64;
	// Local player slots a device may belong to, numbered from 1.
	inline constexpr uint32_t MAX_VIRTUAL_DEVICE_PLAYERS = 8;
	// Ticks without a committed sample before a device goes stale, unless its creator says otherwise.
	inline constexpr uint32_t DEFAULT_VIRTUAL_DEVICE_STALE_TICKS = 60;
	// Longest stale limit a creator may ask for: ten minutes at 60 ticks a second.
	inline constexpr uint32_t MAX_VIRTUAL_DEVICE_STALE_TICKS = 36000;
	// Transitions kept for script runtimes that have not read them yet.
	inline constexpr size_t MAX_VIRTUAL_DEVICE_EVENTS = 1024;

	// What one declared value holds.
	enum class VirtualDeviceValueType : uint8_t {
		// A button, a flag or a recognised gesture.
		Boolean,
		// A trigger, a grip strength or a confidence.
		Scalar,
		// A stick or a pointer.
		Vector2,
		// A landmark, a velocity or a direction.
		Vector3,
		// A transform with a validity flag for its position and one for its orientation.
		Pose,
		// Number of kinds.
		Count,
	};

	// How many live devices a definition allows in one local player's scope.
	enum class VirtualDeviceMultiplicity : uint8_t {
		// At most one.
		Singleton,
		// Several, each with its own name.
		Multiple,
		// Number of modes.
		Count,
	};

	// Where a device is in its life.
	enum class VirtualDeviceStatus : uint8_t {
		// Registered, with no valid sample yet.
		Created,
		// Its last sample is recent enough to use.
		Connected,
		// No sample came within its stale limit.
		Stale,
		// Cut by its owner, by focus loss or by the loss of its source session.
		Disconnected,
		// Gone. Its handles reach nothing.
		Destroyed,
		// Number of states.
		Count,
	};

	// Why a request on the registry was refused. `None` is success.
	enum class VirtualDeviceRefusal : uint8_t {
		None,
		AlreadyExists,
		NotFound,
		NotOwner,
		InUse,
		InvalidName,
		InvalidSchema,
		InvalidOptions,
		DefinitionLimit,
		DeviceLimit,
		NotFocused,
		Destroyed,
		DuplicateSequence,
		OldSession,
		UnknownField,
		MissingField,
		WrongType,
		NotFinite,
		InvalidTransform,
		OutOfRange,
		QueueFull,
		RuntimeQueueFull,
		SampleTooLarge,
		RuntimeBytesFull,
		TooDeep,
		TooManyEntries,
		UnsupportedValue,
		PreprocessFailed,
		Replaying,
		Count,
	};

	// The registered name of a value kind, as `Enum.VirtualDeviceValueType` spells it.
	std::string_view Describe(VirtualDeviceValueType type);
	// The registered name of a multiplicity, as `Enum.VirtualDeviceDefinitions` spells it.
	std::string_view Describe(VirtualDeviceMultiplicity multiplicity);
	// The registered name of a status, as `Enum.VirtualDeviceStatus` spells it.
	std::string_view Describe(VirtualDeviceStatus status);
	// The stable word scripts and logs see for a refusal.
	std::string_view Describe(VirtualDeviceRefusal refusal);

	// A tracked transform. Each half may be lost on its own while the other stays good.
	struct VirtualPose {
		// Where the tracked thing is, in the space its field declares.
		core::CFrame Frame;
		// Whether the position may be used.
		bool PositionValid = false;
		// Whether the orientation may be used.
		bool OrientationValid = false;

		// Exact equality, which is what decides whether a value changed.
		bool operator==(const VirtualPose &other) const;
	};

	// One typed value. The order of the alternatives is the order of `VirtualDeviceValueType`.
	using VirtualDeviceValue = std::variant<bool, double, core::Vector2, core::Vector3, VirtualPose>;

	// The kind a value holds.
	inline VirtualDeviceValueType TypeOf(const VirtualDeviceValue &value) {
		return static_cast<VirtualDeviceValueType>(value.index());
	}

	// The value a kind starts from when its field declares no default.
	VirtualDeviceValue EmptyVirtualDeviceValue(VirtualDeviceValueType type);

	// One declared value of a definition.
	struct VirtualDeviceField {
		// Stable name. Fields are kept in the byte order of their names.
		std::string Name;
		// What it holds.
		VirtualDeviceValueType Type = VirtualDeviceValueType::Boolean;
		// The neutral value a device starts from and returns to when it is cancelled.
		VirtualDeviceValue Default = false;
		// Whether a sample may leave it out, which sets it to `Default`.
		bool Optional = false;
		// Lowest allowed number, applied to each component of a vector.
		std::optional<double> Minimum{};
		// Highest allowed number, applied to each component of a vector.
		std::optional<double> Maximum{};
		// What one unit means, for people and tools. Not interpreted.
		std::string Units{};
		// Which coordinate space it is in, for people and tools. Not interpreted.
		std::string Space{};

		// Whether two declarations are the same declaration.
		bool operator==(const VirtualDeviceField &other) const = default;
	};

	// The immutable shape every device of a definition shares.
	struct VirtualDeviceSchema {
		// Declared values, sorted by name.
		std::vector<VirtualDeviceField> Fields;
		// Grows when the creator replaces the schema.
		uint32_t Revision = 1;

		// The position of a field, or `Fields.size()` when there is none of that name.
		size_t IndexOf(std::string_view name) const;
	};

	// Which runtime and which script made something. A zero runtime owns nothing.
	struct VirtualDeviceOwner {
		// `ScriptCall::RuntimeIdentity`.
		uint64_t Runtime = 0;
		// The script whose code was running, or null for the command bar and for hosts.
		ecs::Entity Script{};

		// Whether two owners are the same script in the same runtime.
		bool operator==(const VirtualDeviceOwner &other) const = default;
	};

	// The answer of a registry request, with words for the person who asked.
	struct VirtualDeviceResult {
		// `None` when it worked.
		VirtualDeviceRefusal Refusal = VirtualDeviceRefusal::None;
		// What was wrong, naming the field or the name.
		std::string Detail;

		// Whether it worked.
		explicit operator bool() const {
			return Refusal == VirtualDeviceRefusal::None;
		}
	};

	// How one field of one device is corrected before its range is checked.
	struct VirtualDeviceFieldProfile {
		// Which field it corrects.
		std::string Field;
		// Multiplies the raw value. X alone for a scalar, X and Y for a `Vector2`.
		core::Vector3 Scale{1.0f, 1.0f, 1.0f};
		// Added after the scale.
		core::Vector3 Offset;
		// Lengths at or below this become zero. Nothing else is rescaled.
		double Deadzone = 0.0;
		// Applied last to a `Vector3` or a `Pose`: tracking space to the space the game uses.
		std::optional<core::CFrame> Transform;
		// For a `Boolean`: the scalar field it is worked out from, or empty.
		std::string From;
		// The scalar at which `From` turns the field on.
		double Press = 0.0;
		// The scalar below which `From` turns it off again.
		double Release = 0.0;
		// For a `Boolean`: ticks after a change in which another change is ignored.
		uint32_t DebounceTicks = 0;
	};

	// A named set of corrections, such as one for each desk a tracker stands on.
	struct VirtualDeviceProfile {
		// Shown in the device's status.
		std::string Name;
		// At most one entry for each field.
		std::vector<VirtualDeviceFieldProfile> Fields;
	};

	// What a creator chooses about one device.
	struct VirtualDeviceOptions {
		// Unique in its definition and player slot. Empty takes the definition's name.
		std::string Name;
		// Which local player's scope it is in, from 1.
		uint32_t LocalPlayer = 1;
		// Ticks without a committed sample before it goes stale.
		uint32_t StaleAfterTicks = DEFAULT_VIRTUAL_DEVICE_STALE_TICKS;
		// Made by a server for its own use, hidden from every client runtime.
		bool ServerLocal = false;
		// The host bridge source allowed to feed it, or empty for scripts only. One live device takes a
		// source.
		std::string ExternalSource{};
		// Corrections, or an empty name for none.
		VirtualDeviceProfile Profile{};
	};

	// Where a sample came from, as its producer describes it.
	struct VirtualDeviceSource {
		// Orders packets inside one session. Not above the last one means refused.
		std::optional<uint64_t> Sequence;
		// The producer's own clock in seconds. Shown and recorded, never used to order.
		std::optional<double> Timestamp;
		// Which run of the producer sent it. A new one ends the old one.
		std::string Session;
	};

	// One complete set of values. Never changed once made, so readers share it.
	struct VirtualDeviceSample {
		// One value for each field, in schema order.
		std::vector<VirtualDeviceValue> Values;
		// How many samples this device has committed, this one included.
		uint64_t Sequence = 0;
		// The host's admission number, which is the order samples were taken in.
		uint64_t Admission = 0;
		// The tick it was committed on.
		uint64_t Tick = 0;
		// Counts the device's connections. A cancellation ends one.
		uint32_t SessionGeneration = 0;
		// The schema it was checked against.
		uint32_t SchemaRevision = 1;
		// What the producer said about it.
		VirtualDeviceSource Source;
		// Whether these are neutral values put in place by a cancellation.
		bool Cancelled = false;
	};

	// What happened to a device, in the order it happened.
	enum class VirtualDeviceEventKind : uint8_t {
		// A sample was committed.
		Data,
		// The status changed without a sample.
		Status,
		// A sample was refused, or a callback failed.
		Error,
	};

	// One transition. A script runtime expands it into its signals.
	struct VirtualDeviceEvent {
		// Counts every transition of this registry from 1.
		uint64_t Index = 0;
		// What happened.
		VirtualDeviceEventKind Kind = VirtualDeviceEventKind::Data;
		// The device it happened to, alive or not.
		ecs::Entity Device;
		// Its status before.
		VirtualDeviceStatus Before = VirtualDeviceStatus::Created;
		// Its status after.
		VirtualDeviceStatus After = VirtualDeviceStatus::Created;
		// Why, for a status change or an error.
		std::string Reason;
		// Words for a person, for an error.
		std::string Message;
		// The tick it happened on.
		uint64_t Tick = 0;
		// The values after.
		std::shared_ptr<const VirtualDeviceSample> Sample;
		// The values before.
		std::shared_ptr<const VirtualDeviceSample> Previous;
		// The schema both were made with.
		std::shared_ptr<const VirtualDeviceSchema> Schema;
	};

	// Bounded counters for one device.
	struct VirtualDeviceDiagnostics {
		// Samples committed.
		uint64_t Accepted = 0;
		// Samples refused by type, range, field or a failing callback.
		uint64_t Rejected = 0;
		// Samples a callback dropped on purpose.
		uint64_t Dropped = 0;
		// Samples refused for their sequence or their session.
		uint64_t Reordered = 0;
		// Samples refused at the queue.
		uint64_t Refused = 0;
		// Times the device was cancelled by any cause.
		uint64_t Cancellations = 0;
		// Why the last sample was refused.
		VirtualDeviceRefusal LastRefusal = VirtualDeviceRefusal::None;
		// Words for that refusal.
		std::string LastMessage;
	};

	// The lowest and highest number a field has committed.
	struct VirtualDeviceObservedRange {
		// Lowest component seen.
		double Minimum = 0.0;
		// Highest component seen.
		double Maximum = 0.0;
		// Whether anything was seen.
		bool Seen = false;
	};

	// One registered definition.
	struct VirtualDeviceDefinition {
		// Never reused in one registry, so an old handle cannot reach a new definition.
		uint64_t Serial = 0;
		// Unique in the world.
		std::string Name;
		// How many devices it allows.
		VirtualDeviceMultiplicity Multiplicity = VirtualDeviceMultiplicity::Multiple;
		// Shared with every device and every event.
		std::shared_ptr<const VirtualDeviceSchema> Schema;
		// Who may replace or destroy it: the first of `Users` still running.
		VirtualDeviceOwner Owner;
		// Every script that registered it, in order. It goes when the last one has gone and no device is
		// left.
		std::vector<VirtualDeviceOwner> Users;
		// Whether a server made it for its own use.
		bool ServerLocal = false;
	};

	// One live device.
	struct VirtualDevice {
		// Its handle, a local entity with a generation, and the subject of its signals.
		ecs::Entity Handle;
		// Which definition it is an instance of.
		uint64_t Definition = 0;
		// The definition's name, kept so that a reader needs no second look.
		std::string DefinitionName;
		// What its creator chose.
		VirtualDeviceOptions Options;
		// Who may write to it.
		VirtualDeviceOwner Owner;
		// Where it is in its life.
		VirtualDeviceStatus Status = VirtualDeviceStatus::Created;
		// Why it is there.
		std::string StatusReason;
		// Counts its connections.
		uint32_t SessionGeneration = 1;
		// The producer run it is listening to.
		std::string Session;
		// Producer runs that have ended, newest last. At most eight.
		std::vector<std::string> EndedSessions;
		// Highest source sequence taken in this session.
		std::optional<uint64_t> LastSourceSequence;
		// Samples committed.
		uint64_t Sequence = 0;
		// Tick of the last commit.
		uint64_t LastCommitTick = 0;
		// Tick of the last status change.
		uint64_t StatusTick = 0;
		// Whether any sample was ever committed.
		bool HasSample = false;
		// Committed or neutral values. Never null.
		std::shared_ptr<const VirtualDeviceSample> Current;
		// Same shape as `Current`, neutral.
		std::shared_ptr<const VirtualDeviceSchema> Schema;
		// Last tick each boolean field changed, for debounce.
		std::vector<uint64_t> ChangeTicks;
		// Counters.
		VirtualDeviceDiagnostics Diagnostics;
		// What each field has carried.
		std::vector<VirtualDeviceObservedRange> Observed;
	};

	// The names of a device that has gone, for handlers told about its end.
	struct RetiredVirtualDevice {
		// The handle it had.
		ecs::Entity Handle;
		// Its definition's name.
		std::string DefinitionName;
		// Its own name.
		std::string Name;
		// Its player slot.
		uint32_t LocalPlayer = 1;
	};

	// One named value on its way in.
	struct VirtualDeviceInput {
		// Field name.
		std::string_view Name;
		// Typed value.
		VirtualDeviceValue Value;
	};

	// Whether a name may be used for a definition, a device, a field or a session.
	//
	// One to 64 bytes of UTF-8, with no control character and no `/`, which
	// separates the parts of a control path.
	bool ValidVirtualDeviceName(std::string_view name);

	// Sorts a schema and checks it: 1 to 32 fields, good and unlike names, finite
	// defaults inside their ranges.
	VirtualDeviceResult PrepareVirtualDeviceSchema(VirtualDeviceSchema &schema);

	// A world's definitions, devices and recent transitions.
	//
	// Every request that writes names its owner and is refused for anybody else.
	// Pointers into it are good until the next request.
	class VirtualDeviceRegistry {
	  public:
		// Registers a definition, or finds the one already there.
		//
		// The same name with the same shape answers with the existing definition.
		// Another shape needs a higher `Revision`, its creator and no live device.
		//
		// @param out Set to the definition's serial on success.
		VirtualDeviceResult Define(
			std::string_view name,
			VirtualDeviceMultiplicity multiplicity,
			VirtualDeviceSchema schema,
			const VirtualDeviceOwner &owner,
			bool serverLocal,
			uint64_t &out
		);

		// Removes a definition. Refused while a device of it lives and for anybody but its creator.
		VirtualDeviceResult Undefine(uint64_t serial, const VirtualDeviceOwner &owner);

		// Makes a device of a definition.
		//
		// @param store Mints the handle, always in the local range that is never sent.
		// @param tick  The current tick.
		// @param out   Set to the handle on success.
		VirtualDeviceResult CreateDevice(
			ecs::Store &store,
			uint64_t definition,
			VirtualDeviceOptions options,
			const VirtualDeviceOwner &owner,
			uint64_t tick,
			ecs::Entity &out
		);

		// Replaces a device's corrections. An empty name takes them away.
		VirtualDeviceResult
		SetProfile(ecs::Entity device, VirtualDeviceProfile profile, const VirtualDeviceOwner &owner);

		// Takes a sample's place in its session, before any work is spent on it.
		//
		// A new session name ends the old session and cancels the device. A number
		// that is not above the last one is refused and counted.
		VirtualDeviceResult Admit(ecs::Entity device, const VirtualDeviceSource &source, uint64_t tick);

		// Checks a complete sample and commits all of it or none of it.
		//
		// `Admit` must have taken the sample first.
		VirtualDeviceResult Commit(
			ecs::Entity device,
			std::span<const VirtualDeviceInput> values,
			const VirtualDeviceSource &source,
			uint64_t admission,
			uint64_t tick
		);

		// Puts recorded values in place as they are, with no corrections and no session rules.
		VirtualDeviceResult Restore(
			ecs::Entity device,
			std::vector<VirtualDeviceValue> values,
			const VirtualDeviceSource &source,
			uint64_t admission,
			uint64_t tick
		);

		// Counts a refused sample and tells the readers.
		void Fail(ecs::Entity device, VirtualDeviceRefusal refusal, std::string_view message, uint64_t tick);

		// Counts a sample dropped on purpose.
		void Drop(ecs::Entity device);

		// Counts a sample refused at a queue.
		void Refuse(ecs::Entity device, VirtualDeviceRefusal refusal);

		// Neutralises a device and moves it to `Stale` or `Disconnected`.
		//
		// A device already in that state is left alone. A device with no sample yet
		// changes status without a disconnection to report.
		//
		// @return Whether the status changed.
		bool Cancel(ecs::Entity device, VirtualDeviceStatus status, std::string_view reason, uint64_t tick);

		// Sends every connected device of a runtime that has waited too long to `Stale`.
		void Expire(uint64_t runtime, uint64_t tick);

		// Ends a device. Harmless when it has already gone.
		bool Destroy(ecs::Store &store, ecs::Entity device, std::string_view reason, uint64_t tick);

		// Ends every device and gives up every definition of a script.
		//
		// @param ended Handles of the devices that went, appended.
		void ReleaseScript(
			ecs::Store &store, const VirtualDeviceOwner &owner, uint64_t tick, std::vector<ecs::Entity> &ended
		);

		// Ends every device and gives up every definition of a runtime.
		void ReleaseRuntime(ecs::Store &store, uint64_t runtime, uint64_t tick);

		// A live device, or null for a handle that is old or was never one.
		const VirtualDevice *Find(ecs::Entity device) const;
		// A device by its names, or null.
		const VirtualDevice *Find(
			std::string_view definition, std::string_view name, uint32_t localPlayer, bool serverLocal
		) const;
		// A definition by its serial, or null.
		const VirtualDeviceDefinition *FindDefinition(uint64_t serial) const;
		// A definition by its name, or null.
		const VirtualDeviceDefinition *FindDefinition(std::string_view name) const;
		// The names of a device that has gone lately, or null.
		const RetiredVirtualDevice *FindRetired(ecs::Entity device) const;

		// Live devices in the order they were made.
		const std::vector<VirtualDevice> &Devices() const {
			return Live;
		}
		// Definitions in name order.
		const std::vector<VirtualDeviceDefinition> &Definitions() const {
			return Defined;
		}

		// The newest transition's number, and 0 before the first.
		uint64_t LastEvent() const {
			return EventCount;
		}
		// The oldest kept transition after `cursor`, or null when there is none.
		//
		// @param missed Raised by how many had already been dropped.
		const VirtualDeviceEvent *Next(uint64_t cursor, uint64_t &missed) const;

	  private:
		VirtualDevice *Edit(ecs::Entity device);
		void Publish(VirtualDeviceEvent event);
		void Neutralise(VirtualDevice &device, uint64_t tick);
		void Install(VirtualDevice &device, std::shared_ptr<const VirtualDeviceSample> sample, uint64_t tick);
		void GiveUp(uint64_t runtime, const ecs::Entity *script);

		std::vector<VirtualDeviceDefinition> Defined;
		std::vector<VirtualDevice> Live;
		std::deque<RetiredVirtualDevice> Retired;
		std::deque<VirtualDeviceEvent> Events;
		uint64_t EventCount = 0;
		uint64_t NextSerial = 1;
	};

	// The world's registry, made on first use.
	VirtualDeviceRegistry &EnsureVirtualDevices(ecs::Store &store);
}

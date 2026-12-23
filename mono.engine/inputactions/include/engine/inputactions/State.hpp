#pragma once

// What the evaluator remembers, as plain copied values.
//
// Two views of one player's actions are kept. The **tick view** is what the
// simulation reads: physical events in order, one sample a tick, every duration
// counted in ticks. The **frame view** is what a camera reads: the newest levels
// and the motion since the last frame, with the tick view's timed state.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/inputactions/Device.hpp>
#include <engine/inputactions/Plan.hpp>
#include <engine/inputactions/Profile.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace engine::inputactions {

	// Ceilings on what one player's state holds.
	//@{
	inline constexpr size_t MAXIMUM_PUSHED_CONTEXTS = 64;
	inline constexpr size_t MAXIMUM_SOURCE_FIELDS = 32;
	inline constexpr size_t MAXIMUM_LAYERS = 8;
	inline constexpr size_t EVENT_CAPACITY = 1024;
	inline constexpr size_t TRANSITION_CAPACITY = 256;
	inline constexpr size_t TRACE_CAPACITY = 2048;
	inline constexpr uint8_t MAXIMUM_TICK_COUNT = 32;
	//@}

	// What an action is doing.
	//
	// @since v0.28
	enum class ActionPhase : uint8_t {
		// Nothing asks for it, or its context is not live.
		Waiting,
		// A control is used and the interaction is not satisfied yet.
		Started,
		// It is on: a button held, a stick away from its centre, a pulse this tick.
		Performed,
	};

	// What became of an action.
	//
	// @since v0.28
	enum class TransitionKind : uint8_t {
		// A control of it began to be used.
		Started,
		// It turned on, or a pulse or a repeat fired again.
		Performed,
		// Its tick value differs from the last tick's.
		Changed,
		// It turned off because the player let go.
		Completed,
		// It stopped for another reason: its context, device, focus or controls
		// were taken away, or the player let go before the interaction was done.
		Cancelled,
		// Not a transition. The count.
		Count,
	};

	// The names both have in scripts.
	//@{
	std::string_view Describe(ActionPhase phase);
	std::string_view Describe(TransitionKind kind);
	//@}

	// One transition, in the order it happened.
	//
	// @since v0.28
	struct ActionTransition {
		// The evaluator's tick.
		uint64_t Tick = 0;
		// Which action.
		core::Name Action;
		// The control that decided it, or none.
		ControlId Control;
		// What happened.
		TransitionKind Kind = TransitionKind::Started;
		// Whose action.
		uint8_t Slot = 0;
		// The value as it happened.
		ActionValue Value;
	};

	// What happened to a device.
	//
	// @since v0.28
	enum class DeviceChange : uint8_t {
		// A player has it.
		Assigned,
		// A player had it.
		Unassigned,
		// A device nobody has was pressed, which is how a game offers "press to
		// join".
		Activated,
	};

	// One device change, in order.
	//
	// @since v0.28
	struct DeviceNotice {
		// Which device.
		DeviceHandle Device;
		// What happened.
		DeviceChange Change = DeviceChange::Assigned;
		// The player it is about, or `NO_SLOT`.
		uint8_t Slot = NO_SLOT;
	};

	// The last `Capacity` of something, with a count a reader compares its own to.
	//
	// @since v0.28
	template <typename T, size_t Capacity> struct Ring {
		// Entry `n` is at `Entries[n % Capacity]`.
		std::array<T, Capacity> Entries;
		// Entries ever written.
		uint64_t Written = 0;

		// Appends, over the oldest once full.
		void Push(const T &entry) {
			Entries[Written % Capacity] = entry;
			Written++;
		}
		// Entry `index`, which must be in `[Oldest(), Written)`.
		const T &At(uint64_t index) const {
			return Entries[index % Capacity];
		}
		// The oldest entry still held.
		uint64_t Oldest() const {
			return Written > Capacity ? Written - Capacity : 0;
		}
	};

	// Every level one device holds.
	//
	// @since v0.28
	struct DeviceLevels {
		// `ControlStorage::Digital` bits.
		std::array<uint64_t, 4> Digital{};
		// `ControlStorage::Analog` floats.
		std::array<float, 24> Analog{};
		// A virtual device's fields. Empty for a physical one.
		std::vector<ActionValue> Fields;
		// Which connection these are the levels of.
		uint32_t Generation = 0;

		// One digital bit.
		//@{
		bool Has(uint8_t index) const {
			return (Digital[index / 64] >> (index % 64) & 1u) != 0;
		}
		void Set(uint8_t index, bool down) {
			const uint64_t bit = 1ull << (index % 64);
			Digital[index / 64] = down ? Digital[index / 64] | bit : Digital[index / 64] & ~bit;
		}
		//@}
	};

	// What one binding remembers between evaluations.
	//
	// @since v0.28
	struct BindingState {
		// When the level rose, and the last tap, step or next repeat.
		//@{
		uint64_t DownTick = 0;
		uint64_t MarkTick = 0;
		//@}
		// The tick a pulse is on for, or zero.
		uint64_t PulseTick = 0;
		// Orders contributions for `Aggregation::Latest`.
		uint32_t ChangedOrder = 0;
		// Taps so far, or the next step of a sequence.
		uint8_t Count = 0;
		// Whether the level was up when last looked at.
		bool Down = false;
		// Whether a control must be let go before this counts again: it was held
		// while the binding was not listening.
		bool Gated = false;
		// Whether this binding had the action on.
		bool On = false;
	};

	// What a modifier remembers for a person who may let go of it early.
	//
	// It counts as held while it is stuck or was just let go, and either way for as long
	// as a chord it began is on. The end of that chord spends it.
	//
	// @since v0.28
	struct ModifierState {
		// When it was let go, in simulation time. Negative when that no longer matters.
		double LeftAt = -1.0;
		// Whether a tap left it held.
		bool Stuck = false;
		// Whether a chord went on with it since it was pressed.
		bool Used = false;
	};

	// What one action remembers, and its latest answer.
	//
	// @since v0.28
	struct ActionState {
		// The value now, and what the last tick ended with.
		//@{
		ActionValue Value;
		ActionValue Reported;
		//@}
		// The control behind the value, or none.
		ControlId Control;
		// The binding behind it, in the plan, or `NO_INDEX`.
		uint16_t Binding = NO_INDEX;
		// How often it performed and completed this tick, up to
		// `MAXIMUM_TICK_COUNT`.
		//@{
		uint8_t Performed = 0;
		uint8_t Completed = 0;
		//@}
		// Where it stands.
		ActionPhase Phase = ActionPhase::Waiting;
		// The two sides of a toggled action: whether it is on, and whether the
		// controls ask for it.
		//@{
		bool Latched = false;
		bool Asked = false;
		//@}
		// Whether its context is live.
		bool Live = false;
	};

	// One player's evaluation, in one of the two views.
	//
	// @since v0.28
	struct ActionView {
		// By dense control: the level, the motion since the last sample, and when
		// it was last pressed.
		//@{
		std::vector<ActionValue> Levels;
		std::vector<ActionValue> Motion;
		std::vector<uint32_t> PressOrder;
		//@}
		// By dense control: pressed and released since the last frame, and taken by
		// the interface.
		//@{
		std::vector<uint8_t> Tapped;
		std::vector<uint8_t> Processed;
		//@}
		// By dense control: the context entry that took it this pass, plus one.
		std::vector<uint8_t> Consumed;
		// By the plan's indices.
		//@{
		std::vector<BindingState> Bindings;
		std::vector<ActionState> Actions;
		std::vector<ModifierState> Modifiers;
		//@}
		// Whether nothing here changes until an input or a commit does.
		bool Settled = false;
	};

	// One live or requested context.
	//
	// @since v0.28
	struct ContextEntry {
		// Which context.
		core::Name Name;
		// Higher hears a control first.
		int32_t Priority = 0;
		// Orders entries of one priority, the newest first. Zero for a context that
		// is on by the map or by `EnableContext`.
		uint64_t Token = 0;
		// Who pushed it, for release and for a person to read.
		//@{
		uint64_t Owner = 0;
		std::string OwnerName;
		//@}
		// The tick it went live, zero while it waits for one.
		uint64_t SinceTick = 0;
	};

	// Where a rebinding stands.
	//
	// @since v0.28
	enum class RebindPhase : uint8_t {
		// None is running.
		None,
		// Waiting for a control.
		Capturing,
		// A control was pressed that another action uses. Waiting for a decision.
		Conflicted,
		// The new control is in the profile.
		Committed,
		// Ended with nothing changed.
		//@{
		Cancelled,
		TimedOut,
		//@}
	};

	// The name a phase has in scripts.
	std::string_view Describe(RebindPhase phase);

	// What to do about a hard conflict.
	//
	// @since v0.28
	enum class ConflictPolicy : uint8_t {
		// Unbind the others.
		Replace,
		// Give the first other this binding's old controls and unbind the rest.
		Swap,
		// Let one control drive both.
		KeepBoth,
		// Change nothing.
		Cancel,
	};

	// One rebinding, from the request to its end.
	//
	// @since v0.28
	struct RebindSession {
		// What is being rebound.
		//@{
		std::string Action;
		std::string Binding;
		uint8_t Part = 0;
		//@}
		// Where it stands.
		RebindPhase Phase = RebindPhase::None;
		// The tick capture gives up at.
		uint64_t DeadlineTick = 0;
		// Device kinds that may answer, as bits of `DeviceKind`.
		uint8_t Devices = 0;
		// Whether Escape ends the capture rather than being captured.
		bool EscapeCancels = true;
		// The model of pad the new control is kept for, which is then the only one that
		// may answer. Empty for every device.
		std::string Model;
		// Modifiers held with the captured control, and it.
		//@{
		std::vector<std::string> Modifiers;
		std::string Captured;
		//@}
		// What it collides with.
		std::vector<BindingConflict> Conflicts;
		// Moves on every change, so a reader knows to look.
		uint32_t Revision = 0;
	};

	// One local player.
	//
	// @since v0.28
	struct SlotState {
		// Whether a player is here.
		bool Active = false;
		// The person's changes, what found no home, and how often they changed.
		//@{
		InputProfile Profile;
		std::vector<OrphanedOverride> Orphans;
		uint32_t ProfileRevision = 0;
		//@}
		// The pad the player used last, and its model. The profile counts as it is on that
		// model until another is used.
		//@{
		DeviceHandle UsedPad;
		std::string Model;
		//@}
		// Moves when going over to another model of pad changed what is bound.
		uint32_t ModelRevision = 0;
		// What is evaluated.
		std::shared_ptr<const Plan> Compiled;
		// Contexts as asked for, and as committed, highest first.
		//@{
		std::vector<ContextEntry> Pushed;
		std::vector<std::pair<core::Name, bool>> Switched;
		std::vector<ContextEntry> Live;
		//@}
		// Live actions in evaluation order, and each action's entry in `Live`.
		//@{
		std::vector<uint16_t> Order;
		std::vector<uint8_t> Entry;
		//@}
		// The two views.
		//@{
		ActionView Tick;
		ActionView Frame;
		//@}
		// A rebinding, if one runs. Actions are quiet while it captures.
		RebindSession Rebind;
		// What a commit still has to do.
		//@{
		bool ContextsDirty = true;
		bool PlanDirty = true;
		//@}
	};
}

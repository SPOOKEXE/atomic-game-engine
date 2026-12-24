#pragma once

// The input of one world's local players, from devices to named actions.
//
// A resource on a client's world. The host feeds it physical events once a
// frame, `input-actions` samples it at the start of every tick and
// `input-actions.frame` before the frame's scripts, and scripts, the character
// controls and Studio read it.
//
// **Changes wait for a barrier.** A map, profile or context changed from a script
// takes effect at the start of the next tick, never halfway through an
// evaluation.
//
// **Steady evaluation allocates nothing.** A map or profile commit, a hotplug
// and a rebinding do.
//
// It is local to the client: it is not saved, replicated or part of a
// simulation's state. What crosses to an authority is the intent made of it.
//
// @tier L8 · shared

#include <engine/inputactions/Calibration.hpp>
#include <engine/inputactions/Device.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/Profile.hpp>
#include <engine/inputactions/Rumble.hpp>
#include <engine/inputactions/Seats.hpp>
#include <engine/inputactions/State.hpp>
#include <engine/inputactions/TouchSurface.hpp>

#include <array>
#include <bitset>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace engine::inputactions {

	// One field of a source of virtual controls.
	//
	// @since v0.28
	struct SourceField {
		// The last part of the control's path.
		std::string Name;
		// What it holds.
		ValueKind Kind = ValueKind::Boolean;
	};

	// A source of virtual controls: an on-screen stick, a script's device, a
	// bridge or a test. Each field is `virtual/<Definition>/<Instance>/<Name>`.
	//
	// @since v0.28
	struct SourceDescription {
		// The first two parts of every field's path.
		//@{
		std::string Definition;
		std::string Instance;
		//@}
		// One to `MAXIMUM_SOURCE_FIELDS` fields.
		std::vector<SourceField> Fields;
		// The local player it drives, or `NO_SLOT` to wait for an assignment.
		uint8_t Slot = 0;
		// Who produces it, for traces.
		EventOrigin Origin = EventOrigin::Script;
	};

	// The most producers one write carries: the hardware and one automation.
	inline constexpr size_t MAXIMUM_INPUT_SOURCES = 2;

	// One producer of physical events, such as a translator.
	//
	// The first is the hardware, and its gamepads are the world's. A later one shares
	// the keyboard, the mouse and the touch screen, and has no pen.
	//
	// **A control is let go of when nobody holds it.** While another source still does,
	// neither a release nor a `Cancel` of this one says anything. After that a release
	// completes an action and a `Cancel` cancels it, whichever source it came from. A
	// later source that is missing from a write has been taken away, which cancels what
	// it held.
	//
	// The gamepads of a later source are heard from the controller row, because the host
	// chooses which place they take there. A press of one that begins and ends between
	// two writes of that row is therefore not heard.
	//
	// The host merges what a source holds into the world's rows, which stay the
	// authority, and keeps each source at one place in the list: the event numbers of
	// each are counted apart. Within a write the first source's events come first.
	//
	// @since v0.28
	struct InputSource {
		// Its devices, or null for none.
		const DeviceRegistry *Devices = nullptr;
		// What they did since the last write, in order.
		std::span<const PhysicalEvent> Events;
	};

	// What a host knows at one input write.
	//
	// The three world rows are always the authority on what is held: whatever the
	// events say, a level that disagrees with them is corrected. So a host masks a
	// key by clearing its row, and a test that writes only rows drives actions.
	//
	// @since v0.28
	struct HostInput {
		// The keyboard and mouse row, or null.
		//
		// arch-waiver ecs-copy: borrowed for one `Feed` from the store that owns
		// it, because this class knows no store. Nothing keeps it.
		const scene::InputState *Input = nullptr;
		// The gamepad row, or null.
		//
		// arch-waiver ecs-copy: borrowed for one `Feed`, as `Input` is.
		const scene::ControllerState *Controllers = nullptr;
		// The touch row, or null.
		//
		// arch-waiver ecs-copy: borrowed for one `Feed`, as `Input` is.
		const scene::TouchState *Touches = nullptr;
		// Who produced this write's input. See `InputSource`.
		std::array<InputSource, MAXIMUM_INPUT_SOURCES> Sources{};
		// Which devices this world hears. Events of the others are dropped. The pen is
		// heard with the pointer.
		//@{
		bool Keyboard = true;
		bool Pointer = true;
		bool Gamepads = true;
		//@}
		// Keys the rows show held for this write alone, so that a script sees a tap
		// `Events` already has both ends of.
		scene::KeyBits Tapped;
		// Whether the pointer row's motion and wheel are new and nothing in `Events`
		// says them.
		bool RowMotion = false;
		// The adapter's clock at this write, or zero without one.
		uint64_t Nanoseconds = 0;
		// The simulation time the previous write's clock stands for: the last tick's
		// end plus the frame's remainder.
		double PresentSeconds = 0.0;
		// Whether a typed key goes to a text box.
		bool Typing = false;
		// Whether the interface takes a press or a wheel at a point.
		std::function<bool(const core::Vector2 &)> InterfaceTakes;
		// The screen the touch controls are on. The scale and the side come from the
		// player's settings.
		TouchScreen Screen;
		// What a finger that lands is told by the interface.
		TouchInterface TouchFront;
	};

	// What one action reads as.
	//
	// @since v0.28
	struct ActionReading {
		// Whether the map has the action.
		bool Known = false;
		// The typed value: neutral while its context is not live. Within a tick, a
		// Boolean that was pressed and released since the last one reads true.
		ActionValue Value;
		// Where it stands.
		ActionPhase Phase = ActionPhase::Waiting;
		// How often it performed and completed this tick.
		//@{
		uint8_t Performed = 0;
		uint8_t Completed = 0;
		//@}
		// The control behind the value, or none.
		ControlId Control;
		// The binding's id, empty without one.
		std::string_view Binding;
	};

	// What went wrong or was dropped, for a monitor.
	//
	// @since v0.28
	struct InputCounters {
		// Events applied to the tick view.
		uint64_t Events = 0;
		// Events of a device that had gone, and values that were not numbers.
		//@{
		uint64_t Stale = 0;
		uint64_t Refused = 0;
		//@}
		// Times the queue was full, each of which released every control.
		uint64_t Overflows = 0;
		// Context pushes and sources over a limit.
		uint64_t OverLimit = 0;
		// The most events that ever waited for a tick.
		uint32_t HighWater = 0;
		// Contexts and sources taken back from an owner that ended.
		uint32_t Released = 0;
		// Full evaluations run.
		uint64_t Passes = 0;
	};

	// One event as the trace shows it.
	//
	// @since v0.28
	struct TracedEvent {
		// The event.
		PhysicalEvent Event;
		// The tick that consumed it.
		uint64_t Tick = 0;
		// The player it went to, or `NO_SLOT`.
		uint8_t Slot = NO_SLOT;
		// Whether some binding of that player reads the control.
		bool Bound = false;
		// Whether the interface had taken it.
		bool Processed = false;
		// From the event to the end of the tick that took it, in simulation time. That
		// is the part of an input's delay this class adds. Negative for an event that
		// came without a time.
		double WaitedSeconds = -1.0;
		// From the event to the host's last write before that tick ran, by the host's
		// clock. A slow frame is in this one. Negative as above.
		double ReachedSeconds = -1.0;
	};

	// How long a number of events waited, in seconds. Nearest rank, so each number is a
	// wait that happened.
	//
	// @since v0.28
	struct WaitSpread {
		// Events that carried a time.
		size_t Events = 0;
		// What so many of a hundred events waited at most, and the longest.
		//@{
		double P50 = 0.0;
		double P95 = 0.0;
		double P99 = 0.0;
		double Worst = 0.0;
		//@}
	};

	// Both waits of the events a trace holds, the last `TRACE_CAPACITY` of them.
	//
	// @since v0.28
	struct TracedWaits {
		// `TracedEvent::ReachedSeconds`: until the tick could begin.
		WaitSpread ToTick;
		// `TracedEvent::WaitedSeconds`: until the end of the time the tick stands for.
		WaitSpread ToTickEnd;
	};

	// The named actions of one client's players.
	//
	// @since v0.28
	class InputActions {
	  public:
		// One player, with the engine's default map.
		InputActions();

		// --- the map -----------------------------------------------------------

		// Puts a layer over the engine's default map, replacing the one of the same
		// owner. Layers apply by rising order, then owner.
		//
		// @return False, with the reasons, when the layers together are not a map.
		//         The old layers then stay.
		bool
		SetLayer(std::string_view owner, int32_t order, MapDefinition map, std::vector<MapIssue> &issues);

		// Takes a layer away.
		//
		// @return Whether there was one.
		bool RemoveLayer(std::string_view owner);

		// A layer's definition, or null.
		const MapDefinition *Layer(std::string_view owner) const;

		// All layers as one map, before any profile. Committed at the next tick.
		const MapDefinition &Map() const {
			return Merged;
		}

		// The map with a player's own controls laid over it, as they are on the pad the
		// player used last, for prompts. The same as `Map` when nobody is there. Valid
		// until the map or a profile changes, or another model of pad is used.
		const MapDefinition &MapOf(uint8_t slot);

		// The same as it is on one model of pad, or on every other one for an empty name.
		// Made anew by each call.
		MapDefinition MapFor(uint8_t slot, std::string_view model) const;

		// Moves on every change of the map.
		uint32_t MapRevision() const {
			return Revision;
		}

		// --- players -----------------------------------------------------------

		// Adds or removes a local player. The first is always here. Removing one
		// cancels its actions and leaves its devices without a player.
		//
		// @return Whether anything changed.
		//@{
		bool ActivateSlot(uint8_t slot);
		bool DeactivateSlot(uint8_t slot);
		//@}

		// One player's state, or null when nobody is there.
		const SlotState *Slot(uint8_t slot) const;

		// Gives a device to a player, or to nobody with `NO_SLOT`. What it holds
		// down must be let go before it does anything for its new player.
		//
		// A pad's player is remembered in `Seats`, until the pad is given to nobody, the
		// player to another pad, or the player is removed. A press of the map's join
		// action does the same.
		//
		// @return False for a stale device or a player who is not here.
		bool AssignDevice(DeviceHandle device, uint8_t slot);

		// Which player each pad was given to, by whoever ran before. A pad goes to its
		// player as soon as both are here, unless this world has given it to another.
		void SetSeats(std::vector<PadSeat> seats);

		// What was set or has happened since, and a number that moves when it changes.
		//@{
		const std::vector<PadSeat> &Seats() const {
			return Remembered;
		}
		uint32_t SeatRevision() const {
			return SeatsRevision;
		}
		//@}

		// Every device this world has heard of.
		const DeviceRegistry &Devices() const {
			return Registry;
		}

		// Replaces a player's profile.
		//
		// @return False when nobody is there.
		bool SetProfile(uint8_t slot, InputProfile profile);

		// --- calibration -------------------------------------------------------

		// Replaces how the pads of each model really read, for every player.
		void SetCalibrations(std::vector<PadCalibration> calibrations);

		// What was set or found out, and a number that moves when it changes.
		//@{
		const std::vector<PadCalibration> &Calibrations() const {
			return Calibrated;
		}
		uint32_t CalibrationRevision() const {
			return CalibratedRevision;
		}
		//@}

		// Starts finding out how a pad reads. Its player's actions are quiet until it
		// ends, by `EndCalibration` or with the pad.
		//
		// @param reason Why not, when it fails.
		bool BeginCalibration(DeviceHandle device, std::string &reason);

		// The one that runs, or null.
		const CalibrationSession *Calibrating() const {
			return Session ? &*Session : nullptr;
		}

		// Ends it.
		//
		// @param keep Whether what it found takes the place of what was known of the
		//             model.
		// @return Whether one was running.
		bool EndCalibration(bool keep);

		// --- contexts ----------------------------------------------------------

		// Makes a context live until its token is popped.
		//
		// @param priority Instead of the map's, when given.
		// @param owner    Whatever `ReleaseOwner` will be called with, or zero.
		// @return The token, or zero for an unknown context or a full stack.
		uint64_t PushContext(
			uint8_t slot,
			std::string_view name,
			std::optional<int32_t> priority = {},
			uint64_t owner = 0,
			std::string_view ownerName = {}
		);

		// Ends one push.
		//
		// @return Whether the token was live.
		bool PopContext(uint64_t token);

		// Turns a context on or off without a token, instead of the map's default.
		//
		// @return False for an unknown context or player.
		bool EnableContext(uint8_t slot, std::string_view name, bool enabled);

		// Ends every push and source of an owner.
		void ReleaseOwner(uint64_t owner);

		// --- virtual controls --------------------------------------------------

		// Adds a source of virtual controls.
		//
		// @param owner Whatever `ReleaseOwner` will be called with, or zero.
		// @return An invalid handle for a bad description, a path that is taken, or
		//         a full device table.
		DeviceHandle OpenSource(const SourceDescription &source, uint64_t owner = 0);

		// Publishes one field. The next tick sees every value published before it,
		// in order.
		//
		// @param nanoseconds The adapter's clock, or zero for now.
		// @return False for a stale handle, an unknown field, a value of another
		//         kind, or one that is not a number.
		bool Publish(DeviceHandle source, uint8_t field, const ActionValue &value, uint64_t nanoseconds = 0);

		// The index of a field by name, or nothing.
		std::optional<uint8_t> FieldOf(DeviceHandle source, std::string_view name) const;

		// Lets go of everything a source holds and cancels what it was doing.
		bool CancelSource(DeviceHandle source);

		// Removes a source.
		bool CloseSource(DeviceHandle source);

		// --- touch controls ----------------------------------------------------

		// The buttons and sticks of the map's `touch` rows, and which finger has which.
		// They play for whoever the touch screen is.
		const TouchSurface &Touch() const {
			return Surface;
		}

		// Brings them up or takes them away.
		//
		// @param owner Whatever `ReleaseOwner` will be called with, which takes them away,
		//              or zero.
		void SetTouchOptions(TouchOptions options, uint64_t owner = 0);

		// --- rumble ------------------------------------------------------------

		// Plays an effect on one of a player's pads. It ends by itself, and with its
		// owner, the pad, the player or the window's focus.
		//
		// @param device Which pad, or none for the one the player used last. A player who
		//               used something else last feels nothing, so a pad left on a table
		//               stays quiet.
		// @param owner  Whatever `ReleaseOwner` will be called with, or zero.
		// @return A token, or zero when no such pad has motors or the effect is empty.
		uint64_t
		PlayRumble(uint8_t slot, const RumbleEffect &effect, DeviceHandle device = {}, uint64_t owner = 0);

		// Ends one effect.
		//
		// @return Whether it was still playing.
		bool StopRumble(uint64_t token);

		// Ends every effect of a player, or of everybody with `NO_SLOT`.
		void StopRumbles(uint8_t slot = NO_SLOT);

		// What the motors are to do now, each player's setting applied.
		RumbleOrder Rumble() const;

		// --- evaluation --------------------------------------------------------

		// Takes one input write.
		void Feed(const HostInput &host);

		// Samples one tick: commits what changed, applies the events due by
		// `elapsedSeconds`, and evaluates.
		void AdvanceTick(double elapsedSeconds);

		// Evaluates the frame view from the newest levels and the motion since the
		// last call.
		//
		// @param pointerMotion The motion scripts see this frame, or nothing for
		//                      what was fed.
		void AdvanceFrame(std::optional<core::Vector2> pointerMotion = {});

		// Ticks sampled so far.
		uint64_t Tick() const {
			return TickNumber;
		}

		// --- reading -----------------------------------------------------------

		// One action. Between `AdvanceFrame` and the next tick this is the frame
		// view, and otherwise the tick's sample.
		ActionReading Read(uint8_t slot, core::Name action) const;

		// The same from the tick view, whenever it is asked.
		ActionReading ReadTick(uint8_t slot, core::Name action) const;

		// Transitions of the tick view, all players in one order.
		const Ring<ActionTransition, TRANSITION_CAPACITY> &Transitions() const {
			return Happened;
		}

		// Device changes, in order.
		const Ring<DeviceNotice, 64> &Notices() const {
			return Noticed;
		}

		// What was dropped or refused.
		const InputCounters &Counters() const {
			return Counts;
		}

		// Records consumed events while on. Off, nothing is kept.
		//@{
		void SetTracing(bool on);
		bool Tracing() const {
			return TraceOn;
		}
		const std::vector<TracedEvent> &Trace() const {
			return Traced;
		}
		uint64_t TraceWritten() const {
			return TracedCount;
		}
		// How long the events it holds waited. Sorts them, so ask when somebody looks.
		TracedWaits TraceWaits() const;
		//@}

		// --- rebinding ---------------------------------------------------------

		// What a rebinding waits for.
		struct RebindOptions {
			// Which control of a composite, in `PartNamesOf` order.
			uint8_t Part = 0;
			// Ticks before it gives up.
			uint32_t TimeoutTicks = 600;
			// Device kinds that may answer, as bits, or zero for the binding's
			// scheme.
			uint8_t Devices = 0;
			// Whether Escape ends it rather than being captured.
			bool EscapeCancels = true;
			// Keeps the control for one model of pad, as `ModelOf` has it, which is then
			// the only one that may answer.
			std::string Model{};
		};

		// Starts capturing a control for one binding. The player's actions are
		// quiet until it ends, and the captured press performs nothing.
		//
		// @param binding The binding's id, or empty for the first.
		// @param reason  Why not, when it fails.
		bool BeginRebind(
			uint8_t slot,
			std::string_view action,
			std::string_view binding,
			const RebindOptions &options,
			std::string &reason
		);

		// Decides a conflict.
		//
		// @return False when none is waiting.
		bool ResolveRebind(uint8_t slot, ConflictPolicy policy);

		// Ends a rebinding with nothing changed.
		//
		// @return Whether one was running.
		bool CancelRebind(uint8_t slot);

		// Binds without a capture, for a settings screen that already knows the
		// control, as `MapFor` names it. Conflicts are the caller's to look up.
		//
		// @param model Keeps it for one model of pad.
		// @return False, with the reason, when the control does not fit.
		bool
		SetBinding(uint8_t slot, BindingOverride changed, std::string &reason, std::string_view model = {});

	  private:
		struct Queued {
			PhysicalEvent Event;
			double Due = 0.0;
			bool Processed = false;
		};
		struct NamedLayer {
			std::string Owner;
			int32_t Order = 0;
			MapDefinition Map;
		};
		struct Source {
			std::vector<ControlId> Controls;
			std::vector<ValueKind> Kinds;
			std::vector<std::string> Names;
			uint64_t Owner = 0;
			EventOrigin Origin = EventOrigin::Script;
		};
		// A place kept for a pad that left, so it comes back to its player.
		struct Reservation {
			uint64_t Fingerprint = 0;
			std::string Guid;
			uint16_t Vendor = 0;
			uint16_t Product = 0;
			uint8_t Slot = 0;
		};
		// An effect that plays.
		struct PlayedRumble {
			uint64_t Token = 0;
			uint64_t Owner = 0;
			uint8_t Slot = 0;
			DeviceHandle Device;
			RumbleLevels Levels;
			// Simulation time.
			//@{
			double Began = 0.0;
			double Ends = 0.0;
			//@}
		};
		// What a pad is corrected by, worked out when its player, their profile or the
		// calibrations change.
		struct PadTuning {
			// By `ControlStorage::Analog` index.
			std::array<AxisReach, std::tuple_size_v<decltype(DeviceLevels::Analog)>> Axes{};
			// Which of them do not read true.
			std::bitset<std::tuple_size_v<decltype(DeviceLevels::Analog)>> Corrected;
			// The player's strength of rumble on this model.
			float Rumble = 1.0f;
		};
		struct Edge {
			uint16_t Control = NO_INDEX;
			bool Cancelling = false;
		};
		using Levels = std::array<DeviceLevels, MAXIMUM_DEVICES>;
		struct Evaluation;

		bool StillPlays(const PlayedRumble &played) const;

		// Works out every `PadTuning` again.
		void TunePads();
		// A raw analog float of a device, corrected.
		float Corrected(uint8_t device, size_t index, float reported) const;
		// How far an event moves its control, corrected.
		float LevelIn(const PhysicalEvent &event) const;
		// Whether an event is somebody using the device, rather than a stick at rest.
		bool IsUse(const PhysicalEvent &event) const;
		// Notes which model of pad a player has gone over to.
		void FollowModel(uint8_t device);
		// The name the devices give a model.
		std::string NameOfModel(std::string_view model) const;
		// Whether a player's actions rest because a press is an answer to something.
		bool IsAnswering(uint8_t slot) const;

		// Feeding.
		void TakeEvents(const HostInput &host, size_t source);
		void CancelHeld(size_t source, uint8_t device, double due);
		void MirrorDevices(const HostInput &host);
		void RowSays(uint8_t device, size_t bit, bool down);
		void ReconcileKeys(const HostInput &host);
		void ReconcilePointer(const HostInput &host);
		void ReconcilePads(const HostInput &host);
		// Where the pen is, and that it holds nothing in a world without the pointer.
		void ReconcilePen(const HostInput &host);
		// Whether a live action reads the pen control this mouse control is made of.
		bool PenSaid(ControlId control) const;
		// Whether a live action of a player reads a control.
		bool IsRead(const SlotState &slot, ControlId control) const;
		void ReconcileTouches(const HostInput &host);
		// Takes over the touch rows of the merged map.
		void TakeTouchRows();
		// Lays the touch controls out and finds which of them are live.
		void UpdateTouch(const TouchScreen &screen);
		// Opens, closes or moves the device they are on, as they need.
		void SettleTouchSource();
		// Puts what the fingers did into the events.
		void DrainTouch();
		void Derive(
			uint8_t device,
			ControlId control,
			PhysicalEventKind kind,
			const ActionValue &value,
			bool processed
		);
		void Enqueue(const PhysicalEvent &event, double due, bool processed);
		void ReleaseEverything();
		double DueOf(uint64_t nanoseconds) const;
		bool PointerTaken(const HostInput &host) const;
		void Arrive(uint8_t index, DeviceRecord record, EventOrigin origin);
		void Depart(uint8_t index, EventOrigin origin, double due);
		uint8_t SlotForNew(const DeviceRecord &record);
		void Retire(uint8_t index);

		// Whose a pad is.
		// `AssignDevice` with nothing remembered.
		bool MoveDevice(DeviceHandle device, uint8_t slot);
		// Whether a seat's player already has a pad that it could be about.
		bool IsTaken(const PadSeat &seat, uint8_t except) const;
		// The player a pad is remembered for, among those who are here or among those who
		// are not, or `NO_SLOT`.
		uint8_t SeatOf(const DeviceRecord &device, bool here) const;
		void RememberSeat(const DeviceRecord &device, uint8_t before, uint8_t slot);
		void ForgetSeatsOf(uint8_t slot);
		void Remember(std::vector<PadSeat> seats);
		// Gives a pad to the player it is remembered for.
		void Recall(uint8_t index, uint8_t slot);
		// `ActivateSlot` with no pad given.
		bool Activate(uint8_t slot);
		// Gives a player who has just come the pads that are remembered as theirs.
		void TakeSeatsOf(uint8_t slot);
		// Puts every pad nobody decided about where the seats and the map's join rule say.
		//
		// @param ruleEnded Whether the map has just lost its rule.
		void SeatPads(bool ruleEnded = false);
		bool AsksToJoin(ControlId control) const;
		// Lets in whoever asked during the last tick.
		void LetJoin();
		// Takes over a merged map.
		void Install(MapDefinition merged);

		// Applying one event to one view.
		void Apply(const Queued &queued, bool frame);
		void ApplyToSlot(uint8_t index, const Queued &queued, bool frame);
		void Record(const Queued &queued);
		bool Capture(uint8_t index, const Queued &queued);
		void Refresh(uint8_t index, bool frame);
		ActionValue LevelOf(uint8_t slot, const PlanControl &control, const Levels &levels) const;

		// Committing.
		// Notes what a modifier going up or down means for the chords it is for, before
		// its new level is stored.
		void FollowModifier(
			ActionView &view, const Plan &plan, uint16_t control, const ActionValue &level, bool cancelled
		) const;
		// Ends what kept a chord's modifiers held after they were let go.
		static void SpendModifiers(ActionView &view, const Plan &plan, const PlanBinding &binding);

		void Commit();
		void InstallPlan(uint8_t index);
		void RebuildOrder(uint8_t index);
		void Gate(SlotState &slot);
		void Silence(uint8_t index);

		// Evaluating.
		void Pass(uint8_t index, bool frame, const Edge &edge);
		void Emit(uint8_t index, const PlanAction &action, const ActionState &state, TransitionKind kind);
		ActionReading
		ReadView(const SlotState &slot, const ActionView &view, core::Name action, bool sampled) const;

		// Rebinding.
		void EndRebind(SlotState &slot, RebindPhase phase);
		bool CommitCapture(uint8_t index);

		std::vector<NamedLayer> Layers;
		MapDefinition Merged;
		uint32_t Revision = 1;

		DeviceRegistry Registry;
		std::array<Source, MAXIMUM_DEVICES> Sources;
		std::vector<Reservation> Reserved;
		std::vector<PadSeat> Remembered;
		uint32_t SeatsRevision = 0;
		// Devices whose player was decided by a person, the game or a seat, by index.
		std::bitset<MAXIMUM_DEVICES> Settled;
		// Those among them that a seat decided and nobody has used since.
		std::bitset<MAXIMUM_DEVICES> Recalled;
		// Pads nobody has that pressed the join action in this tick.
		std::vector<DeviceHandle> Joining;
		std::array<SlotState, MAXIMUM_SLOTS> Slots;
		std::vector<PlayedRumble> Rumbles;
		std::vector<PadCalibration> Calibrated;
		uint32_t CalibratedRevision = 0;
		std::optional<CalibrationSession> Session;
		std::array<PadTuning, scene::MAX_CONTROLLERS> Tunings;
		// What each player pressed or pushed last.
		std::array<DeviceHandle, MAXIMUM_SLOTS> LastUsed{};
		// `MapOf`'s answers, and the revisions they were made from.
		struct BoundMap {
			uint32_t Map = 0;
			uint32_t Profile = 0;
			std::string Model;
			MapDefinition Definition;
		};
		std::array<BoundMap, MAXIMUM_SLOTS> Bound;

		std::vector<Queued> Queue;
		size_t QueueFirst = 0;
		size_t QueueCount = 0;
		double LastDue = 0.0;
		uint64_t PreviousNanoseconds = 0;
		// What each source of the host was heard to do.
		struct SourceProgress {
			// The last event read.
			uint64_t Sequence = 0;
			// The keys and mouse buttons it holds, by `ControlDescription::Index`.
			std::array<std::bitset<256>, 2> Held;
		};
		std::array<SourceProgress, MAXIMUM_INPUT_SOURCES> Heard;
		double PresentSeconds = 0.0;
		// The end of the tick being sampled.
		double TickEnd = 0.0;
		uint64_t TouchesRead = 0;
		uint32_t PrimaryContact = 0;
		TouchSurface Surface;
		// The virtual device of the touch controls, while they are there.
		DeviceHandle TouchSource;
		uint64_t TouchOwner = 0;
		bool TouchesPrimed = false;
		// Where each logical key was last seen on the board, by key ordinal, or zero.
		std::array<uint8_t, static_cast<size_t>(scene::KeyCode::KeyboardCount)> PlaceOfKey{};

		Levels TickLevels;
		Levels FrameLevels;

		uint64_t TickNumber = 0;
		uint64_t NextToken = 1;
		uint32_t NextOrder = 1;
		bool InFrame = false;
		bool Focused = true;

		Ring<ActionTransition, TRANSITION_CAPACITY> Happened;
		Ring<DeviceNotice, 64> Noticed;
		InputCounters Counts;
		bool TraceOn = false;
		std::vector<TracedEvent> Traced;
		uint64_t TracedCount = 0;
	};

	// The map every client starts from: `Move`, `Jump`, `Look`, `PointerLook`,
	// `Zoom`, `ZoomStep`, `ShiftLock`, `ToggleChat` and `Fire`, bound as the
	// engine's own controls always were. A project's map lies over it.
	const MapDefinition &DefaultMap();
}

#pragma once

// An action map as an author writes it: what the game can be asked to do and
// which controls ask for it.
//
// The source form is JSON a person can read and diff. `EncodeMap` is the
// canonical form: one byte string for one meaning, whatever order the source
// listed its rows in, and its hash is the signature a profile and a recording
// name the map by.
//
// **A name is the identity.** Actions, contexts and binding slots are found by
// name in files, profiles and scripts, so reordering a map changes nothing that
// was saved against it. A renamed action lists its old names in `Aliases`.
//
// @tier L8 · shared

#include <engine/core/types/Vector2.hpp>
#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/TouchLayout.hpp>
#include <engine/inputactions/Value.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {

	// Hard ceilings on one map. A map over any of them is refused.
	//@{
	inline constexpr size_t MAXIMUM_MAP_BYTES = 1024 * 1024;
	inline constexpr size_t MAXIMUM_JSON_DEPTH = 16;
	// Fields in one object, over twice what the largest kind of row has.
	inline constexpr size_t MAXIMUM_JSON_FIELDS = 64;
	inline constexpr size_t MAXIMUM_ACTIONS = 1024;
	inline constexpr size_t MAXIMUM_CONTEXTS = 128;
	inline constexpr size_t MAXIMUM_CONTEXTS_PER_ACTION = 16;
	inline constexpr size_t MAXIMUM_BINDINGS_PER_ACTION = 32;
	inline constexpr size_t MAXIMUM_BINDINGS = 8192;
	inline constexpr size_t MAXIMUM_PARTS = 32768;
	inline constexpr size_t MAXIMUM_PROCESSORS = 8;
	inline constexpr size_t MAXIMUM_CURVE_POINTS = 16;
	inline constexpr size_t MAXIMUM_MODIFIERS = 4;
	inline constexpr size_t MAXIMUM_SEQUENCE_STEPS = 16;
	inline constexpr size_t MAXIMUM_ALIASES = 16;
	inline constexpr uint32_t MAXIMUM_INTERACTION_TICKS = 60 * 60;
	inline constexpr size_t MAXIMUM_ISSUES = 256;
	//@}

	// One thing wrong with a map or profile, and where.
	//
	// @since v0.28
	struct MapIssue {
		// The path to the row: `actions.Move.bindings[1].control`.
		std::string Where;
		// What is wrong with it.
		std::string Message;
		// Whether the map is refused for it. Anything else is a warning.
		bool Fatal = true;
	};

	// How several bindings of one action make one value.
	//
	// @since v0.28
	enum class Aggregation : uint8_t {
		// The binding furthest from neutral, the first listed on a tie.
		Highest,
		// The binding that came on last.
		Latest,
		// All of them added, a stick kept inside its unit circle.
		Sum,
		// Not a policy. The count.
		Count,
	};

	// When an action takes its controls away from contexts of lower priority.
	//
	// @since v0.28
	enum class ConsumeMode : uint8_t {
		// The controls stay visible below.
		Never,
		// Once the action performs.
		Performed,
		// From the moment a control of it is used.
		Active,
		// Not a mode. The count.
		Count,
	};

	// One step of the value's path from control to action.
	//
	// @since v0.28
	enum class ProcessorKind : uint8_t {
		// `min` and `max` on each axis: below is zero, above is one. Between them the
		// value is stretched over the whole range unless `rescale` is false.
		Deadzone,
		// The same on the length of a stick, keeping its direction.
		RadialDeadzone,
		// Cuts the length to one.
		Normalize,
		// Flips the axes `x`, `y` and `z` name.
		Invert,
		// Multiplies by `x`, `y` and `z`.
		Scale,
		// Keeps each axis between `min` and `max`.
		Clamp,
		// Raises the length to a power, keeping the direction.
		Exponent,
		// Maps the length through authored points.
		Curve,
		// One or zero, with a press and a release point.
		Threshold,
		// Swaps X and Y.
		SwapAxes,
		// Not a processor. The count.
		Count,
	};

	// One authored processor. The fields a kind does not use stay at their
	// defaults and are not written.
	//
	// @since v0.28
	struct ProcessorDefinition {
		// Which transform.
		ProcessorKind Kind = ProcessorKind::Normalize;
		// `Deadzone` and `Clamp` bounds; `Threshold` release and press points.
		//@{
		float Minimum = 0.0f;
		float Maximum = 1.0f;
		//@}
		// `Scale` factors, `Invert` flags as 0 or 1, `Exponent`'s power in X, or
		// whether a deadzone rescales, as 0 or 1 in X.
		core::Vector3 Amount{1.0f, 1.0f, 1.0f};
		// `Curve` points, by rising X.
		std::vector<core::Vector2> Points;

		// Whether two processors do the same.
		bool operator==(const ProcessorDefinition &) const = default;
	};

	// When a held control counts as the action.
	//
	// @since v0.28
	enum class InteractionKind : uint8_t {
		// While it is held.
		Press,
		// For one tick when it is let go.
		Release,
		// After it was held for `Ticks`, until it is let go.
		Hold,
		// For one tick when it is let go within `Ticks`.
		Tap,
		// For one tick on the `Count`th tap, each within `Ticks` of the last.
		MultiTap,
		// At once, then again after `Ticks`, then every `IntervalTicks`.
		Repeat,
		// For one tick when it is let go after longer than `Ticks`: what a `Tap` of the
		// same ticks is not.
		SlowPress,
		// Not an interaction. The count.
		Count,
	};

	// One authored interaction. Time is counted in simulation ticks, so a frame
	// rate cannot turn a tap into a hold.
	//
	// @since v0.28
	struct InteractionDefinition {
		// Which rule.
		InteractionKind Kind = InteractionKind::Press;
		// How long, by kind.
		uint32_t Ticks = 0;
		// Ticks between repeats.
		uint32_t IntervalTicks = 0;
		// Taps a `MultiTap` wants.
		uint32_t Count = 2;

		// Whether two interactions are the same rule.
		bool operator==(const InteractionDefinition &) const = default;
	};

	// How a binding's controls make its value.
	//
	// @since v0.28
	enum class BindingShape : uint8_t {
		// One control.
		Control,
		// Two controls: positive, negative. A direction may be left out, and a
		// signed axis on one side drives both.
		Axis,
		// Four controls: up, down, left, right, with the same freedom.
		Composite2D,
		// Six controls: right, left, up, down, backward, forward, as X, Y and Z.
		Composite3D,
		// Controls pressed one after another, each within `StepTicks`.
		Sequence,
		// Another action's value.
		Action,
		// Not a shape. The count.
		Count,
	};

	// How many controls a shape has, or zero for a variable number.
	size_t PartCountOf(BindingShape shape);

	// The JSON field names of a shape's controls, in their stored order.
	std::span<const std::string_view> PartNamesOf(BindingShape shape);

	// One way to ask for an action.
	//
	// @since v0.28
	struct BindingDefinition {
		// The slot's name inside its action, which a profile's override is saved
		// under. Empty in a source means the scheme and the count within it.
		std::string Id;
		// Which prompts and rebinding rows it belongs to: `KeyboardMouse`,
		// `Gamepad`, `Touch`, `Virtual` or a name of the author's. Empty in a
		// source means what its first control suggests.
		std::string Scheme;
		// How the controls combine.
		BindingShape Shape = BindingShape::Control;
		// Control paths in the shape's order, or the one action name.
		std::vector<std::string> Controls;
		// Controls that must all be held for this one to count.
		std::vector<std::string> Modifiers;
		// Whether Shift, Control and Alt must be up unless listed.
		bool Exact = false;
		// Whether opposite directions held together give the one pressed last. Off,
		// they cancel.
		bool LatestWins = false;
		// Whether a sum of directions may be longer than one.
		bool Unbounded = false;
		// Whether it still counts while the interface has the device.
		bool WhileProcessed = false;
		// Ticks a `Sequence` allows between steps.
		uint32_t StepTicks = 30;
		// When it counts.
		InteractionDefinition Interaction;
		// Value transforms, in order.
		std::vector<ProcessorDefinition> Processors;

		// Whether two bindings are the same.
		bool operator==(const BindingDefinition &) const = default;
	};

	// A binding as a person reads it, `Left Ctrl + S`, or empty for one that names
	// no control.
	std::string DisplayOf(const BindingDefinition &binding);

	// The same with each control as `name` has it.
	std::string
	DisplayOf(const BindingDefinition &binding, const std::function<std::string(ControlId)> &name);

	// One thing a player can ask for.
	//
	// @since v0.28
	struct ActionDefinition {
		// The stable name.
		std::string Name;
		// Its value's shape.
		ValueKind Kind = ValueKind::Boolean;
		// How its bindings combine.
		Aggregation Combine = Aggregation::Highest;
		// When it hides its controls from lower contexts.
		ConsumeMode Consume = ConsumeMode::Active;
		// The contexts it is live in. Empty in a source means `Gameplay`.
		std::vector<std::string> Contexts;
		// Names it had before, whose saved overrides it takes over.
		std::vector<std::string> Aliases;
		// What a settings row says, as text or a localization key.
		std::string DisplayName;
		// The settings group.
		std::string Category;
		// Whether a player may rebind it.
		bool Rebindable = true;
		// Whether a player may turn holding it into toggling it. The author says,
		// because a toggled Fire is not a kindness.
		bool Toggleable = false;
		// The ways to ask for it, in authored order.
		std::vector<BindingDefinition> Bindings;

		// Whether two actions are the same.
		bool operator==(const ActionDefinition &) const = default;
	};

	// A group of actions that is live or not as one.
	//
	// @since v0.28
	struct ContextDefinition {
		// The stable name.
		std::string Name;
		// Higher hears a control first.
		int32_t Priority = 0;
		// Whether it is live before anybody pushes it.
		bool Active = false;
		// Whether every control stops here while it is live.
		bool Modal = false;

		// Whether two contexts are the same.
		bool operator==(const ContextDefinition &) const = default;
	};

	// How a second person joins by a press of their own pad.
	//
	// @since v0.28
	struct JoinDefinition {
		// The action whose pad buttons ask for it. On a pad that has a player it is an
		// action like any other.
		std::string Action;
		// How many local players there may be, the first included.
		uint8_t Players = 8;
		// Whether the first pad waits too, for a game whose first player may be at the
		// keyboard. Otherwise that player has it.
		bool FirstPadWaits = false;

		// Whether two are the same.
		bool operator==(const JoinDefinition &) const = default;
	};

	// Whether a binding can ask to join: one button of a pad, pressed alone.
	bool IsJoinBinding(const BindingDefinition &binding);

	// A whole map. Rows are sorted by name once parsed, so two sources with one
	// meaning are equal.
	//
	// @since v0.28
	struct MapDefinition {
		// The source schema this build reads.
		static constexpr uint32_t VERSION = 1;

		// What the project calls it.
		std::string Name;
		// The contexts, by name.
		std::vector<ContextDefinition> Contexts;
		// The actions, by name.
		std::vector<ActionDefinition> Actions;
		// How people join, or nothing when the game decides that.
		std::optional<JoinDefinition> Join;
		// The buttons and sticks of a touch screen, by name.
		std::vector<TouchControlDefinition> Touch;

		// One row by name, or null.
		//@{
		const ActionDefinition *FindAction(std::string_view name) const;
		ActionDefinition *FindAction(std::string_view name);
		const ContextDefinition *FindContext(std::string_view name) const;
		ContextDefinition *FindContext(std::string_view name);
		//@}

		// The same before the rows are sorted, by looking at each.
		const ActionDefinition *FindActionUnsorted(std::string_view name) const;

		// Whether two maps mean the same.
		bool operator==(const MapDefinition &) const = default;
	};

	// The context an action with none is in, live from the start.
	inline constexpr std::string_view DEFAULT_CONTEXT = "Gameplay";

	// Reads a source. Fills in every default, sorts the rows and checks limits,
	// names, paths and value kinds, so a parsed map is one `Compile` accepts.
	//
	// @param issues Everything found, up to `MAXIMUM_ISSUES`.
	// @return Nothing when any issue is fatal.
	std::optional<MapDefinition> ParseMap(std::string_view source, std::vector<MapIssue> &issues);

	// Puts a map built in code into the parsed form, with the same checks.
	//
	// @return False when any issue is fatal.
	bool NormalizeMap(MapDefinition &map, std::vector<MapIssue> &issues);

	// The source of a map. Parsing it gives the same map.
	std::string WriteMap(const MapDefinition &map);

	// Lays maps over one another: a later action or context replaces the earlier
	// one of its name whole. A later touch control changes only what it says, and an
	// action that a touch control asks for gets a binding to it unless it has one.
	MapDefinition MergeMaps(std::span<const MapDefinition> layers);

	// The canonical bytes. The same for every source with one meaning.
	std::vector<std::byte> EncodeMap(const MapDefinition &map);

	// Reads canonical bytes back. The bytes are untrusted and every check of
	// `NormalizeMap` applies.
	std::optional<MapDefinition> DecodeMap(std::span<const std::byte> bytes);

	// The hash of the canonical bytes, in sixteen hexadecimal digits.
	std::string SignatureOf(const MapDefinition &map);

	// The names the enumerations have in a source.
	//@{
	std::string_view Describe(Aggregation policy);
	std::string_view Describe(ConsumeMode mode);
	std::string_view Describe(ProcessorKind kind);
	std::string_view Describe(InteractionKind kind);
	std::string_view Describe(BindingShape shape);
	//@}

	// Reads one binding as a map's `bindings` array spells it: a path, or an
	// object. What a profile and a script hand over.
	//
	// @param where The path issues are reported under.
	std::optional<BindingDefinition>
	ParseBinding(std::string_view source, std::string_view where, std::vector<MapIssue> &issues);

	// One binding's source, compact.
	std::string WriteBinding(const BindingDefinition &binding);
}

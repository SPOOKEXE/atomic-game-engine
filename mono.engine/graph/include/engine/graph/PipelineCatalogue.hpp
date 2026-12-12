#pragma once

// What sorts of node a render pipeline can hold, and which of their slots may
// be joined to which.
//
// **Two things a diagram does not need and an editor cannot work without.** The
// Render Pipeline widget could draw the standard frame and nothing else,
// because a panel that offers "add a node" has to have a list to offer and a
// panel that lets somebody drag a wire has to be able to refuse one. Neither
// question has an answer in `RenderGraph`: a node there carries a `Kind` that
// an executor switches on, and nothing says what kinds exist or what they take.
//
// ## Ports are resource slots, not a second graph
//
// A `RenderGraph` node names the resources it reads and writes; it has no
// wires. That is how a frame actually works - a shadow map is written once and
// sampled by everything - and it is deliberately kept.
//
// So a **port is a named slot that a resource is bound into**, and a **link is
// two nodes agreeing about one resource**: the writer's output slot and the
// reader's input slot both name it. Dragging a wire in the editor records
// `EditKind::Reads`; there is no new runtime concept and no second description
// of the frame to keep in step. `docs/DEFERRED.md` D00016 is the entry about
// having had three of those at once, and this is written not to add a fourth.
//
// ## What "typed" refuses
//
// A slot declares the `ResourceKind` it accepts. A depth buffer cannot be
// dropped into a slot that wants a colour attachment, and the editor can say so
// while the wire is still being dragged rather than after a compile.
//
// **One narrowing rule, and it is the one the hardware has.** A `Texture` input
// accepts a `Colour` or a `Depth` output, because sampling something that was
// rendered into is exactly what a shadow map and a mirror are. The reverse is
// refused: a pass cannot render *into* something declared as a sampled texture.
//
// ## Registered by hand
//
// `RegisterRenderNodeKinds` lists them, the way `scene::RegisterSceneClasses`
// lists classes. There is no scan and no discovery, for that function's reason:
// what a pipeline can contain must not depend on which translation units
// happened to be linked.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/graph/Precision.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/graphcore/Schema.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::graph {

	// Whether a slot is fed or feeds.
	//
	// @since v0.11
	enum class PortDirection : uint8_t {
		// A resource the node reads. Drawn on the left, and the end a wire
		// lands on.
		Input,

		// A resource the node writes. Drawn on the right, and the end a wire
		// leaves from.
		Output,
	};

	// A stable, human-readable name for a direction.
	//
	// @param direction The direction to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(PortDirection direction);

	// One named, typed slot on a node kind.
	//
	// @since v0.11
	struct PortSpec {
		// What the slot is called - `colour`, `depth`, `shadow`.
		//
		// **The slot's name and not the resource's.** Two frames may bind
		// different resources into the same slot, and an editor labels the slot
		// so that an unbound one still reads as something rather than as a gap.
		core::Name Name{};

		// What may be bound into it.
		ResourceKind Kind = ResourceKind::Colour;

		// What this slot produces, or expects to be handed.
		//
		// **A preference and not a requirement.** A pass that samples an
		// `RGBA16F` where it declared `RGBA8` works perfectly well; a pass that
		// *writes* fewer bits than the reader wanted loses them. So a format
		// mismatch is a mark on the wire rather than a refusal - see
		// `IsLossy`, and `DiagnosticKind::FormatOverspend` for the frame
		// that spent four times the bits it needed on its normals.
		ResourceFormat Format = ResourceFormat::RGBA8;

		// Whether the node is incomplete without it.
		//
		// **A warning and not a refusal.** Somebody building a pipeline works in
		// whatever order suits them, and a panel that refused to hold a
		// half-wired node would be one nobody could use - `PipelineDocument`'s
		// `Record` makes the same argument about validation.
		bool Required = true;

		// One line for a tooltip. Empty is allowed and reads as no tooltip.
		std::string Summary{};

		// Output consumed inside this node, such as a chain intermediate or depth attachment.
		// Its allocation stays visible even when no later node reads it.
		bool InternalUse = false;

		// What an output's pixels hold, which is what decides the precisions an
		// author may pick for it. See `CheckPrecision`. Inputs leave these alone.
		//@{
		// What the fourth channel carries.
		AlphaUse Alpha = AlphaUse::Unused;
		// The values the pass writes.
		ValueRange Range = ValueRange::Unit;
		// The format is part of what the node is: a storage image whose shader
		// declares it, a plane read back as exact bytes, or a node with a format
		// setting of its own. Only the port's own precision is legal.
		bool FixedFormat = false;
		//@}
	};

	// Where a kind belongs in the add menu.
	//
	// **Presentational, and the executor never branches on it.** The split is
	// the vocabulary a frame is described in: something produces geometry,
	// something composites what was produced, something puts the result on a
	// screen. A menu that listed thirty kinds in one flat list would be one
	// nobody could find anything in.
	//
	// @since v0.11
	enum class NodeCategory : uint8_t {
		// Draws world geometry - shadow, surface, opaque, transparent.
		Draw,

		// Reads one image and writes another - tone mapping, bloom, a blur.
		Composite,

		// Draws over the frame rather than into the world - overlay, interface.
		Interface,

		// Puts a frame somewhere - the swapchain, a capture.
		Output,
	};

	// A stable, human-readable name for a category.
	//
	// @param category The category to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(NodeCategory category);

	// How an authored node parameter is edited.
	//
	// The graph stores parameter values as text. This tag only chooses the
	// Studio control that authors that text and has no effect at runtime.
	//
	// @since v0.20
	enum class ParameterWidget : uint8_t {
		// Free-form text.
		Text,

		// A numeric value.
		Number,

		// A true or false choice.
		Toggle,

		// One value from ParameterSpec::Options.
		Select,
	};

	// One typed parameter accepted by a node kind.
	//
	// Values remain text in RenderGraph. This schema gives editors one source
	// for labels, defaults, choices, and numeric bounds.
	//
	// @since v0.20
	struct ParameterSpec {
		// The stable key written into a pipeline document.
		core::Name Name;

		// What an editor displays beside the control.
		std::string Label;

		// Which control authors the value.
		ParameterWidget Widget = ParameterWidget::Text;

		// The text used when a node has no authored value.
		std::string Default;

		// Choices for Select. Empty for every other widget.
		std::vector<std::string> Options;

		// Inclusive numeric bounds. They apply only when HasRange is true.
		//@{
		double Minimum = 0.0;
		double Maximum = 0.0;
		bool HasRange = false;
		//@}
	};

	// Device features a node kind needs before it may be installed.
	//
	// The graph layer only declares the requirements. A device adapter probes
	// its own capabilities and checks them without exposing a device type here.
	//
	// @since v0.20
	struct NodeRequirements {
		// Requires compute pipeline support.
		bool Compute = false;

		// Requires read-write texture bindings.
		bool StorageTextures = false;

		// Requires indirect draw argument buffers.
		bool IndirectDraws = false;

		// Benefits from timestamps but remains runnable without them.
		bool TimestampsUseful = false;

		// Simultaneous colour attachments required by this node.
		uint32_t ColourTargets = 0;

		// Colour formats that must be creatable.
		std::vector<ResourceFormat> Formats;

		// A kind that may replace this one on a less capable device.
		core::Name FallbackKind;
	};

	// One sort of node, with its slots.
	//
	// @since v0.11
	struct NodeKindSpec {
		// What an executor switches on, and what an `AddNode` edit records.
		core::Name Kind;

		// What to call it in a menu. Falls back to `Kind` when empty.
		std::string Label;

		// One line under the label in the add menu.
		std::string Summary;

		// Where it sits in the menu.
		NodeCategory Category = NodeCategory::Draw;

		// Its slots, in the order they are drawn down each side.
		//@{
		std::vector<PortSpec> Inputs;
		std::vector<PortSpec> Outputs;
		//@}

		// Whether this kind produces something from nothing.
		//
		// **A fact about the pass, and the term the "must have an input" rule
		// turns on.** A shadow pass renders the world from a light and reads
		// nothing from the frame; a clear writes a constant; a velocity pass
		// reads the scene rather than a target. Everything else that declares no
		// inputs is a box no wire can reach - which is what `overlay` and
		// `interface` were before `Source` existed, and the reason the rule
		// exists.
		//
		// **Not derived from `Category`.** It was, and `clear` broke it: a pass
		// can be a compositing kind and still be a source, and the category is
		// about where a menu puts it rather than about what it reads.
		bool Source = false;

		// What scope a node of this kind gets when one is added.
		//
		// **A default and not a rule.** How often a pass runs is a property of
		// what the pass does, so the catalogue is where the right answer lives -
		// but `RenderGraph` lets a node say otherwise and an author may have a
		// reason.
		NodeScope Scope = NodeScope::View;

		// The queue used when a node does not author a queue override.
		ExecutionQueue Queue = ExecutionQueue::Graphics;

		// Upload nodes can omit optional compute when explicitly confined to transfer.
		bool TransferOnlyFallback = false;

		// Whether the built-in renderer installs a handler for this kind.
		//
		// Custom render handlers are installed at runtime and do not set this.
		bool BuiltInBackend = false;

		// Whether one pipeline may contain this kind more than once.
		bool Repeatable = false;

		// Whether an authored node may override Scope.
		bool FlexibleScope = false;

		// Typed authored settings, in editor order.
		//
		// `Register` appends the precision settings: `precision` when any output
		// has a width to choose, and `precision.<port>` for each when more than one
		// does. Their options are `auto` and the words `LegalPrecisions` returns.
		std::vector<ParameterSpec> Params;

		// Device features required by this kind.
		NodeRequirements Needs;

		// The shader this kind runs when a node does not name one.
		//
		// **What makes a catalogue entry a working pass rather than a word.**
		// `raster` runs whatever a node's `shader` parameter names and does
		// nothing without one - which is right for a kind that *is* "somebody's
		// shader". An effect like `ssao` is not that: it has one correct
		// implementation, the engine ships it, and asking every author to type
		// its filename would be a setting with one right answer.
		//
		// **Still overridable.** A node naming its own shader beats this, so a
		// kind with a default is a starting point rather than a fixed pass -
		// which is the difference between shipping an ambient-occlusion pass and
		// shipping *the* ambient-occlusion pass.
		//
		// Empty for kinds whose behaviour is not a fullscreen shader at all -
		// `opaque` rasterises geometry and `entities` produces a list.
		//
		// @since v0.11
		std::string DefaultShader;

		// Storage policy for outputs whose kind does not imply one. History nodes
		// state how many successful generations their backend may read.
		ResourceLifetime Lifetime = ResourceLifetime::Transient;
		// History reads used by this object.
		uint32_t HistoryReads = 0;

		// Derived common kind and port declaration, rebuilt by Register from Kind,
		// Inputs and Outputs. Installed consumers read this immutable projection.
		graphcore::NodeSchema Declaration{};

		// Finds an installed port by its declaration-local position on one side.
		const graphcore::PortSchema *DeclaredPort(PortDirection direction, size_t index) const;
		// Finds an installed port by stable name on one side.
		const graphcore::PortSchema *DeclaredPort(PortDirection direction, std::string_view name) const;
	};

	// Closed common-schema type token for a render resource role; unknown kinds return empty.
	std::string_view ResourcePortType(ResourceKind kind);
	// Resolves a common-schema render type token without changing out on refusal.
	bool ResourceKindFromPortType(std::string_view type, ResourceKind &out);

	// Whether a wire from an output of kind `from` may land in an input of kind
	// `to`.
	//
	// **Not symmetric, deliberately.** See the header: a rendered target may be
	// sampled, and a sampled texture may not be rendered into.
	//
	// @param from What the writing slot produces.
	// @param to   What the reading slot accepts.
	// @return Whether the editor should allow the connection.
	bool PortsCompatible(ResourceKind from, ResourceKind to);

	// One line saying why a connection was refused, for a panel to show.
	//
	// **Written here rather than in the widget**, because the rule is here: a
	// panel that phrased its own explanation would drift from what the check
	// actually does the first time the rule gained a case.
	//
	// @param from What the writing slot produces.
	// @param to   What the reading slot accepts.
	// @return The reason, or an empty view when the two are compatible.
	std::string_view WhyIncompatible(ResourceKind from, ResourceKind to);

	// Whether feeding `from` into `to` throws information away.
	//
	// **Separate from `PortsCompatible` because it is a different answer.** That
	// one says whether the connection is *legal*; this says whether it is
	// *lossy*. An editor refuses the first and marks the second, which is the
	// only way somebody notices they are writing an HDR frame into eight bits
	// per channel before it looks wrong on screen.
	//
	// Two ways to lose: fewer bits per pixel, or fewer channels. Block
	// compressed formats are always lossy as a destination and never as a
	// source, because nothing in a frame renders into one.
	//
	// @param from What the writing slot produces.
	// @param to   What the reading slot expects.
	// @return Whether information is lost.
	bool IsLossy(ResourceFormat from, ResourceFormat to);

	// One line saying what a lossy wire costs, for a panel to show.
	//
	// @param from What the writing slot produces.
	// @param to   What the reading slot expects.
	// @return The description, or an empty view when nothing is lost.
	std::string_view WhatIsLost(ResourceFormat from, ResourceFormat to);

	// Every node kind this process knows.
	//
	// **Process-wide and registered once**, which is `ecs::Classes`' shape and
	// for its reason: a kind is named in save files, in scripts and in a menu,
	// and a per-world table would let two worlds disagree about what `opaque`
	// means.
	//
	// @since v0.11
	class NodeCatalogue {
	  public:
		// Per-kind derived declaration ceiling, independent of the number of registered kinds.
		static constexpr size_t MAXIMUM_SCHEMA_PORTS = 4096;
		// Combined kind, port and type-token bytes accepted before deriving a declaration.
		static constexpr size_t MAXIMUM_SCHEMA_IDENTITY_BYTES = 262144;

		// Adds a kind, or replaces the one of that name.
		//
		// **Replaces rather than refuses**, so a game may correct a built-in
		// rather than having to work around it. `RegisterRenderNodeKinds` is
		// idempotent for the same reason.
		//
		// @param spec The kind. Copied.
		// @return `false` for invalid or over-budget declarations or failed allocation.
		// Refusal preserves the previously registered spec.
		static bool Register(NodeKindSpec spec);

		// One kind.
		//
		// **The pointer is valid until the next `Register`, and the mutex does
		// not extend past the return.** `All` carried that contract from the
		// start and `Find` did not, which made the two look like different
		// strengths of the same guarantee when they are the same one.
		// `Specs` is a sorted vector, so a `Register` does `push_back` and
		// `std::sort`: the pointer can dangle on a reallocation, and it can
		// silently name a *different* kind without dangling if the sort moved
		// another spec into that slot. The second is the one to be afraid of.
		//
		// **Safe today because registration is init-only.**
		// `RegisterRenderNodeKinds` is called once by the client and once by
		// the studio, and nothing else registers outside tests. The hazard is
		// `Register`'s own documented intent that a game may correct a
		// built-in, which would put a `Register` after a `Find`. If that ever
		// becomes real, the table has to stop being a sorted vector first;
		// widening the lock would not help, because the caller holds the
		// pointer and the lock is gone by then.
		//
		// @param kind Which.
		// @return The spec, or null when nothing registered that name. Valid
		//         until the next `Register`.
		static const NodeKindSpec *Find(core::Name kind);

		// Every kind, sorted by `Kind`'s text.
		//
		// **Sorted rather than in registration order**, so a menu reads the same
		// way whatever order the registrations happened to run in - the same
		// argument `PipelineSet::Names` makes about a save file.
		//
		// @return The specs. Valid until the next `Register`; the mutex does
		//         not extend past the return. See `Find` for what a later
		//         `Register` does to a span taken from here.
		static std::span<const NodeKindSpec> All();

		// Forgets everything. For tests, which need a table they control.
		static void Reset();
	};

	// The declaration of a kind: the registered one, or the built-in one when
	// nothing registered that name.
	//
	// What a document needs to resolve a port before any host has called
	// `RegisterRenderNodeKinds`. It never changes the catalogue.
	//
	// @param kind Which.
	// @return The spec, or null for a kind nobody declares. Valid until the next `Register`.
	const NodeKindSpec *FindNodeKind(core::Name kind);

	// Registers or replaces one render node kind.
	//
	// This is the public extension door. Built-in registration and native
	// adapters use the same catalogue entry, so Studio, validation, scheduling,
	// and execution cannot learn different metadata.
	//
	// @param spec The complete node declaration.
	// @return False when Kind is invalid.
	// @since v0.20
	bool RegisterNodeKind(NodeKindSpec spec);

	// One slot of one node, resolved.
	//
	// **What a hit-test hands back and what a link is made of**, so an editor
	// never has to carry a node and an index in two variables that can disagree.
	//
	// @since v0.11
	struct PortRef {
		// Which node.
		core::Name Node;

		// Which side.
		PortDirection Direction = PortDirection::Input;

		// Which slot, by position in the kind's list.
		//
		// **An index and not a name, and this is the one place that is right.**
		// A `PortRef` lives for the length of a drag; it is never saved and
		// never crosses a boundary, which is exactly the condition rule 4
		// names. The document records resource *names*.
		uint32_t Slot = 0;

		// Whether it refers to anything.
		bool IsValid() const {
			return Node.IsValid();
		}

		// Whether two references name the same slot.
		bool operator==(const PortRef &other) const = default;
	};

	// The built-in node kinds available to authored render graphs.
	//
	// Idempotent.
	void RegisterRenderNodeKinds();
}

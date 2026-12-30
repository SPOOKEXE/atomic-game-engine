#pragma once

// A render graph as a list of edits, so it can be saved, scripted and undone.
//
// **The same decision as `bake::GraphDocument`, one module over**, and
// deliberately the same shape: an ordered record of edits, replayed to build,
// written to save, truncated to undo. A Render Pipeline widget and an Assets
// Pipeline widget are asked for together, and two editors that agreed about
// nothing would be two sets of bugs - so the operation record, the position
// based references, the text format and the escaping rules are held in common.
// What differs is the vocabulary, because a bake chain and a frame are not the
// same kind of graph.
//
// ## Why the vocabularies differ
//
// `bake::Graph` wires an output into an input, so its document has `connect`.
// `graph::RenderGraph` has no wires: a node names the resources it reads and
// writes, and the order it runs in is the order it was declared in. So this
// document has `resource`, `reads` and `writes` instead - which is the same
// information, stated the way the runtime states it.
//
// **`enable` is here because switching a pass off is an edit like any other.**
// `RenderGraph::SetEnabled` was written as an operation rather than a field for
// exactly this: a pass somebody turned off has to survive a save, and a node
// nobody demanded is a different thing from one somebody disabled.
//
// ## A subgraph is a document with a boundary, and a composite is a use of one
//
// `input` and `output` edits name declared resources and make a document a
// **subgraph**: something to place inside a frame, never a frame. A node of kind
// `composite` whose `graph` setting names a subgraph stands for its nodes, and
// its ports are that subgraph's boundary names.
//
//     node "post" "composite" view
//     set "graph" "engine.image"
//     reads "wormholed" "colour"
//     writes "tonemapped"
//
// **Composites exist only in documents.** Replay expands them in place, so a
// `RenderGraph` never holds one and nothing past this file knows the structure
// was there. `ExpandDocument` states the rules.
//
// ## The UI is a consumer of this and not its owner
//
// Everything a Render Pipeline panel does is `Record` with a different
// `Operation`, so a script and a panel reach the same surface and a pipeline
// built either way saves identically. The rule is *"the API comes first and
// the UI is a consumer of it"*, and it is why this file exists before any
// widget does.
//
// @tier L9 · shared

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graphcore/Document.hpp>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::graph {

	// Which edit an `Operation` is.
	//
	// @since v0.11
	enum class EditKind : uint8_t {
		// Declares a resource.
		AddResource,

		// Declares a node.
		AddNode,

		// Adds a resource to a node's reads.
		Reads,

		// Adds a resource to a node's writes.
		Writes,

		// Turns a node on or off.
		Enable,

		// Configures the node being built.
		//
		// **Applies to the node above it**, exactly as `reads` and `writes` do,
		// so a node and everything about it is one contiguous run of lines. See
		// `Node::Parameters` for why a parameter is text.
		//
		// **Or to the node its `Name` gives**, wherever the line is. That is how
		// a setting reaches a node inside a composite, which has no line of its
		// own to follow.
		Set,

		// Places a node on an editor's canvas.
		//
		// **Editor metadata, and `Build` ignores it.** Where a box sits changes
		// how a pipeline reads and never what it computes, so moving one must
		// not be able to produce a different frame - the same exclusion
		// `rl-pipeline`'s `GraphSpec.content_hash` makes, and for the same
		// reason: a cosmetic drag that invalidated a compile would make the
		// editor unusable for the thing it is for.
		//
		// **An edit rather than a field on `AddNode`**, because a node is placed
		// far more often than it is added and a document is a list of what
		// somebody did. `PositionsOf` replays them; the last one for a name
		// wins.
		Move,

		// Editor-only node grouping, notes, mute state and selected preview.
		// Build ignores these records so canvas work cannot alter a frame.
		Group,
		Comment,
		Mute,
		Preview,

		// Marks a declared resource as something a composite's caller hands in,
		// or takes out. A document holding either is a subgraph.
		//@{
		Input,
		Output,
		//@}

		// States which version of its ports and parameters a subgraph is. One
		// without the line is version 1.
		Version,

		// Lets a composite of this subgraph set `Key` of the node `Target` under the
		// name `Name`. Lines that share a name are one parameter.
		Parameter,

		// Says what a port or parameter of an older `Number` is called since, so a
		// composite wired for that version still binds. `Key` is `input`, `output`
		// or `parameter`, and an invalid `Target` says it is gone.
		Migrate,

		// Opens a layer of a frame, which holds the nodes below it. `Key` is the image
		// it takes and `Target` the one it makes. See `FrameLayers.hpp`.
		Layer,

		// Puts the node above it at a point of the layer `Target` instead of where it
		// stands. `Key` is the point and `Value` the node it is measured from.
		At,
	};

	// A stable, human-readable name for an edit kind.
	//
	// **The same spelling the text format uses**, so a diagnostic and a saved
	// document never disagree about what something is called.
	//
	// @param kind The kind to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(EditKind kind);

	// One edit.
	//
	// **Every field rather than a variant**, matching `bake::Operation` and
	// `graph::Payload` for the reason both give: a plain struct copies, compares
	// and serialises without a visitor.
	//
	// @since v0.11
	struct Edit {
		// Which edit this is. Decides which fields below are read.
		EditKind Kind = EditKind::AddNode;

		// A resource's or a node's name.
		//
		// **A name and not an index, which is rule 4.** A document is exactly
		// the sort of thing a game file or an editor carries, and an index means
		// a different thing the moment a list is reordered.
		core::Name Name{};

		// `AddNode`'s kind - what an executor switches on. Apart from `Name`
		// because two shadow passes for two lights are one kind and two names.
		core::Name NodeKind{};

		// `AddResource`'s kind.
		ResourceKind Resource = ResourceKind::Colour;

		// `AddResource`'s pixel format.
		ResourceFormat Format = ResourceFormat::RGBA8;

		// `AddResource`'s size, or zero to follow the view.
		//@{
		uint32_t Width = 0;
		uint32_t Height = 0;
		//@}

		// `AddResource`'s fraction of the view, when the size is not absolute.
		uint32_t Divisor = 1;

		// Whether an `AddResource` survives this graph's transient lifetime.
		bool External = false;

		// `AddResource`'s executable compositor contract.
		ResourceAccess Access = ResourceAccess::Automatic;
		// Multisample count for the resource.
		uint32_t Samples = 1;
		// Texture depth in texels.
		uint32_t Depth = 1;
		// Texture array-layer count.
		uint32_t Layers = 1;
		// First mip level covered by the view.
		uint32_t FirstMip = 0;
		// Number of mip levels covered by the view.
		uint32_t MipCount = 1;
		// Colour interpretation of image texels.
		ResourceColourSpace ColourSpace = ResourceColourSpace::Automatic;
		// Alpha interpretation of image texels.
		ResourceAlphaSpace AlphaSpace = ResourceAlphaSpace::Automatic;
		// Bytes between consecutive buffer elements.
		uint32_t BufferStride = 0;
		// Resource lifetime policy in the graph.
		ResourceLifetime Lifetime = ResourceLifetime::Transient;
		// Stable identifier for owner.
		core::Name Owner{};
		// Generation used to invalidate stale history.
		uint32_t HistoryGeneration = 0;

		// `Reads` and `Writes`: which resource, by name.
		core::Name Target{};

		// `AddNode`'s partition, and the field the whole version turns on.
		NodeScope Scope = NodeScope::View;

		// `Enable`'s new state, and whether a `Layer` draws.
		bool Enabled = true;

		// `Input`: whether a caller may leave it unbound. Legal only when every
		// inner reader's port is itself optional; the unbound reads are dropped.
		// `Layer`: whether an editor shows it closed.
		bool Optional = false;

		// For `Set`: which parameter, and what to.
		//@{
		core::Name Key{};
		std::string Value{};
		//@}

		// `Move`'s destination, in canvas pixels.
		//
		// **Pixels and not columns.** `PipelineView` places a node by which
		// band and column it runs in, which is the right answer for a diagram
		// that draws itself; an editor is one somebody drags boxes around, and
		// the two coexist - `LayoutPipeline` is what an "arrange" button calls
		// to produce these.
		//@{
		float X = 0.0f;
		float Y = 0.0f;
		//@}

		// `Version`'s number, and the version a `Migrate` line starts from.
		uint32_t Number = 0;

		bool operator==(const Edit &) const = default;
	};

	// Why a document would not build or parse.
	//
	// @since v0.11
	enum class PipelineDocumentStatus : uint8_t {
		// It built, or it parsed.
		Ok,

		// An edit names a node or resource this document has not declared.
		UnknownName,

		// The graph refused the edit - a full graph, a duplicate resource name,
		// or an unnamed one.
		Refused,

		// Text that is not a document.
		Malformed,

		// The built graph does not compile. **Reported by `Build` rather than
		// left to the caller**, because a document that produces an
		// uncompilable graph is a broken save file and saying so at load is the
		// difference between a diagnostic and a black screen.
		Invalid,

		// The document has a boundary, so it is a part of a frame and not one.
		Subgraph,

		// A composite names a subgraph that neither the set nor the built-in
		// library holds, or names none.
		UnknownSubgraph,

		// A composite names a document with no boundary.
		NotSubgraph,

		// A subgraph contains itself, directly or through another.
		RecursiveSubgraph,

		// Composites nest deeper than `MAXIMUM_SUBGRAPH_DEPTH`.
		TooDeep,

		// A composite leaves a required input unbound.
		UnboundInput,

		// A composite names a port its subgraph's boundary does not have, or
		// binds one port twice.
		UnknownPort,

		// A composite's scope is not the scope of every node inside it.
		ScopeMismatch,

		// An `input` line marked optional feeds a node that needs it, or names a
		// resource the subgraph writes.
		BadInput,

		// A setting the node cannot take: a parameter a composite's subgraph does
		// not have or a value it refuses, or a precision that names no output or
		// that an output refuses.
		BadSetting,

		// Two nodes that write one resource ask for different precisions.
		PrecisionConflict,

		// A composite was wired for a newer version than its subgraph has.
		NewerVersion,

		// A `parameter` or `migrate` line that cannot be what it says.
		BadParameter,

		// A `layer` or `at` line cannot be what it says, or the layers cannot run in
		// that order.
		BadLayer,
	};

	// A stable, human-readable name for a status.
	//
	// @param status The status to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(PipelineDocumentStatus status);

	// Why a document would not parse, expand, replay or build.
	//
	// @since v0.27
	struct PipelineDocumentError {
		// The node, resource, port or line that was refused.
		core::Name Offender{};

		// One sentence naming what was refused and what was expected instead. When
		// the offender came out of a composite it ends with the line to look at: the
		// subgraph and the name inside it.
		std::string Reason{};
	};

	// The node kind that stands for a subgraph. Never in `NodeCatalogue`: its
	// ports depend on which subgraph it names.
	inline constexpr std::string_view COMPOSITE_KIND = "composite";
	// The composite setting that names the subgraph.
	inline constexpr std::string_view COMPOSITE_GRAPH_SETTING = "graph";
	// The composite setting that says which version of the subgraph its ports and
	// parameters were written for. A composite without one means the current one.
	// Every other setting of a composite is a parameter of its subgraph.
	inline constexpr std::string_view COMPOSITE_VERSION_SETTING = "version";
	// How many composites may sit inside one another.
	inline constexpr size_t MAXIMUM_SUBGRAPH_DEPTH = 16;

	// An ordered list of edits.
	//
	// @since v0.11
	class PipelineDocument {
	  public:
		// Appends an edit.
		//
		// **Nothing is validated here**, matching `bake::Document::Record`: an
		// editor lets somebody declare a read and then rename the resource, and
		// a record that refused mid-edit would be a panel nobody could use in
		// the order people work in. `Build` is where a document can be wrong.
		//
		// @param edit The edit. Copied.
		void Record(Edit edit);

		// Drops the last edit.
		//
		// @return `false` when there was nothing to drop.
		bool Undo();

		// Every edit, in order.
		//
		// @return A view valid until the next `Record`, `Undo` or `Clear`.
		std::span<const Edit> Edits() const {
			return Records;
		}

		// How many edits there are.
		size_t Count() const {
			return Records.size();
		}

		// Forgets everything.
		void Clear();

	  private:
		std::vector<Edit> Records;
	};

	// Several named pipelines, which is what one editor holds.
	//
	// **The requirement: many node trees in one editor, and render "as
	// different subpipelines".** A world does not have *a* pipeline any more
	// than it has *a* script: a frame may be described by a main pass chain, a
	// cheaper one for a reflection, and a debug one somebody switches to. This
	// is the container for that, and it is what a save file carries.
	//
	// **It is also a library.** A composite looks its subgraph up here before it
	// looks in the built-in library, so a set holding a pipeline named
	// `engine.image` replaces that subsystem in every frame that uses it.
	//
	// **Names are sorted on the way out.** A set written twice with the same
	// contents produces byte-identical text whatever order the editor happened
	// to add things in, which is what makes a save file diffable and a
	// round-trip test meaningful.
	//
	// @since v0.11
	// The collection is graphcore's `DocumentSet`, shared with the bake
	// pipeline set. An empty name is refused because it cannot be written back.
	class PipelineSet : public graphcore::text::DocumentSet<PipelineDocument> {};

	// Whether a document has a boundary. Such a document is never installed as a
	// frame and never offered as one.
	bool IsSubgraph(const PipelineDocument &document);

	// The names in a set that a world may select: every document with no boundary,
	// sorted by text.
	std::vector<core::Name> FrameNames(const PipelineSet &set);

	// Adds every document of one set to another and keeps every frame on both sides
	// what it was.
	//
	// A name that already means something else in `into` arrives as `prefix/name`,
	// with a number after it when that is taken too. So does a replacement for a
	// built-in subgraph, and a document that names one that was renamed. Composites
	// that arrive name their subgraphs by the new names, and nodes the frames of their
	// inner views (`Recursion.hpp`).
	//
	// @return Each arriving name's id to the name it has in `into`.
	std::unordered_map<uint32_t, core::Name>
	MergePipelines(PipelineSet &into, const PipelineSet &from, std::string_view prefix);

	// One port of a composite, read from its subgraph's boundary.
	//
	// @since v0.27
	struct BoundaryPort {
		// The resource's name inside the subgraph, which is the port's name.
		core::Name Name{};
		// What the caller binds into it.
		ResourceKind Kind = ResourceKind::Colour;
		ResourceFormat Format = ResourceFormat::RGBA8;
		// Whether the caller hands it in or takes it out.
		PortDirection Direction = PortDirection::Input;
		// Whether a composite is refused without it. An output never is.
		bool Required = false;
	};

	// The ports a composite of this document has, in boundary order.
	//
	// @param document The subgraph.
	// @param library  Where its own composites look first. May be null.
	// @return The ports. Empty for a document with no boundary or one that does
	//         not expand.
	std::vector<BoundaryPort>
	BoundaryOf(const PipelineDocument &document, const PipelineSet *library = nullptr);

	// The subgraphs the engine ships, sorted by text: `engine.geometry`,
	// `engine.image` and the rest of the default frame's parts, and `engine.post` for
	// the frames saved with it.
	std::span<const core::Name> BuiltinSubgraphs();

	// One of them as a document, or null for a name the engine does not ship.
	// Valid for the lifetime of the process.
	const PipelineDocument *BuiltinSubgraph(core::Name name);

	// The frames the engine ships for a world to select by name, sorted by text. Each
	// belongs to a way of looking at a world, which the camera's `Projection` decides:
	//
	// - `DefaultPBR`, a world in 3D. The whole frame.
	// - `DefaultOrthographic`, the same without cloud volumes, depth of field and shafts
	//   of light, which follow rays out from one eye.
	// - `DefaultPseudo3D`, that with the camera on whole pixels, for isometric and
	//   oblique worlds.
	// - `Default2D`, lit surfaces, a sky, blended surfaces, bloom and nothing else, with
	//   the camera on whole pixels. `sort` on its `visibility` node set to `y` puts what
	//   stands lower on the screen in front.
	// - `RasterUpscaled`, a world in 3D drawn small and brought up to size.
	// - `RayTracedPerformance` and `RayTracedQuality`, that with rays for its shadows,
	//   bounced light and reflections.
	// - `PathTraced`, that with paths for all of its light.
	//
	// Any of them draws any camera.
	//
	// @since v0.28
	std::span<const core::Name> BuiltinFrames();

	// One of them, or null for a name the engine does not ship. Valid for the lifetime
	// of the process.
	const PipelineDocument *BuiltinFrame(core::Name name);

	// What the engine ships under a name, a subgraph or a frame, or null.
	const PipelineDocument *BuiltinDocument(core::Name name);

	// The frame a name means: the set's own, or the built-in one the set does not
	// replace. Null for neither, and for a subgraph.
	const PipelineDocument *FindFrame(const PipelineSet &set, core::Name name);

	// Adds the frames of a game's set to `Enum.RenderingProfile`, so that a script can name
	// them. Whoever loads a set or adds a frame to one calls it.
	void OfferFrames(const PipelineSet &set);

	// A document with every composite replaced by the nodes it stands for.
	//
	// @since v0.27
	struct PipelineExpansion {
		// The flat document. Each node's own edits follow it, settings made from
		// outside included, and a node that ends up off is followed by its
		// `enable` edit.
		PipelineDocument Flat;

		// Where a node or resource that came out of a composite was written.
		struct Source {
			// The composite's path: `post`, or `outer/inner` when they nest. What a
			// profile sums by.
			core::Name Composite{};
			// The subgraph that holds the line, and the name it has there.
			core::Name Graph{};
			core::Name Inner{};
		};

		// By flat name id. Nodes and resources do not share a namespace.
		//@{
		std::unordered_map<uint32_t, Source> NodeSources;
		std::unordered_map<uint32_t, Source> ResourceSources;
		//@}

		// The composite a flat node came out of, invalid for a node of the document's
		// own.
		core::Name CompositeOf(core::Name node) const {
			const auto found = NodeSources.find(node.Id());
			return found == NodeSources.end() ? core::Name{} : found->second.Composite;
		}
	};

	// Says where a flat node or resource was written, as a clause to end a message
	// with: ` (node "blur" of subgraph "game.glow", placed by "bloom")`. Empty for a
	// name of the document's own.
	std::string SourceText(const PipelineExpansion &expansion, core::Name flat);

	// Replaces every composite with its subgraph's nodes.
	//
	// - **Lookup**: `library` first, then the built-in library. A name the
	//   library holds is used even when that document turns out to be unusable.
	// - **Ports**: a `reads` or `writes` line with no port name means the port of
	//   the same name as the resource. A bound boundary resource becomes the
	//   caller's resource with the caller's descriptor; an output the caller never
	//   declared is declared with the subgraph's own.
	// - **Unbound**: an output nobody takes stays an ordinary resource. A required
	//   input is refused. An optional one disappears with the reads of it.
	// - **Names**: an inner name keeps its spelling while it is free and becomes
	//   `<composite>/<name>` when it is taken. Names this document declares with
	//   `resource`, `node` or `writes` are taken wherever the line stands, so they
	//   always mean what this document says. Nodes and resources do not share a
	//   namespace.
	// - **Parameters**: a `set` line on a composite gives one of the subgraph's
	//   `parameter` lines a value for this instance alone. The inner node's own
	//   setting is the default.
	// - **Versions**: a composite that states an older version than its subgraph has
	//   is taken through the subgraph's `migrate` lines, one version at a time. One
	//   that states a newer version is refused.
	// - **Later edits reach inside**: `enable`, `set` and `move` find an inner node
	//   by its flat name, and `reads` an inner resource. `enable` on a composite
	//   switches every node in it and forgets none of their own states.
	// - **Scope**: a composite has the scope of every node inside it.
	//
	// A disabled composite is a set of disabled nodes and nothing more: a later
	// reader of a transient resource only they wrote makes `Build` refuse, exactly
	// as it does for one disabled node.
	//
	// A document with no composite comes back unchanged.
	//
	// @param document What to expand. May itself be a subgraph, whose boundary is kept.
	// @param library  The set the document belongs to. May be null.
	// @param out      Filled on success.
	// @param error    Filled on refusal.
	// @return `Ok`, or which rule was broken.
	PipelineDocumentStatus ExpandDocument(
		const PipelineDocument &document,
		const PipelineSet *library,
		PipelineExpansion &out,
		PipelineDocumentError &error
	);

	// The flat document alone, for code that walks or patches a frame node by node.
	// Every resource has a `resource` line here, before the node that first writes
	// it, so each one can be found and changed.
	//
	// @return The expansion, or an empty document when it was refused.
	PipelineDocument FlatDocument(const PipelineDocument &document, const PipelineSet *library = nullptr);

	// Expands a document and replays it into an empty graph, without validating the
	// resulting graph. Callers must validate or compile it before use. On refusal
	// the graph's contents are unspecified.
	//
	// A node may write a resource nobody declared: the output port it is written
	// through declares it, with that port's kind and format. Precision settings are
	// resolved here too, onto the descriptor of the resource each output writes, so
	// every reader and the byte counts see one format. A node that is switched off
	// asks for nothing.
	//
	// A subgraph replays so that it can be previewed: its inputs become external
	// resources.
	//
	// @param document The edits.
	// @param library  The set the document belongs to. May be null.
	// @param graph    Filled in. Must be empty.
	// @param error    Filled on refusal, untouched on success.
	// @param expanded Receives the flat document and where its nodes came from, for a
	//                 caller that refuses the graph later and has to say which line.
	// @return `Ok`, or why not.
	PipelineDocumentStatus ReplayDocument(
		const PipelineDocument &document,
		const PipelineSet *library,
		RenderGraph &graph,
		PipelineDocumentError &error,
		PipelineExpansion *expanded = nullptr
	);

	// The same against the built-in library alone, naming only the offender.
	PipelineDocumentStatus
	ReplayDocument(const PipelineDocument &document, RenderGraph &graph, core::Name &offender);

	// Replays and validates a document into a graph that can run as a frame.
	//
	// **Into an empty graph**, for `bake::Build`'s reason: replaying onto one
	// that already holds nodes would make a name resolve to something the
	// document did not declare.
	//
	// @param document The edits. A subgraph is refused.
	// @param library  The set the document belongs to. May be null.
	// @param graph    Filled in. Must be empty.
	// @param error    Filled on refusal, cleared on success.
	// @return `Ok`, or why not.
	PipelineDocumentStatus Build(
		const PipelineDocument &document,
		const PipelineSet *library,
		RenderGraph &graph,
		PipelineDocumentError &error
	);

	// The same against the built-in library alone, naming only the offender.
	PipelineDocumentStatus Build(const PipelineDocument &document, RenderGraph &graph, core::Name &offender);

	// Writes a document as version 4 text.
	//
	// **The same line-oriented shape `bake::Write` produces**, one edit per
	// line, so a saved pipeline reviews as a list of what somebody did and the
	// two editors' files look like each other.
	//
	//     resource "lit" colour RGBA16F divisor=2
	//     node "ssao" view
	//     node "second" "blur" view
	//     set "precision" "float11" "deferred-lighting"
	//     input "depth"
	//     input "shadow" optional
	//     version 2
	//     parameter "strength" "glow" "intensity"
	//     migrate 1 input "colour" "source"
	//
	// A resource line states its kind and format, then only the fields that
	// differ from the default as `key=value`: `size=1024x512`, `divisor`,
	// `external`, `access`, `samples`, `depth`, `layers`, `first-mip`, `mips`,
	// `colour-space`, `alpha`, `stride`, `lifetime`, `owner` and `generation`.
	// A node's kind is written when it is not the node's name, and a `set` line
	// names its node when that is not the one above.
	//
	// @param document The edits.
	// @return The text, ending in a newline.
	std::string Write(const PipelineDocument &document);

	// Reads a document back.
	//
	// **Round trips exactly**: `Read(Write(d))` is `d` for every document,
	// including the ones that would not build. One thing is normalised on the way
	// out: a `move` is written as whole pixels.
	//
	// Versions 1 to 3 load as well.
	//
	// @param text     What `Write` produced.
	// @param document Filled in. Cleared first.
	// @param error    Filled on refusal: the offending line, and its number with
	//                 what was expected there. Untouched on success.
	// @return `Ok`, or why not.
	PipelineDocumentStatus
	Read(std::string_view text, PipelineDocument &document, PipelineDocumentError &error);

	// The same, naming only the offending line.
	PipelineDocumentStatus Read(std::string_view text, PipelineDocument &document, core::Name &offender);

	// Writes a set as text.
	//
	// **One `pipeline` line then that pipeline's edits**, repeated, so the
	// single-document format is a strict substring of this one and a reader of
	// either can be understood from the other.
	//
	// @param set The pipelines.
	// @return The text, ending in a newline.
	std::string Write(const PipelineSet &set);

	// Reads a set back.
	//
	// **Edits before the first `pipeline` line are refused**, because a set is
	// not a document with extra parts - an edit belonging to no named pipeline
	// is a file somebody hand-edited into a shape this cannot represent.
	//
	// @param text     What `Write` produced.
	// @param set      Filled in. Cleared first.
	// @param error    Filled on refusal as it is for one document.
	// @return `Ok`, or why not.
	PipelineDocumentStatus Read(std::string_view text, PipelineSet &set, PipelineDocumentError &error);

	// The same, naming only the offending line.
	PipelineDocumentStatus Read(std::string_view text, PipelineSet &set, core::Name &offender);

	// Registers `PipelineSet` under a stable name.
	//
	// **Called before a world's pipelines are read or written**, and idempotent.
	// A resource is keyed by a component id, so one that is never registered
	// here would be minted by the first `SetResource` under the compiler's
	// spelling of the type - a world that saves, loads, and quietly has no
	// pipelines because the two spellings never met.
	//
	// Here rather than in `game` because a module names its own types. Naming
	// another module's is exactly the mistake `scene::RegisterSceneComponents`
	// exists to stop `physics` making.
	void RegisterPipelineComponents();

	// Where a document's nodes have been dragged to.
	//
	// **Replayed rather than stored**, because a document is the record and a
	// position is one more thing somebody did to it. The last `Move` for a name
	// wins, so undoing a drag is `PipelineDocument::Undo` with no special case.
	//
	// A node that has never been moved is absent rather than at the origin: a
	// caller that stacked every unplaced node on top of itself would be worse
	// than one that arranged them, and only the caller knows which it wants.
	//
	// @param document The edits.
	// @return Name to position, for every node a `Move` names - including names
	//         the document never declared, which is what makes a position
	//         survive deleting and re-adding a node under the same name.
	std::unordered_map<uint32_t, std::pair<float, float>> PositionsOf(const PipelineDocument &document);

	// The default physically based frame authored for the node editor.
	//
	// This is the engine's complete runnable graph document: a main graph of
	// composites over the built-in subgraphs. `FlatDocument` gives its nodes one
	// by one. G-buffer material
	// data and emissive are produced once,
	// ambient occlusion is derived from depth and normals, deferred lighting
	// consumes all three. Surface images, transparent geometry and spatial GUI
	// compose in HDR before authored lenses and tone mapping. Screen GUI follows.
	//
	// @return The PBR document. `Build`ing it produces a graph that compiles.
	PipelineDocument DefaultPbrDocument();

	// The default PBR graph with capture nodes for linear HDR, depth, normal,
	// material, authored mesh UVs, segmentation, and the half-size SSAO visibility estimate used by
	// DataCapture. SSAO is an estimator rather than ambient-occlusion ground truth.
	PipelineDocument DefaultPbrDataCaptureDocument();

	// The same default spatial chain for world-image producers and native views.
	// Capture consumers export before tone mapping; screen GUI follows the world.
	PipelineDocument DefaultWorldHdrDocument();

	// Imported whole-eye HDR, one tone map, then local screen interface and output.
	PipelineDocument DefaultEyeDocument();

	// Intermediate opaque body composition. Uses the accepted room's camera and
	// lighting, reads an OpaqueLighting image/depth pair, and captures the composed
	// pair at "export". Later world layers and presentation remain the caller's job.
	// Ordered layers use up to two paired eye-image imports, nearest first.
	// transparentLayerCount selects the present contiguous prefix. Optional lenses
	// compose after all copied layers and preserve the physical depth export.
	// retainedAmbient merges captured room/body geometry before SSAO and corrects
	// retained ambient radiance before composing the current body.
	// retainedDirectional also corrects retained direct lighting using the combined
	// source/body shadow map and enables the ambient geometry inputs it requires.
	PipelineDocument DefaultPortalBodyDocument(
		bool seamProjection = false,
		bool orderedLayers = false,
		bool spatialOverlay = false,
		bool shaderLenses = false,
		size_t transparentLayerCount = 2,
		bool retainedAmbient = false,
		bool retainedDirectional = false
	);

	// The deferred fallback for devices without compute or storage images.
	PipelineDocument DefaultPbrTierBDocument();

	// The direct-lighting fallback for devices without the deferred target set.
	PipelineDocument DefaultForwardTierCDocument();
}

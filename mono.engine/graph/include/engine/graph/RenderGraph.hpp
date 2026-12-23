#pragma once

// A frame as nodes and resources, compiled to an order and then run.
//
// **This replaced `graph::Pipeline`, which is deleted.** That type was a flat
// list of stage records checked for one property. This holds resources as well
// as nodes, partitions them into what runs once a frame and what runs once a
// view, and hands the result to something that owns a device. Everything
// `Pipeline` did is here, so keeping it would have been a second description of
// the same frame - see below.
//
// The fixed renderer description that preceded this type is gone. A world now
// owns one authored document, the graph compiles it, and the device backend
// accepts only node kinds it can execute. There is no parallel pass list to
// keep in step with the graph.
//
// ## Declaration order is the order, and the resources check it
//
// **A node names what it reads and writes and never names another node**, and
// the order it runs in is the order it was declared in. The reads and writes are
// a *check* on that order rather than a derivation of it.
//
// **Deriving it was tried first and a read-modify-write chain kills it.**
// A draw writes colour, `transparent` draws onto it, `overlay` onto that, and
// `interface` onto that. Every one both reads and writes the same resource, so
// a producer-to-consumer graph over the four is a cycle.
// The first version of this compiled the standard frame into exactly that and
// refused it. And the cycle is not a tangle to be undone: which of overlay and
// interface goes on top is *authored*, and no dependency analysis recovers it.
//
// The graph therefore preserves authored order instead of deriving a different
// order from dependencies. What the resources buy is that an author
// who puts a pass above the thing it samples is told which pass, at compile,
// rather than seeing a frame lit by whatever was in that memory.
//
// ## Per view, and it is the point of the version
//
// `Node::Scope` makes the sharing rule explicit. A shadow map is per light and
// shareable by every view of a world; a colour pass is per view and is not.
// `Compile` partitions on it, so four split-screen views of one world
// pay for **one** shadow pass and four colour passes - which is what "handle
// multiple worlds in parallel" resolves to once it stops being a slogan.
//
// ## No device, and that is what makes it testable
//
// This module is L9 `shared` and links no GPU. Execution calls back into a
// `NodeRunner` the caller supplies, so `render` implements one over SDL and a
// test implements one that records what it was asked to do. That is
// `bake::Graph`'s arrangement - it touches no filesystem for the same reason -
// and it is why the whole of this is exercised on a machine with no GPU.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::graph {

	// What a resource is, so an executor knows what to make.
	//
	// @since v0.11
	enum class ResourceKind : uint8_t {
		// A colour attachment.
		Colour,

		// A depth attachment.
		Depth,

		// A texture a pass samples rather than writes.
		Texture,

		// A texture a compute pass writes through an unordered access view.
		//
		// **Distinct from `Colour` because the hardware treats it so**, and
		// because a pass writing storage is `Compute` work while a pass writing
		// a colour attachment is `Raster` work - fault 10 in the taxonomy is
		// what conflating the two costs.
		Storage,

		// A structured buffer rather than an image: a light list, a draw list,
		// a reduction's output.
		Buffer,

		// A viewpoint: where something looks from, and through what lens.
		//
		// **Not a GPU resource either**, and a kind of its own for
		// `Entities`' reason - it is a value a node reads, not a thing a pass
		// draws into.
		//
		// **What it is for is that "the camera" was ambient.** Frustum culling,
		// the back-to-front sort and every projection matrix in the frame read
		// whichever camera the view happened to have, so a pipeline could not
		// say *cull against the light* or *order for this mirror*. The eye is
		// one viewpoint among several and the graph had no word for any of them.
		//
		// A node that takes one and is given none uses the view's own, which is
		// what makes this additive: a pipeline that wires no cameras behaves
		// exactly as it did before there were any.
		Camera,

		// A list of which instances a pass should draw.
		//
		// **Not an image and not a GPU resource at all**, which is why it is a
		// kind of its own rather than a `Buffer`. It is indices into the view's
		// draw list - pointers, in the sense that matters - and it lives on the
		// CPU until something uploads it.
		//
		// **What it is for is putting the culling in the graph.** Frustum
		// culling, tag filtering and back-to-front ordering are all
		// list-in-list-out, they all happen before any pass draws, and they were
		// all a fixed sequence inside `Renderer::Render` - so the one thing a
		// pipeline could never say was *which* geometry a pass draws. This is
		// the wire that says it.
		//
		// A pass that reads one draws what is in it. A pass that reads none
		// draws nothing, which is what makes an empty filter a black frame
		// rather than a full one.
		Entities,
	};

	// A stable, human-readable name for a resource kind.
	const char *Describe(ResourceKind kind);

	// What is in each pixel.
	//
	// **Separate from `ResourceKind` because the two are orthogonal**, and that
	// is the whole point of having both. A kind says whether a pass may
	// render into a thing or only sample it; a format says how many bits it gets
	// and how many channels. A wire is legal when the kinds allow it and *lossy*
	// when the formats disagree, and only the second is a warning rather than a
	// refusal.
	//
	// **Not every format the hardware has**, and deliberately: this is the set a
	// frame is actually described in, plus the block-compressed formats an
	// uploaded texture arrives in. A format nothing in the engine can produce
	// would be a name with no meaning.
	//
	// @since v0.11
	enum class ResourceFormat : uint8_t {
		// Eight bits a channel, which is what a display takes.
		//@{
		R8,
		RG8,
		RGBA8,
		//@}

		// The same, read and written through the sRGB transfer curve.
		RGBA8_SRGB,

		// Ten bits of colour and two of alpha. **The right format for normals**
		// and for a tone-mapped frame - fault 6 in the taxonomy is a frame that
		// used four times the bits for the first of those.
		RGB10A2,

		// Eleven, eleven and ten bits of float with no alpha. HDR colour at half
		// the cost of `RGBA16F`, when nothing needs the alpha.
		RG11B10F,

		// Half floats.
		//@{
		R16F,
		RG16F,
		RGBA16F,
		//@}

		// Full floats, for depth a pass has linearised and for reductions.
		//@{
		R32F,
		R32U,
		RG32F,
		RGBA32F,
		//@}

		// Depth. `D24S8` is the scene depth: a renderer allocates it in the best
		// depth format its device has, so declaring it asks for no 24-bit depth
		// and no stencil channel. `D32F` is exactly a 32-bit float depth.
		//@{
		D24S8,
		D32F,
		//@}

		// Block-compressed, which is how a texture arrives from the content
		// store. **Named here so an upload is describable**: one captured frame
		// binds eight of these to a single draw, and a pipeline that cannot say
		// what it sampled cannot say what it cost.
		//@{
		BC1_SRGB,
		BC3,
		BC5,
		BC7_SRGB,
		//@}

		// Sixteen bits a channel, zero to one.
		//@{
		R16,
		RG16,
		RGBA16,
		//@}

		// Signed normalised, minus one to one.
		//@{
		R8_SNORM,
		RG8_SNORM,
		RGBA8_SNORM,
		R16_SNORM,
		RG16_SNORM,
		RGBA16_SNORM,
		//@}

		// Unsigned integers, read through an integer sampler. `R32U` is above.
		//@{
		R8U,
		RG8U,
		RGBA8U,
		R16U,
		RG16U,
		RGBA16U,
		RG32U,
		RGBA32U,
		//@}

		// Signed integers.
		//@{
		R8I,
		RG8I,
		RGBA8I,
		R16I,
		RG16I,
		RGBA16I,
		R32I,
		RG32I,
		RGBA32I,
		//@}

		// Sixteen-bit depth: half the cost of `D32F`, for a map whose range is short.
		D16,
	};

	// The highest `ResourceFormat`, for a loop over all of them.
	inline constexpr ResourceFormat LAST_RESOURCE_FORMAT = ResourceFormat::D16;

	// A stable, human-readable name for a format.
	//
	// **The spelling a capture tool uses**, so a diagnostic here and a row in
	// somebody's RenderDoc window say the same word.
	//
	// @param format The format to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(ResourceFormat format);

	// Parses the stable spelling returned by Describe.
	//
	// @param text The complete format name.
	// @param out Filled on success and left alone on failure.
	// @return Whether text named a format.
	bool ParseResourceFormat(std::string_view text, ResourceFormat &out);

	// How many bits one pixel of a format takes.
	//
	// @param format The format.
	// @return The bits, counting every channel. Block-compressed formats report
	//         their amortised cost per pixel, which is what a memory budget
	//         wants and is why this is bits rather than bytes.
	uint32_t BitsPerPixel(ResourceFormat format);

	// How many channels a format carries.
	//
	// @param format The format.
	// @return One to four. Depth formats report one; their stencil is not a
	//         channel anything samples as colour.
	uint32_t ChannelCount(ResourceFormat format);

	// Whether a format has an alpha channel at all.
	//
	// **The question fault 3 turns on.** A blank alpha is
	// only wasteful if there is one; asking this before reporting it is what
	// stops the check firing on every `RG11B10F` in a frame.
	//
	// @param format The format.
	// @return Whether a fourth channel exists.
	bool HasAlpha(ResourceFormat format);

	// What a shader reads a format as. Changing a target between two of these
	// changes the sampler its readers must declare, so a precision setting never does.
	//
	// @since v0.27
	enum class NumericClass : uint8_t {
		// Float, unsigned normalised or signed normalised: all sampled as float.
		Float,
		// Unsigned integers.
		Unsigned,
		// Signed integers.
		Signed,
		// Depth attachments.
		Depth,
	};

	// What a shader reads a format as.
	NumericClass NumericClassOf(ResourceFormat format);

	// Whether a format holds depth rather than colour or data.
	bool IsDepth(ResourceFormat format);

	// Whether a format is block compressed, which nothing can render into.
	bool IsBlockCompressed(ResourceFormat format);

	// How graph work may reach a resource. Automatic preserves the usage
	// inferred from its kind and wires for older documents.
	enum class ResourceAccess : uint8_t {
		Automatic,
		Read,
		Write,
		ReadWrite,
	};

	// Returns the stable text token used to serialize this resource access mode.
	const char *Describe(ResourceAccess access);
	// Parses a serialized resource access token into its enum value.
	bool ParseResourceAccess(std::string_view text, ResourceAccess &out);

	// The transfer function used for colour channels. Data resources normally
	// keep Automatic or Linear; authored display images may state SRGB.
	enum class ResourceColourSpace : uint8_t {
		Automatic,
		Linear,
		SRGB,
	};

	// Returns the stable text token used to serialize this colour space.
	const char *Describe(ResourceColourSpace space);
	// Parses a serialized resource colour-space token into its enum value.
	bool ParseResourceColourSpace(std::string_view text, ResourceColourSpace &out);

	// How the alpha channel is interpreted when one exists.
	enum class ResourceAlphaSpace : uint8_t {
		Automatic,
		Opaque,
		Straight,
		Premultiplied,
	};

	// Returns the stable text token used to serialize this alpha representation.
	const char *Describe(ResourceAlphaSpace space);
	// Parses a serialized resource alpha-space token into its enum value.
	bool ParseResourceAlphaSpace(std::string_view text, ResourceAlphaSpace &out);

	// How long storage must survive. External and History resources cannot be
	// placed in the transient alias pool.
	enum class ResourceLifetime : uint8_t {
		Transient,
		External,
		History,
	};

	// Returns the stable text token used to serialize this resource lifetime.
	const char *Describe(ResourceLifetime lifetime);
	// Parses a serialized resource lifetime token into its enum value.
	bool ParseResourceLifetime(std::string_view text, ResourceLifetime &out);

	// How often a node runs.
	//
	// **Three, and it was a boolean.** `PerView` said per-view or not, which
	// conflated two different "not"s: a shadow map is rendered once for a
	// *world* however many views look into it, and an overlay is drawn once for
	// the *frame* however many worlds it composites. `ExecuteRenderStage`
	// already runs the shared block once per distinct world - the distinction
	// was live in the executor and absent from the vocabulary.
	//
	// **`Surface` is deliberately not here.** A fourth value for the per-surface
	// passes would be a word with no block to run in: the surface pass loops
	// inside a per-view one, and nothing schedules per surface. Shipping it
	// inert is the shape rule 6 exists to prevent; it arrives when there is
	// something for it to name.
	//
	// @since v0.11
	enum class NodeScope : uint8_t {
		// Once for the whole frame. The overlay, the editor's chrome, a present.
		Frame,

		// Once per distinct world, however many views look into it. A shadow
		// atlas: four split-screen views of one world pay for one.
		World,

		// Once per view. Everything that draws what a camera can see.
		View,
	};

	// A stable, human-readable name for a scope.
	//
	// **The spelling the document format uses**, so a diagnostic and a saved
	// pipeline never disagree about what something is called.
	//
	// @param scope The scope to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(NodeScope scope);

	// Whether a scope makes a node run once per view.
	//
	// **The predicate `Compile`'s partition turns on**, and the reason it is a
	// function rather than `scope == NodeScope::View` written out at each site:
	// that comparison is what the boolean already was, and spelling it by hand
	// is how a fourth scope would get silently misfiled the day it arrives.
	//
	// @param scope The scope.
	// @return Whether the per-view block is where it belongs.
	bool RunsPerView(NodeScope scope);

	// One thing a node reads or writes.
	//
	// @since v0.11
	struct ResourceDesc {
		// What it is called - `colour`, `depth`, `shadow`.
		//
		// **A name and not an index**, which is rule 4 and the same reason
		// `Attachment` carries one: a graph is the sort of thing a game file or
		// an editor will carry, and an index means a different resource the
		// moment the list is reordered.
		core::Name Name;

		// What kind of thing it is.
		ResourceKind Kind = ResourceKind::Colour;

		// What is in each pixel.
		ResourceFormat Format = ResourceFormat::RGBA8;

		// Its size, or zero to mean "whatever the view is".
		//
		// **Zero rather than a separate flag**, because a resource that follows
		// the view is the ordinary case and a flag would be a second field to
		// keep in step with the numbers beside it.
		//@{
		uint32_t Width = 0;
		uint32_t Height = 0;
		//@}

		// Whether this resource exists outside the graph.
		//
		// **The swapchain, and a history buffer.** RDG calls these *external*
		// and everything else *transient*, and the distinction is load-bearing
		// in three places: an external resource may not be aliased with another,
		// it may be read before any pass in this graph wrote it, and a pass
		// writing one is producing the frame rather than producing something for
		// a later pass.
		//
		// **Added because `PipelineDiagnostics` reported the standard frame.**
		// It said `opaque` was disconnected - nothing in the graph reads the
		// colour it writes - and it was right: the renderer presents that target
		// itself, and the graph had no way to say so. The alternative was to
		// exempt the finding, which would have been the checker lying to protect
		// a model that was wrong.
		bool External = false;

		// How much smaller than the view, when the size is not absolute.
		//
		// **One means full, two means half on each axis, four means a quarter.**
		// A fraction rather than a second pair of numbers, because that is what
		// a downsample chain actually is - one captured frame reaches six
		// resolutions through seven halvings, and every one of them is a divisor
		// rather than an authored size.
		//
		// Ignored when `Width` and `Height` are set. Zero is read as one, so a
		// resource written before this field existed still means "the view".
		uint32_t Divisor = 1;

		// The part of the view's size this is held at, before `Divisor`.
		//
		// **Settled when a pipeline is compiled and never authored.** Under one for
		// the images a scene is drawn into ahead of an `upscale` node, which is what
		// names the scale. Ignored when `Width` and `Height` are set.
		float ViewScale = 1.0f;

		// Explicit usage and allocation shape. Defaults preserve the one-layer,
		// one-sample resources written before the compositor contract grew these
		// fields.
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

		// Owner and generation make retained history unambiguous across worlds
		// and restores. An invalid owner means the graph's current scope.
		ResourceLifetime Lifetime = ResourceLifetime::Transient;
		// Stable identifier for owner.
		core::Name Owner{};
		// Generation used to invalidate stale history.
		uint32_t HistoryGeneration = 0;

		// The size this resolves to for a view of a given size.
		//
		// **Here rather than in the renderer**, because it is the answer an
		// editor has to print on a wire and the answer an allocator has to
		// honour, and two derivations of it would eventually disagree.
		//
		// @param viewWidth  The view's width in pixels.
		// @param viewHeight Its height.
		// @param outWidth   Filled in. Never zero - a divisor that would round
		//                   to nothing clamps to one, because a zero-sized
		//                   target is not something a driver accepts.
		// @param outHeight  Filled in.
		void Resolve(uint32_t viewWidth, uint32_t viewHeight, uint32_t &outWidth, uint32_t &outHeight) const;

		// Logical payload bytes for the complete declared shape.
		uint64_t Bytes(uint32_t viewWidth, uint32_t viewHeight) const;
	};

	// The smallest part of a view's side a scene may be drawn at.
	inline constexpr double MINIMUM_VIEW_SCALE = 0.25;

	// A view's extent at a scale: rounded, never zero, and `extent` itself at one.
	// The renderer sizes the scene with this and `ResourceDesc::Resolve` its images,
	// so both agree to the pixel.
	uint32_t ScaledExtent(uint32_t extent, float scale);

	// A handle to a resource in one graph.
	//
	// @since v0.11
	struct ResourceId {
		// The value meaning "no resource". Zero is never issued.
		static constexpr uint32_t NONE = 0;

		// The handle itself.
		uint32_t Value = NONE;

		// Whether this names a resource.
		//
		// @return `false` for a default handle.
		constexpr bool IsValid() const {
			return Value != NONE;
		}

		// @param other The handle to compare.
		// @return `true` when both name the same resource.
		constexpr bool operator==(const ResourceId &other) const = default;
	};

	// A handle to a node in one graph.
	//
	// @since v0.11
	struct NodeId {
		// The value meaning "no node". Zero is never issued.
		static constexpr uint32_t NONE = 0;

		// The handle itself.
		uint32_t Value = NONE;

		// Whether this names a node.
		//
		// @return `false` for a default handle, which is what `AddNode` returns
		//         when it refuses.
		constexpr bool IsValid() const {
			return Value != NONE;
		}

		// @param other The handle to compare.
		// @return `true` when both name the same node.
		constexpr bool operator==(const NodeId &other) const = default;
	};

	// One thing a node was configured with.
	//
	// @since v0.11
	struct NodeParameter {
		// What the setting is called, interned.
		core::Name Key{};

		// Its value as text. **Text and not a variant**, because a parameter
		// crosses a saved graph document and a type tag there would be a second
		// thing to keep in step with the node that reads it.
		std::string Value{};
	};

	// One pass of a frame.
	//
	// @since v0.11
	struct Node {
		// What this node is called, for a profiler and for a diagnostic.
		core::Name Name{};

		// What it does, which is what an executor switches on.
		//
		// **Apart from `Name` on purpose.** Two shadow passes for two lights are
		// one kind and two names, and an executor that switched on the name
		// would need one case per instance of a pass rather than one per sort of
		// pass.
		core::Name Kind{};

		// What it must be able to read.
		std::vector<ResourceId> Reads{};

		// Catalogue port names parallel to Reads when a document supplied them.
		std::vector<core::Name> ReadPorts{};

		// What it writes.
		std::vector<ResourceId> Writes{};

		// Catalogue port names parallel to Writes when a document supplied them.
		std::vector<core::Name> WritePorts{};

		// How often the work runs.
		//
		// **The field that decides how many views cost**, and the reason this
		// type exists rather than a longer function. See `NodeScope`: it was a
		// boolean, and the boolean could not tell "once for the frame" apart
		// from "once for the world".
		NodeScope Scope = NodeScope::View;

		// Whether it runs at all.
		//
		// **Distinct from being dead, and an editor must keep them distinct.**
		// A node nobody demanded is dead; a node somebody switched off is
		// disabled, and a black screen whose cause is one presented as the other
		// is unexplainable.
		bool Enabled = true;

		// What this particular node was configured with.
		//
		// **The difference between a kind and a node.** Two `filter-tag` nodes
		// are the same kind and filter different tags; two `raster` nodes are
		// the same kind and run different shaders. Without this a pipeline can
		// only say *which* passes run and never *how* - which is why
		// `cull-distance` had no radius and every pass ran the shader its kind
		// was compiled with.
		//
		// **Strings, and deliberately.** A parameter is authored text that has
		// to survive a save file, a diff and somebody typing it; parsing it into
		// a number here would put the parse in the wrong place and give two
		// answers for what an unset one means. Whoever reads a parameter decides
		// what its absence means, which is how `filter-tag` reads no mask as
		// *keep everything*.
		//
		// Small and linear, for `EntityFlow`'s reason: a node has a handful of
		// these and a map costs more in the lookup than the scan.
		std::vector<NodeParameter> Parameters{};

		// What a parameter was set to.
		//
		// @param key Which one.
		// @return The text, or null when it was never set. **Null rather than
		//         empty**: "unset" and "set to nothing" are different answers
		//         and only the first should take a default.
		const std::string *Parameter(core::Name key) const;

		// A parameter read as a number.
		//
		// @param key      Which one.
		// @param fallback What to use when it is unset or unreadable.
		// @return The value. **Unreadable falls back rather than refusing**,
		//         because a half-typed number in an editor is a state somebody
		//         is passing through rather than a pipeline to reject.
		float Number(core::Name key, float fallback) const;

		// A parameter read as an unsigned integer, decimal or `0x` hex.
		//
		// @param key      Which one.
		// @param fallback What to use when it is unset or unreadable.
		// @return The value.
		uint32_t Integer(core::Name key, uint32_t fallback) const;
	};

	// Why a graph is not runnable.
	//
	// @since v0.11
	enum class GraphStatus : uint8_t {
		// It is runnable.
		Ok,

		// Two nodes share a name, so a profiler cannot tell them apart.
		DuplicateNode,

		// A node neither reads nor writes, so it cannot affect the frame and
		// cannot be observed either.
		//
		// **Writing nothing is not enough to be this.** `viewer` and `capture`
		// are sinks: they consume a resource and produce a panel or a file,
		// which is outside the graph. Refusing them made two catalogue kinds
		// that could never be placed.
		WritesNothing,

		// A node names a resource this graph does not hold.
		UnknownResource,

		// A read or write contradicts the resource's explicit access contract.
		ReadAccessDenied,
		WriteAccessDenied,

		// A node reads something nothing earlier wrote.
		//
		// **Earlier is the whole of it.** Declaration order is the execution
		// order, so this covers a producer that was deleted, one that was never
		// added, and one that is simply below the node reading it - which are
		// three causes with one symptom and one fix.
		ReadsBeforeWrite,

		// A shared node sits between two per-view nodes.
		//
		// **The one arrangement a three-block frame cannot express.** Shared
		// work runs either before every view or after every one of them; a
		// shared node declared in the middle would mean "every view's pass A,
		// then this once, then every view's pass B", which is four blocks and
		// then six and then however many the author writes. Refused rather than
		// silently hoisted to one end, because either end changes what it reads.
		SharedBetweenViews,

		// A per-view node writes something a shared node also writes.
		//
		// **The one failure this partition can produce and nothing else can
		// catch.** A shared node runs once and a per-view node runs per view, so
		// both writing one resource means the last view wins and the shared
		// node's work is silently discarded - which looks like the shared pass
		// not running at all.
		SharedWriteConflict,

		// Frame setup cannot retain a result produced separately for each world.
		FrameReadsWorld,

		// Frame and world writes cannot share storage without an explicit copy.
		FrameWorldWriteConflict,
	};

	// A stable, human-readable name for a status.
	//
	// @param status The status to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(GraphStatus status);

	// A graph compiled to an order.
	//
	// Three ordered blocks keep setup, camera work and final composition apart.
	// Setup retains authored order across frame and world nodes; frame nodes
	// run only on the pipeline's first setup, world nodes on each world's setup.
	//
	// The frame is `Shared`, then `PerView` once for each view, then `Final`.
	//
	// **Why there is a third list and not two.** A real frame has shared work at
	// both ends. A shadow map is shared and must be written *before* any view
	// samples it; an overlay and an editor's chrome are the window's rather than
	// a view's and must be drawn *after* every view has finished with it. Two
	// lists can only put shared work at one end, and putting the overlay first
	// would draw it under the world.
	//
	// **Which end a shared node lands at is its declaration position**, not a
	// second flag. Declaration order is already the execution order, so a shared
	// node before the first per-view node runs before and one after the last
	// runs after - and nothing has to be kept in step with anything.
	//
	// @since v0.11
	struct CompiledGraph {
		// Setup in authored order: once per frame or world according to scope.
		std::vector<NodeId> Shared;

		// The nodes that run once per view, in order.
		std::vector<NodeId> PerView;

		// The nodes that run once, after every view.
		std::vector<NodeId> Final;
	};

	// What an executor is told about the node it is running.
	//
	// @since v0.11
	struct RunContext {
		// Which node.
		NodeId Node;

		// Its name and kind, so a runner needs no second lookup.
		//@{
		core::Name Name;
		core::Name Kind;
		//@}

		// Which view this is for, or `WHOLE_FRAME` for a shared node.
		size_t View = 0;

		// Which world this is for, as a position among the frame's distinct
		// worlds - not the caller's identifier.
		//
		// **The field that makes "shared" mean what it says.** A shadow map is
		// one per world per light, so a frame showing two worlds needs two of
		// them; a shared node therefore runs once per distinct world rather than
		// once per frame, and this is how a runner tells which it is being asked
		// for. `WHOLE_FRAME` on a node in `Final`, which belongs to the window
		// rather than to any world.
		size_t World = 0;

		// The value `View` takes for a node that is not per view.
		static constexpr size_t WHOLE_FRAME = static_cast<size_t>(-1);

		// What it reads and writes, as the graph holds them.
		//@{
		std::span<const ResourceId> Reads;
		std::span<const ResourceId> Writes;
		//@}
	};

	// What runs a node.
	//
	// **The seam that keeps a device out of L9.** `render` implements this over
	// SDL; a test implements one that records what it was asked to do, which is
	// how every case in `graph/tests/RenderGraph.cpp` runs on a machine with no
	// GPU.
	//
	// @since v0.11
	class NodeRunner {
	  public:
		virtual ~NodeRunner() = default;

		// Runs one node.
		//
		// @param context What to run and for which view.
		// @return `false` to abandon the frame. An executor stops rather than
		//         carrying on, because a pass that failed leaves its writes
		//         undefined and everything downstream reads them.
		virtual bool Run(const RunContext &context) = 0;
	};

	// A frame, as nodes over resources.
	//
	// @since v0.11
	class RenderGraph {
	  public:
		// The most nodes one graph may hold.
		//
		// A bound so an editor cannot make a graph that takes unbounded time to
		// compile. `bake::Graph` takes the same shape for the same reason; this
		// is smaller because a frame with a thousand passes is a mistake rather
		// than a large scene.
		static constexpr uint32_t MAXIMUM_NODES = 256;
		// Duplicate uses count separately, including on disabled nodes.
		static constexpr size_t MAXIMUM_RESOURCES = 512;
		// Limit for each Reads, Writes, ReadPorts and WritePorts list, counting duplicates.
		static constexpr size_t MAXIMUM_RESOURCE_USES = 512;
		// The longest side an image may have, declared or scaled from its view.
		static constexpr uint32_t MAXIMUM_IMAGE_EXTENT = 16384;

		// Declares a resource.
		//
		// @param desc What it is.
		// @return The handle, or an invalid one for an unnamed resource or a
		//         duplicate name, an image over MAXIMUM_IMAGE_EXTENT, exhausted
		//         capacity or allocation failure.
		ResourceId AddResource(const ResourceDesc &desc);

		// Adds a node.
		//
		// @param node The node. Copied or moved only after admission.
		// @return The handle, or an invalid one when the graph is full or the
		//         node is unnamed, a read/write/port list exceeds its cap, or allocation fails.
		NodeId AddNode(const Node &node);
		// Moves an admitted node under the same bounds and failure contract.
		NodeId AddNode(Node &&node);

		// Turns a node on or off.
		//
		// **An operation rather than a field somebody reaches into**, because
		// this is the first of `Editor`'s mutations and every one of them has to
		// be expressible as data for a graph to be saved or scripted.
		//
		// @param node The node.
		// @param enabled Whether it runs.
		// @return `false` for an unknown node.
		bool SetEnabled(NodeId node, bool enabled);

		// Changes what a resource's pixels are stored as.
		//
		// @param resource The resource.
		// @param format   Its new format.
		// @return `false` for an unknown resource.
		bool SetFormat(ResourceId resource, ResourceFormat format);

		// Changes the part of the view's size a resource is held at.
		//
		// @param resource The resource.
		// @param scale    See `ResourceDesc::ViewScale`.
		// @return `false` for an unknown resource.
		bool SetViewScale(ResourceId resource, float scale);

		// Checks everything that can be checked without running.
		//
		// @param offender Filled in with the node or resource that failed.
		// @return `Ok`, or why not.
		GraphStatus Validate(core::Name &offender) const;

		// Works out the order.
		//
		// **Disabled nodes are left out of the compile rather than skipped at
		// run time**, so the cost of switching a pass off is zero per frame
		// rather than a branch per node per view.
		//
		// @param out Filled in on success, left alone otherwise.
		// @param offender Filled in with what failed.
		// @return `Ok`, or why not. Validates first, so a caller need not.
		GraphStatus Compile(CompiledGraph &out, core::Name &offender) const;

		// A node, or null.
		//
		// @param node The handle.
		// @return The node, or null for an unknown handle.
		const Node *Find(NodeId node) const;

		// A resource, or null.
		// This name avoids the Win32 FindResource macro in unity builds.
		//
		// @param resource The handle.
		// @return The descriptor, or null for an unknown handle.
		const ResourceDesc *FindResourceDesc(ResourceId resource) const;

		// How many nodes the graph holds, enabled or not.
		size_t Count() const {
			return Nodes.size();
		}

		// How many resources it declares.
		size_t ResourceCount() const {
			return Resources.size();
		}

	  private:
		std::vector<Node> Nodes;

		std::vector<ResourceDesc> Resources;
	};

}

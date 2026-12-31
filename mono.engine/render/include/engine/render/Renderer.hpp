#pragma once

// Client renderer. GPU types remain private to the implementation.
//
// @tier L12 · client

#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Shader.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/assets/TextureSequence.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/graph/EngineGraph.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/imagegraph/Document.hpp>
#include <engine/render/FrameResult.hpp>
#include <engine/render/ImageGraphBinding.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/render/StartupProgress.hpp>
#include <engine/render/SurfaceView.hpp>
#include <engine/render/View.hpp>
#include <engine/render/capture/DataCapture.hpp>
#include <engine/render/capture/Readback.hpp>
#include <engine/render/capture/SceneCapture.hpp>
#include <engine/render/capture/VisibilityObservation.hpp>
#include <engine/render/interface/FrameOverlayHook.hpp>
#include <engine/render/interface/Overlay.hpp>
#include <engine/render/pipeline/Capabilities.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>
#include <engine/render/pipeline/PipelineAdmission.hpp>
#include <engine/render/presentation/PresentationDamage.hpp>
#include <engine/render/resources/Flipbook.hpp>
#include <engine/render/resources/ResourceImage.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/environment/CloudDensity.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/VectorField.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/script/ComputeBridgeFwd.hpp>

// `SurfaceView::Projection` is a matrix. glm has always arrived here through
// `core/types/CFrame.hpp` and `graph/Frustum.hpp`, but a header that names a
// type should say where it comes from rather than rely on a neighbour.
#include <glm/mat4x4.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

struct SDL_Window;

namespace engine::graph {
	class PipelineDocument;
	class PipelineSet;
}

namespace engine::imagegraph {
	struct Document;
	struct Diagnostic;
}

namespace engine::render {
	struct TextureBatchImage;
	class DataFactoryHookBind;
	struct PackedMeshData;
	struct MeshPatchOrder;
	struct MeshVertexPatch;
	enum class MeshCopyStatus : uint8_t;
	enum class TextureCopyStatus : uint8_t;
	class InterfacePass;
	class ShaderLibrary;
	enum class ShaderEdits : uint8_t;
	struct PortalImageBinding;
	struct PortalImageCapture;

	// Owns the client GPU device, window claim, pipelines, and per-frame upload resources.
	//
	// @client
	class Renderer {
	  public:
		// A bounded, device-free description of one installed render graph.
		struct RenderGraphSnapshot {
			// Stable name of the installed pipeline.
			core::Name Pipeline;
			// Revision of the installed graph description.
			uint64_t Revision = 0;
			// Authored graph copied for inspection.
			graph::RenderGraph Graph;
			// Validated graph used to schedule node execution.
			graph::CompiledGraph Compiled;
			// Dependency order selected for execution.
			graph::ExecutionSchedule Schedule;
			// Reuse plan for transient graph resources.
			graph::ResourceAliasPlan Aliases;
			// Runtime profile recorded for this pipeline.
			graph::PipelineProfile Profile;
		};
		// The installed identity used by render-owned one-shot work. Invalid and
		// missing view names resolve through the same fallback as Render.
		struct PipelineIdentity {
			// Resolved installed pipeline name.
			core::Name Name;
			// Revision of that pipeline when the work was admitted.
			uint64_t Revision = 0;
		};
		// Creates an uninitialised renderer with no GPU resources.
		Renderer();

		// Shuts down the renderer and releases all GPU resources.
		~Renderer();

		// Renderers cannot share ownership of a device or claimed window.
		Renderer(const Renderer &) = delete;

		// Renderers cannot share ownership of a device or claimed window.
		Renderer &operator=(const Renderer &) = delete;

		// Creates the device and claims the window. Returns false and logs the
		// reason; the caller decides whether that is fatal, because a headless
		// test run legitimately has no GPU.
		//
		// The renderer does not own `window`; it must remain alive until Shutdown
		// or destruction releases the GPU claim.
		//
		// **A null window is headless, and is not an error.** There is then no
		// swapchain, nothing is presented, and the overlay and interface passes
		// do not run - but the world is still drawn, into the `SceneTarget` a
		// caller passes to `Render`. That is what makes a build server, a golden
		// image comparison and a scripted editor possible without a display,
		// and a headless `Render` with no scene target draws nothing rather than
		// pretending to.
		//
		// **How many frames the CPU may queue ahead of the GPU is a policy, and
		// the caller owns it.** One means `SDL_SubmitGPUCommandBuffer` blocks
		// until the GPU has finished the previous frame - the CPU and the GPU
		// take turns, the picture is as close to the input as this engine can
		// make it, and a GPU-bound scene loses the rate the overlap was buying.
		// Two or three let the CPU run ahead and cost a frame or two of latency
		// for it.
		//
		// **The default is one because this is an editor's renderer**, and the
		// argument is in `Initialise` beside the call. A caller measuring
		// throughput, or presenting something nobody is dragging, should say so
		// rather than have this decided for it.
		//
		// @param window SDL window to claim, or null for headless.
		// @param framesInFlight How many frames the CPU may queue ahead.
		//        Clamped to 1..3; ignored when headless, which has no swapchain
		//        to be ahead of.
		// @param retainSourceTextures Keep bounded decoded base pixels for factory export.
		// @param textureBudgetBytes Content texture capacity. Zero keeps the normal
		//        `TextureTable::MAXIMUM_BYTES` safety limit.
		// @param progress Optional owner-thread progress pump; false cancels startup.
		//        Must not call renderer methods while compilation is running.
		// @return True when the device, pipelines and geometry are ready.
		bool Initialise(
			SDL_Window *window,
			uint32_t framesInFlight = 1,
			bool retainSourceTextures = false,
			size_t textureBudgetBytes = 0,
			const StartupProgressCallback &progress = {}
		);

		// An owned copy of the last successfully submitted visibility snapshot.
		// A submission is not a claim that pixels survived depth or blending.
		VisibilitySnapshot Visibility() const;
		// Effective pass gates for the last scene recording in this viewport.
		PassActivity ViewPassActivity(size_t slot = 0) const;

		// Whether this renderer has a window to present to.
		//
		// @return `true` when `Initialise` was given none.
		bool IsHeadless() const;

		// Waits for GPU work, releases the window claim and resources, and becomes uninitialised.
		//
		// Calling this on an uninitialised renderer has no effect.
		void Shutdown();

		// Releases GPU residency owned by one world while keeping shared content
		// such as meshes and images available to the remaining worlds.
		//
		// @param world The process-local world identity.
		// @param name The stable world name used by the presentation cache.
		void ForgetWorld(uint64_t world, core::Name name);

		// Registers a mesh under the name a `DrawInstance` will ask for.
		//
		// **The one door content comes in through**, and it is on the renderer
		// rather than on the table so that `MeshTable` stays an implementation
		// detail behind the pimpl like everything else here. A caller holding a
		// `delivery::Asset` reads it into an `assets::MeshData` and hands it
		// over; nothing about the device reaches them.
		//
		// Registering a name twice for one owner replaces it. The old geometry
		// becomes reusable after the table's deferred-frame window.
		// Asset APIs use an optional content owner. Empty owner selects the shared
		// namespace; scoped lookups never search another owner. Built-in asset
		// lookups always select shared residency, matching their draw bindings.
		//
		// @param name The name to publish it under.
		// @param mesh The geometry. An invalid one is refused.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for an invalid mesh, a full table or a failed upload.
		bool AddMesh(const core::Name &name, const assets::MeshData &mesh, core::Name owner = {});
		// Monotonically changes when one exact resident mesh is replaced. Zero
		// means the requested owner has no mesh under this name.
		uint64_t MeshRevision(const core::Name &name, core::Name owner = {}) const;
		// Retires one mesh in `owner` without releasing that owner's unrelated resources.
		// Its storage follows MeshTable's deferred-frame reuse rule.
		bool DropMesh(const core::Name &name, core::Name owner = {});
		// Rewrites part of one resident mesh's vertices in place, see
		// `MeshTable::Patch`. Sent with the next frame's residency upload.
		bool PatchMesh(const core::Name &name, const MeshVertexPatch &patch, core::Name owner = {});
		// The same for many meshes of one owner at once, see `MeshTable::PatchAll`.
		// @since v0.28
		size_t PatchMeshes(std::span<MeshPatchOrder> orders, core::Name owner = {});
		// Uploads validated, prepacked mesh streams under one content owner.
		bool AddPackedMesh(const core::Name &name, const PackedMeshData &mesh, core::Name owner = {});
		// Copies a bounded resident mesh for a host-owned export. This never reads
		// back the GPU or substitutes the fallback mesh for a missing name.
		MeshCopyStatus CopyMesh(
			const core::Name &name,
			assets::MeshData &out,
			size_t vertexLimit,
			size_t indexLimit,
			core::Name owner = {}
		) const;
		// Copies a bounded decoded base level for exact owner-scoped export.
		// This does not read back GPU pixels or substitute another owner's image.
		TextureCopyStatus CopyTexture(
			const core::Name &name, assets::TextureData &out, size_t byteLimit, core::Name owner = {}
		) const;

		// Retires meshes, textures, material/lens/postprocess variants and pending texture
		// arrivals for one owner. Empty owner preserves shared resources.
		void DropContentOwner(core::Name owner);

		// A registered mesh's own half-extent, in mesh space.
		//
		// **So an editor can make `Size` mean the mesh's proportions.** Since
		// `Size` is a box the mesh is stretched into, a part whose box has the
		// wrong shape distorts whatever is put in it - and the only thing that
		// knows the right shape is the geometry. `render::MeshEntry::Extent`
		// carries the whole argument.
		//
		// @param name The mesh.
		// @param out  Set only when the mesh is registered.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for a name this table does not hold, so a caller can
		//         tell "not loaded yet" from "flat on one axis".
		bool MeshExtentOf(const core::Name &name, core::Vector3 &out, core::Name owner = {}) const;

		// Registers a texture under the name a `SurfaceAppearance` or a submesh
		// will ask for.
		//
		// @param name  The name to publish it under.
		// @param image The pixels. An invalid one is refused.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for an invalid image, a full table or a failed
		//         upload.
		bool AddTexture(const core::Name &name, const assets::TextureData &image, core::Name owner = {});

		// Replaces the pixels of a texture that changes many times a second,
		// keeping its handle while the size and format hold. See
		// `TextureTable::Refill`.
		//
		// @param shape  Width, height and format, with empty `Pixels`.
		// @param pixels The picture, laid out as `TextureData::Pixels`.
		// @return As `AddTexture`.
		// @since v0.27
		bool RefillTexture(
			const core::Name &name,
			const assets::TextureData &shape,
			std::span<const std::byte> pixels,
			core::Name owner = {}
		);

		// Says that content is on its way under this name, and that it is not.
		//
		// **The fact the renderer cannot learn for itself.** It knows what it
		// holds; what is in flight belongs to the content pump, which is a layer
		// above. Between these two calls a drawable naming that texture draws as
		// the default material rather than as the purple marker - so a scene
		// load looks like untextured parts becoming textured, instead of a
		// purple shimmer indistinguishable from forty misspellings.
		//
		// **`StopExpecting` goes on the request *finishing*, not on it
		// succeeding.** A host that unmarks only on arrival leaves a misspelled
		// name expected for ever, which is exactly the case the marker exists
		// for. An arrival needs no call at all: `AddTexture` clears it.
		//
		// @param name What was asked for.
		// @param owner The exact content namespace, or empty for shared content.
		// @since v0.13
		//@{
		void ExpectTexture(const core::Name &name, core::Name owner = {});
		void StopExpectingTexture(const core::Name &name, core::Name owner = {});
		//@}

		// Whether content is on its way under this name.
		//
		// @param name The name.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `true` between the two calls above.
		// @since v0.13
		bool ExpectingTexture(const core::Name &name, core::Name owner = {}) const;

		// How long animation has been running, for anything played on a clock.
		//
		// **The caller's clock, because this module holds none** - the rule the
		// whole engine keeps. A client passes its own accumulated seconds and so
		// does the studio; a paused editor simply stops advancing it, which is
		// what makes a paused world's GIFs hold their frame with no second
		// mechanism for it.
		//
		// @param seconds Seconds since the session began.
		// @since v0.10
		void SetAnimationTime(double seconds);

		// Packs a long sequence into one timed atlas. Frames shrink, aspect kept, when
		// the atlas would pass `core::MAXIMUM_GAME_IMAGE_SIDE`.
		bool AddTextureSequence(core::Name name, assets::TextureSequenceData sequence, core::Name owner);

		// Compiles and installs a named render graph for a view to select.
		//
		// The device path executes the node kinds its backend implements. The
		// engine's PBR path is a default graph, not a required set of stages. A
		// graph that asks for another node the backend does not submit is refused
		// instead of producing a partial frame.
		// The previous graph of the same name remains installed after a refusal.
		//
		// @param name     The process-local key a view will select.
		// @param pipeline Copied and compiled before installation.
		// @return Whether the complete graph can run on this backend.
		bool SetPipeline(core::Name name, const graph::RenderGraph &pipeline);

		// Compiles and installs a graph while retaining the precise refusal reason.
		// The bool overload above remains for callers that only need acceptance.
		PipelineAdmissionResult SetPipelineWithResult(core::Name name, const graph::RenderGraph &pipeline);

		// Builds and installs an authored document with the same diagnostics as
		// direct graph admission. A subgraph is refused: it is not a frame.
		//
		// @param library The set the document belongs to, where its composites look
		//                before the built-in library. Null for the library alone.
		PipelineAdmissionResult SetPipelineDocument(
			core::Name name,
			const graph::PipelineDocument &document,
			const graph::PipelineSet *library = nullptr
		);

		// Checks an authored document against this renderer without installing it.
		PipelineAdmissionResult ValidatePipelineDocument(
			const graph::PipelineDocument &document, const graph::PipelineSet *library = nullptr
		) const;

		// Installs, or replaces, the native implementation of a custom node kind.
		//
		// RegisterNodeKind must have declared the kind first. Built-in handlers
		// cannot be replaced through this extension door. The handler survives
		// Shutdown and is available again after Initialise invokes its lifecycle.
		//
		// @param kind The catalogue kind to implement.
		// @param handler Work performed when the graph reaches the node.
		// @param lifecycle Optional device resource ownership hooks.
		// @return False for an undeclared or built-in kind, an empty handler, or a
		//         failed reinstall against the current device.
		bool InstallNodeHandler(core::Name kind, NodeHandler handler, NodeHandlerLifecycle lifecycle = {});

		// Removes one named graph. A view naming it uses the engine default graph.
		bool RemovePipeline(core::Name name);

		// Every installed graph key, sorted by text.
		std::vector<core::Name> Pipelines() const;

		// What an installed graph allows mirrors, portals, doorways and render
		// cameras (`graph::RecursionOf`). A name nothing is installed under answers
		// for the engine default graph, which is what a view naming it draws with.
		//
		// @param name The graph's key, as in `View::Pipeline`.
		graph::FrameRecursion RecursionOf(core::Name name) const;

		// The installed graph that the inner views of `name` draw with, or invalid
		// when it names none or the one it names is not installed.
		core::Name InnerPipeline(core::Name name, graph::RecursionSource source) const;

		// Copies an installed graph, its compiled schedule, and its device-free
		// dimensioned profile for a read-only host diagnostic.
		std::optional<RenderGraphSnapshot>
		DescribePipeline(core::Name name, uint32_t viewWidth, uint32_t viewHeight) const;

		// Resolves a requested graph name through the same fallback as Render.
		std::optional<PipelineIdentity> ResolvePipelineIdentity(core::Name requested) const;

		// Removes every named graph.
		void ResetPipelines();

		// Starts or stops a nonblocking preview download of one graph resource.
		// Four-byte colour resources also receive a histogram. Every allocated PBR
		// image is available through `ResourceTexture` without a readback stall.
		//
		// @param resource Which authored resource, or invalid to stop.
		// @param slot     Which renderer target owns the image, or `ANY_VIEWPORT`.
		void Inspect(core::Name resource, size_t slot = ANY_VIEWPORT);

		// Which resource is currently being previewed.
		//
		// @return The authored resource `Inspect` was last given, or an empty
		//         `Name` when nothing is being downloaded.
		core::Name Inspecting() const;

		// One completed preview download.
		struct ReadbackImage {
			// The authored resource and renderer target this image came from.
			//@{
			core::Name Source;
			size_t Slot = ANY_VIEWPORT;
			//@}
			// The image's size in pixels.
			//@{
			uint32_t Width = 0;
			uint32_t Height = 0;
			//@}

			// The pixels themselves, borrowed from the renderer's staging
			// memory. **Valid until the next `Render`**, which is why this is a
			// span rather than a vector: a copy per frame for a panel that
			// usually is not open would be the whole cost of the feature.
			std::span<const uint32_t> Pixels;

			// The four channels' distributions, filled for four-byte colour
			// resources and left empty for anything else.
			ImageHistogram Histogram;

			// How many frames old this image is. A preview is deliberately
			// allowed to lag rather than stall the GPU, so a panel showing one
			// says how far behind it is.
			uint64_t Age = 0;

			// Whether this holds an image at all.
			//
			// @return `true` when the size is non-zero and pixels are present.
			bool IsValid() const {
				return Width > 0 && Height > 0 && !Pixels.empty();
			}
		};

		// Returns the last completed preview without waiting for the GPU.
		ReadbackImage Readback() const;

		// Render-owned hook state. Script and world adapters use it through their
		// implementation files; no hook type crosses those public boundaries.
		DataFactoryHookBind &Hooks();

		// Whether this backend can produce GPU timestamps.
		bool Timed() const;

		// Selects per-node instrumentation for subsequent frames.
		//
		// Must be changed between frames on the owning thread.
		void SetProfiling(ProfilingTier tier);

		// The current runtime profiling tier.
		ProfilingTier Profiling() const;

		// Timestamp mark writes omitted from the latest frame because its query
		// budget filled. A non-zero value means GPU timing rows are partial.
		size_t DroppedProfileMarks() const;

		// The immutable feature snapshot probed during Initialise.
		//
		// Before initialisation every feature is unavailable.
		const DeviceCaps &Capabilities() const;

		// How many levels of mirror-in-mirror a view captures.
		//
		// A pane's picture shows the other panes in it, each captured from the
		// camera `scene::ReflectCamera` places for that chain of reflections, so
		// depth multiplies rather than adds: the captures go as
		// `panes × (panes - 1) ^ (levels - 1)` before `graph::VisiblePane` takes
		// them back down. One level is a mirror with flat panes inside it.
		//
		// **Zero is `scene::AUTOMATIC_SURFACE_BOUNCES` and is the default**: the
		// renderer's own capture depth, which a `View::SurfaceBudget` replaces.
		//
		// **A stated number is floored at one and clamped at
		// `MAX_SURFACE_DEPTH`**, and there are two of them: a world's
		// `workspace.SurfaceBounces`, which is the one a scene author should
		// reach for, and `--surface-bounces` on the client and the studio, which
		// is a session overriding the world. Both arrive here.
		//
		// @param bounces How many levels to capture, or zero for the default.
		// @since v0.15
		void SetSurfaceBounces(uint32_t bounces);

		// How many mirrors a view captures from its own eye.
		//
		// **A budget, and the mirrors covering the most screen keep it.** Each is
		// a whole render of the world into a texture, so the count is the second
		// thing after the depth that decides what a hall of mirrors costs:
		// `SetSurfaceBounces` is how *deep* and this is how *many*. A mirror past
		// it keeps the picture it last had, or its own tint before a first one. A
		// mirror inside another's picture is counted by the depth and not here.
		//
		// **Ranked by screen size rather than taken in list order**, so which
		// mirrors work depends on where the player is standing and not on what
		// order the level was built in. See `SurfaceCaptureRequest::RootLimit`.
		//
		// **Clamped to `scene::MAX_SURFACES`**, which is how far the slot arrays
		// reach. **Zero draws no mirror pictures at all**, which is a legitimate
		// low-detail setting.
		//
		// The world states it as `workspace.MaxSurfaces` and
		// `scene::SurfaceLimitOf` reads it; a host passes that through here, the
		// same path `SurfaceBounces` takes.
		//
		// @param panes How many mirrors to capture per view.
		// @since v0.17
		void SetSurfaceLimit(uint32_t panes);

		// What it is set to, which is `scene::DEFAULT_SURFACE_LIMIT` before a
		// host says otherwise.
		//
		// **Not how many drew last frame** - that is per viewport and a function
		// of what was on screen. This is the setting, for `SurfaceBounces`'
		// reason.
		//
		// @since v0.17
		uint32_t SurfaceLimit() const;

		// Draws every opaque and blended instance as lines rather than filled
		// triangles.
		//
		// **A developer's view of the geometry rather than a game feature.**
		// Reflections, portals and shadows are unaffected on purpose - a
		// shadow map is depth-only and has no fill mode to speak of, and a
		// mirror showing the wireframe of the room it reflects is still the
		// room's wireframe, which is the point rather than a gap.
		//
		// **A part wearing its own `ShaderScript` keeps it.** This overrides
		// the engine's own shading, not an author's; see `Renderer.cpp`'s
		// `BindPipeline` for where that line is drawn.
		//
		// **Silently unavailable on a device with no `fillModeNonSolid`
		// feature**, rather than a call that could fail. The two pipelines
		// this needs are built once, at `Initialise`, and either both exist
		// or the toggle does nothing - every ordinary frame renders exactly
		// as it would have regardless.
		//
		// @param enabled Whether to draw wireframe from here on.
		// @since v0.18
		void SetWireframe(bool enabled);

		// Whether wireframe was asked for.
		//
		// **Not whether the device can actually do it** - a caller wanting to
		// know that reads `Statistics()` and finds every triangle count at
		// its ordinary value on a frame this asked for wireframe and did not
		// get it. This is the setting, for `SurfaceBounces`' own reason.
		//
		// @return The last value passed to `SetWireframe`, or `false` before
		//         the renderer has a device.
		// @since v0.18
		bool Wireframe() const;

		// Draws every instance with the default white texture rather than its
		// own, from here on.
		//
		// **For looking at shapes rather than at surfaces**, which is the
		// collider view's whole problem: a wireframe drawn over a textured
		// scene is a wireframe over a photograph, and the shape somebody opened
		// the view to check is the thing they cannot pick out of it. With the
		// images gone, what is left is the lighting on the geometry - enough to
		// read form, quiet enough that an overlay sits on top of it.
		//
		// **A binding and not a pipeline**, which is the difference from
		// `SetWireframe`: a fill mode is baked into a pipeline and had to
		// become a second family, and a texture is chosen per draw. So this
		// costs one branch in `DrawSlots` and works on every device.
		//
		// The data maps go with the colour map. A normal map on a flat white
		// surface is the one that still reads, and reading it is what makes a
		// shape hard to see.
		//
		// @param enabled Whether to ignore instance textures from here on.
		// @since v0.19
		void SetUntextured(bool enabled);

		// Shows where impostors are, or what every mesh would look like as one,
		// from here on. Both are off until asked for.
		//
		// @param tinted     Whether what is drawn as an impostor is coloured.
		// @param everywhere Whether every mesh that has one is drawn as it at any
		//                   distance. A mesh an author keeps from having one stays.
		void SetImpostorView(bool tinted, bool everywhere);

		// Default mesh LOD distance floors and offscreen cluster culling for
		// every view this renderer draws, including surface, portal and
		// viewport-frame captures.
		//
		// A part's own `scene::LODSettings` still wins over these distances.
		// Distances that are not positive and strictly increasing leave the
		// projected-area choice alone. A change advances `ResourceRevision`, so
		// retained presentations redraw once with the new values; an unchanged
		// call costs nothing.
		//
		// @param minimumDistances World distances that force levels one, two and three.
		// @param cullOffscreen    Whether offscreen LOD clusters are dropped before drawing.
		// @since v0.26
		void SetMeshLodDefaults(std::array<float, 3> minimumDistances, bool cullOffscreen);

		// What it is set to: zero for automatic, and zero before the renderer has
		// a device.
		//
		// **Not what the last frame resolved**, which is per viewport and lives
		// in the bank that drew it. This is the setting.
		//
		// @since v0.15
		uint32_t SurfaceBounces() const;

		// Sets every built-in lighting term for the world drawn next.
		//
		// The value is copied. A renderer holds no pointer into a world, and a
		// caller presenting several worlds sets each one's value immediately
		// before its frame.
		//
		// @param lighting The resolved `Lighting` service.
		// @since v0.16
		void SetLighting(const scene::WorldLighting &lighting);

		// The complete lighting state currently used for a view.
		scene::WorldLighting CurrentLighting() const;

		// Which way the world's one directional light shines, and what reaches
		// what it does not.
		//
		// **A knob rather than an argument to `Render`**: it is a property of the world being drawn rather
		// than of one frame, and threading it through would put it in a signature every host calls to repeat
		// the same two values every frame.
		//
		// A renderer that is never told draws with `scene::SUN_DIRECTION` and
		// `scene::SUN_AMBIENT`, which are the numbers this engine has always
		// drawn with - so a host that does not care is not made to care.
		//
		// **The direction is what the shadow map is fitted along as well as what
		// the shader shades with**, so setting it moves both together. That is
		// the whole reason it is one call.
		//
		// @param direction Where it shines towards. Normalised here; a zero
		//                  vector is ignored rather than obeyed.
		// @param ambient   What reaches a surface the sun does not.
		// @param direct    The colour of the directional contribution.
		// @since v0.15
		void SetSun(
			const core::Vector3 &direction,
			const core::Color3 &ambient,
			const core::Color3 &direct = core::Color3{1.0f, 1.0f, 1.0f}
		);

		// The backend handle for a registered texture, for an interface pass to
		// sample.
		//
		// **A `void *` for `SceneTexture`'s reason, written there in full**: the
		// header must not name an `SDL_GPUTexture`, because that would put the
		// backend's type in the interface every consumer of this header
		// compiles against. A caller that draws it already knows which backend
		// it is talking to - `ImGui::Image` takes the same opaque handle.
		//
		// **For an editor's thumbnail and not for the draw path.** The renderer
		// resolves its own textures by name inside the frame; this exists so a
		// panel can put a picture of one in a list, which is a thing only a tool
		// does.
		//
		// @param name The name it was registered under.
		// @param owner The exact content namespace, or empty for shared content.
		// @return The handle, or nullptr for a name this renderer has not been
		//         given.
		// @since v0.10
		void *TextureHandle(const core::Name &name, core::Name owner = {}) const;

		// Moves whenever a texture is added, replaced or dropped.
		//
		// For a caller that keeps an answer derived from `TextureHandle` and wants
		// to know when to ask again.
		//
		// @return The revision, which is never zero.
		// @since v0.27
		uint64_t TextureRevision() const;

		// Whether TextureHandle's RGB is decoded from sRGB during hardware sampling.
		// Missing textures return false, with the same exact owner lookup as the handle.
		bool TextureSamplesSRGB(const core::Name &name, core::Name owner = {}) const;

		// All handles for which `TextureSamplesSRGB` holds, for a painter that has a handle
		// and no name. Ask each frame: a texture that streams changes its handle.
		//
		// @param out  Filled anew, or left alone when nothing changed since `seen`.
		// @param seen What the last call answered for this `out`, or zero.
		// @return What to pass as `seen` next time.
		// @since v0.28
		uint64_t SRGBTextures(std::vector<const void *> &out, uint64_t seen = 0) const;

		// Where a texture's current animation cell sits.
		//
		// **For an interface painter, which has a name and no table.** The
		// geometry node reads the same thing from the table directly; this is the
		// same answer for the two callers outside this module.
		//
		// @param name    The texture.
		// @param seconds How long animation has been running.
		// @param owner   The exact content namespace, or empty for shared content.
		// @return The transform, or the identity for a still or an absent name.
		// @since v0.10
		FlipbookCell TextureCell(const core::Name &name, double seconds, core::Name owner = {}) const;

		// A signature of the current cells of all registered animated textures.
		//
		// This lets a presentation scheduler distinguish a still visual state from
		// one whose pixels changed only because a resident flipbook advanced.
		// Static textures contribute nothing. Device bodies on the move change it
		// too, as no other input says they moved.
		//
		// @since v0.19
		uint64_t TextureAnimationSignature(double seconds) const;

		// `TextureAnimationSignature` without the sheets nothing has drawn, for a
		// host deciding whether to present again. A sheet joins when it is first
		// drawn, so this depends on what was drawn before: not for a revision that
		// has to come out the same for the same content.
		//
		// @param seconds How long animation has been running.
		// @return The signature, or zero when nothing drawn moves.
		// @since v0.27
		uint64_t DrawnAnimationSignature(double seconds) const;

		// Changes when registered render resources are admitted, replaced or removed.
		// Scoped to this renderer lifetime; callers also track their world/endpoint identity.
		uint64_t ResourceRevision() const;

		/// Whether submitted weather evolution still needs a completion poll.
		/// A zero world selects all worlds owned by this renderer.
		bool HasPendingWeatherWork(uint64_t world = 0) const;

		// How big a registered texture is, in source pixels.
		//
		// **Handed out with the handle, because an interface painter needs
		// both.** A nine-sliced or tiled `ImageLabel` is laid out in source
		// pixels - its slice insets are in them - so a resolver returning a
		// handle alone makes every slice the wrong size, which reads as a
		// corrupt image rather than as a missing measurement.
		//
		// @param name   The name.
		// @param width  Set to the width, or left alone when the name is absent.
		// @param height Set to the height, likewise.
		// @param owner  The exact content namespace, or empty for shared content.
		// @return `false` for a texture this renderer does not hold.
		// @since v0.10
		bool
		TextureSize(const core::Name &name, uint32_t &width, uint32_t &height, core::Name owner = {}) const;

		// Forgets a registered texture and frees it.
		//
		// **Because a thumbnail cache has to have a ceiling.** Every other
		// texture here is content that lives as long as the session; a preview
		// is built for a row somebody scrolled past, and a table that only ever
		// grew would hold a store's worth of images in video memory by the time
		// somebody had browsed it.
		//
		// @param name The name to drop.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for a name this renderer does not hold.
		// @since v0.10
		bool DropTexture(const core::Name &name, core::Name owner = {});

		// Builds an authored `Pass` for drawing over the lit image, reading the
		// named `images` in binding order; `compute` for SPIR-V of a `Compute`
		// pass. Same rules for replacing and refusing as `AddShader`.
		bool AddPassShader(
			const core::Name &name,
			std::span<const uint32_t> spirv,
			core::Name owner = {},
			std::span<const core::Name> images = {},
			bool compute = false
		);

		// Registers a fragment shader under a name a draw instance can select.
		//
		// **The words are already SPIR-V.** Where they came from is the caller's
		// business and there are two answers: `render::ShaderLibrary` compiled a
		// `ShaderScript`'s GLSL, or it read a built-in `glslc` produced during
		// the build. Neither is this class's concern - it builds the pipelines a
		// `scene::DrawInstance::Shader` naming this resolves to.
		//
		// **The module may declare what `opaque.frag` declares**: sixteen fragment
		// samplers, one storage buffer and three uniform buffers, in those slots. A shader object
		// carries those counts rather than the pipeline doing so, so a module
		// that declares different ones binds and silently samples nothing - the
		// same trap the built-in pipeline's own comments record. That interface
		// is what a `ShaderScript` is written against.
		//
		// **Only the fragment stage, deliberately.** The vertex stage owns the
		// instance layout, which `AGENTS.md` says is private and stays private -
		// a caller able to replace it would be authoring against a struct nobody
		// promised to keep.
		//
		// **Two pipelines are built, opaque and transparent**, because blend
		// state is baked into a pipeline. The shadow pass draws through neither:
		// it writes depth and no colour, so a fragment shader there would cost a
		// pass over the scene to produce nothing.
		//
		// Registering a name twice within one owner replaces it, which is what an author editing
		// a shader does; the frame in flight is waited for before the old
		// pipeline is released.
		//
		// @param name  What a material names it.
		// @param spirv The module's words. Copied into device objects; not retained.
		// @param owner Exact residency namespace; scoped shaders never borrow shared variants.
		// @return `false` when the module or either pipeline could not be built.
		//         The error is logged with the shader's name.
		// @since v0.15
		// Identical owner, name and words reuse the pipeline without a frame wait or invalidation.
		// @param gbuffer The same surface for the G-buffer pass, or empty.
		// @param vertex  The surface's `Vertex` hook in each engine vertex stage,
		//                in `VertexStage` order, or empty for the engine's own. The
		//                motion stages may be empty words; see `ShaderAssembly::Vertex`.
		// @param shells  How the surface is drawn in layers; see `ShaderAssembly::Shells`.
		bool AddShader(
			const core::Name &name,
			std::span<const uint32_t> spirv,
			core::Name owner = {},
			std::span<const uint32_t> gbuffer = {},
			std::span<const std::vector<uint32_t>> vertex = {},
			const scene::SurfaceShells &shells = {}
		);

		// Reflects and admits a material fragment against the renderer's named
		// sampler slots, then installs it through the normal replacement path.
		bool AddMaterialShader(
			const core::Name &name,
			std::span<const uint32_t> spirv,
			core::Name owner = {},
			std::span<const uint32_t> gbuffer = {},
			std::span<const std::vector<uint32_t>> vertex = {},
			const scene::SurfaceShells &shells = {}
		);

		// Forgets a registered shader and frees its pipelines.
		//
		// Instances still naming it fall back to the engine's own shader rather
		// than vanishing - `MeshTable::Resolve`'s rule, and its reason.
		//
		// @param name The name to drop.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for a name this renderer does not hold.
		// @since v0.15
		bool DropShader(const core::Name &name, core::Name owner = {});

		// Whether a shader is registered under this name.
		//
		// @param name The name.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `true` when a variant exists for it.
		// @since v0.15
		bool HasShader(const core::Name &name, core::Name owner = {}) const;

		// Whether an authored pass is registered under this name.
		bool HasPassShader(const core::Name &name, core::Name owner = {}) const;

		// Registers a cooked shader asset for render graph nodes.
		//
		// A `raster` or `dispatch` node whose `shader` parameter names this
		// resolves here before the engine's staged modules, so a baked module
		// published as content can drive a graph pass. Every vertex, fragment
		// and compute variant is kept by stage; a node takes the variant of the
		// stage it records. Material shaders stay on `AddShader`, which has a
		// fixed fragment interface this store does not check.
		//
		// Replacing or dropping a name waits for the frame in flight and
		// releases cached graph pipelines, so the next frame rebuilds them.
		//
		// @param name    What a graph node's `shader` parameter names.
		// @param data    The decoded asset. Copied.
		// @param failure Why nothing was registered.
		// @return `false` when no variant has a stage and payload this
		//         renderer can use.
		bool AddGraphShader(const core::Name &name, const assets::ShaderData &data, std::string &failure);

		// Forgets a graph shader. Nodes naming it fall back to staged modules.
		//
		// @return `false` for a name this renderer does not hold.
		bool DropGraphShader(const core::Name &name);

		// Whether a graph shader is registered under this name.
		bool HasGraphShader(const core::Name &name) const;

		// Registers a `Content` hook shader: its particle, GPU particle field,
		// cloud, transparent-layer particle and weather fallback programs, in
		// `ContentProgram` order. Emitters, fields and clouds whose
		// `ContentEffect::Shader` names it draw through these. A cloud or
		// fallback program that cannot be built leaves that path on the engine's.
		//
		// @return `false` when the particle or field pipelines cannot be built.
		bool AddContentShader(
			const core::Name &name, std::span<const std::span<const uint32_t>> spirv, core::Name owner = {}
		);

		// Removes a `Content` hook shader. @return `false` when none was held.
		bool DropContentShader(const core::Name &name, core::Name owner = {});

		// Registers one `LensShader` fragment module. Lens programs have exactly
		// two sampler slots, HDR scene colour then linear depth, and one pushed
		// `LensPassUniforms` block. They cannot choose targets or graph order.
		//
		// @param name  What a `ShaderLens` names.
		// @param spirv The compiled fragment module.
		// @param owner The view's exact residency namespace, with no shared fallback.
		// @return `false` when the module cannot form the constrained pipeline.
		// Identical owner, name and words reuse the pipeline without a frame wait or invalidation.
		bool AddLensShader(const core::Name &name, std::span<const uint32_t> spirv, core::Name owner = {});

		// Forgets a registered lens pipeline.
		bool DropLensShader(const core::Name &name, core::Name owner = {});

		// Whether a lens pipeline is registered under this name.
		bool HasLensShader(const core::Name &name, core::Name owner = {}) const;

		// Exact accepted device program; zero means no installed lens for this owner.
		assets::ContentHash LensShaderHash(const core::Name &name, core::Name owner = {}) const;

		// Keys authored shaders (materials, the post-process grade, lenses) by
		// each view's world name, and a copied row's by its source world,
		// instead of by the content owner. For a host that keeps meshes and
		// imported textures shared but prepares shaders per world, as Studio
		// does, so a world that names no shader cannot drop another's. The
		// client's content owner is its world name, so it needs no switch.
		void SetShaderOwnersFollowWorlds(bool follow);

		// Reconciles one owner's device programs against current accepted modules.
		// Material and lens demand are separate; a missing grade restores engine tonemap.
		// Returns whether visible resources changed. Unchanged refusals are not retried.
		//
		// `edits` says whether pipelines are waited for, as they are by default. Behind, none
		// are: what the shader had draws until every new one is there, and the engine's own
		// stands in for a shader that had none. So whoever draws goes on calling. Those of a
		// surface that is baked again are waited for all the same, as a bake is drawn once.
		// Names given first are made first. Owners that draw with the same words share the
		// pipelines of their materials and passes.
		bool PrepareShaders(
			const ShaderLibrary &library,
			std::span<const core::Name> materials,
			std::span<const core::Name> lenses,
			core::Name postProcess,
			core::Name owner = {},
			std::span<const core::Name> passes = {},
			ShaderEdits edits = {}
		);

		// Selects this shader in place of the engine tonemap for one content owner.
		// Views resolve their exact owner; a scoped miss never borrows shared state.
		//
		// **Written against `tonemap.frag`'s own contract, not
		// `opaque.frag`'s** - one sampler holding the lit, still-HDR scene,
		// no bound uniform buffer, one `vec4` out to whatever target this
		// pass is writing. `scene::PostProcessing`'s own header carries the
		// full argument for why this is the tonemap slot rather than a pass
		// appended after it.
		//
		// **Only the frame the world presents, never a portal pane's own
		// preview.** A pane redraws through the engine's plain ACES tonemap
		// regardless of what the main view is doing, so a custom grade on
		// the screen does not also recolour every mirror and portal in it -
		// see `render/AGENTS.md` on why the shadow and surface passes draw
		// the whole scene while the screen pass draws only what the eye
		// sees; this is the identical split one stage later.
		//
		// Each owner selects one pipeline. A successful replacement retires the
		// previous pipeline after the frame wait; a failed replacement preserves it.
		//
		// @param name The selected shader name, retained for selection queries.
		// @param spirv The compiled words.
		// @param owner Exact content namespace. Empty retains the shared namespace.
		// @return `false` on a device, translation or pipeline failure.
		// @since v0.18
		// Identical owner, name and words reuse the pipeline without a frame wait or invalidation.
		bool
		SetPostProcessShader(const core::Name &name, std::span<const uint32_t> spirv, core::Name owner = {});

		// Goes back to the engine's own tonemap.
		//
		// @since v0.18
		void ClearPostProcessShader(core::Name owner = {});

		// The name last handed to `SetPostProcessShader` and still active,
		// or an invalid name when the engine's own tonemap is drawing.
		//
		// @since v0.18
		core::Name PostProcessShaderName(core::Name owner = {}) const;

		// Waits for the display and claims this frame's image, before the caller
		// has read a single event.
		//
		// **Optional, and the reason to call it is latency rather than
		// throughput.** `Render` waits for the swapchain itself when this was not
		// called, so an existing loop is correct without it and measures the same.
		// What it cannot be is *responsive*: the wait is the better part of a
		// frame with vertical sync on, and a loop that pumps events and then
		// waits has already read its input by the time it starts waiting - so
		// every frame is drawn from input one frame old, no matter how fast the
		// code between them is. Calling this first moves the dead time to before
		// the input is read.
		//
		// The frame is held until the next `Render` consumes it. Calling this
		// twice in one frame is safe and acquires once; not calling `Render`
		// afterwards submits an empty frame at `Shutdown` rather than leaking it.
		//
		// **This is why the split exists at all rather than `Render` simply
		// waiting later**: a swapchain image cannot be acquired without a command
		// buffer, and the wait is the acquisition. There is no ordering inside
		// one call that puts it after the caller's input.
		//
		// @return `false` when there was nothing to acquire - minimised or
		//         mid-resize, which is not an error and not a reason to stop
		//         ticking. Headless always succeeds; it waits for nothing.
		bool WaitForFrame();

		// Ends a turn of the caller's loop that may have drawn nothing. A frame still held means that
		// no present gave the display its wait, so this does. Without it a page's thread never returns
		// to the browser, and no event or socket reaches the client while its picture stands still.
		void EndTurn();

		// `WaitForFrame` without the wait: claims this frame's image only if the
		// swapchain has one free now. A miss returns `false` straight away, so a
		// loop can keep simulating and poll again rather than sleep in the
		// driver. Pair with `SetDecoupledDisplay`.
		//
		// @return Whether a frame was claimed. Headless always succeeds.
		bool PollForFrame();

		// Chooses the present mode for a polled loop: mailbox where the window
		// supports it, so the display shows only the newest frame and never
		// blocks a submit, and vertical sync otherwise. Disabling restores
		// vertical sync; a caller wanting immediate mode calls
		// `SetVerticalSync(false)` after. Queued like `SetVerticalSync`.
		//
		// @return False without a device.
		bool SetDecoupledDisplay(bool enabled);

		// Whether the requested present mode is mailbox, so a submitted frame
		// replaces any queued one and presenting never blocks.
		bool PresentsLatestFrame() const;

		// Reports whether the caller is the thread that owns this renderer.
		//
		// Recording is single-threaded; the owner is the thread that initialised it.
		//
		// @return `true` when the current thread may record and submit.
		// @threadsafe
		bool IsOnOwningThread() const;

		// "vulkan", "metal", "direct3d12". Shown in the F3 panel, because the
		// first question about a performance report is which backend produced
		// it.
		//
		// The returned view belongs to the renderer and is invalidated by Shutdown
		// or destruction. It is empty before successful initialisation.
		std::string_view BackendName() const;

		// Reports logical bytes held by tracked GPU resources on this device.
		//
		// The snapshot is cheap enough for the heap profiler's one-second sample,
		// but it takes the tracker's lock and is not a per-draw counter.
		GpuMemoryStatistics MemoryStatistics() const;

		// The same bytes split by the CPU heap tag open when each resource was
		// made, largest first. One root row unless the allocator hooks are
		// compiled in. Takes the tracker's lock and copies; sample it slowly.
		// @since v0.26
		std::vector<GpuMemoryTag> MemoryByTag() const;

		// Reports resident rows and the latest staged delta for each mesh the
		// renderer has seen. The snapshot is for diagnostics, not a draw path.
		std::vector<AssetResidencyStatistics> AssetResidencies() const;

		// What the smooth ground of the view drawn last has streamed in.
		// @since v0.28
		GroundResidency DrawnGround() const;

		// Appends the logical GPU section to an existing process heap report.
		//
		// This is separate from `core::HeapProfile::WriteReport` because the core
		// layer cannot name a client renderer. The report stays one artifact at
		// the program boundary where both sources are visible.
		bool AppendMemoryReport(const std::filesystem::path &path) const;

		// Off presents without waiting for vblank, which is what makes a frame
		// time measure the engine rather than the display. Returns false, and
		// stays as it was, when the backend has no unsynchronised mode.
		//
		// This is on the renderer rather than something the caller does to the
		// window because the swapchain belongs to the GPU device, and the
		// device is behind the pimpl.
		//
		// The request is queued because applying it recreates the swapchain.
		//
		// @param enabled True to wait for vertical blank; false to request immediate presentation.
		// @return True when the requested mode was supported and taken.
		bool SetVerticalSync(bool enabled);

		// Records a graph-owned frame into one command buffer. World-scoped nodes
		// are shared by views with the same world and pipeline. All but the last
		// processed view require an offscreen target. Borrowed view data is consumed
		// before this call returns.
		//
		// The old fixed-pass entry point is intentionally absent. Every host names
		// its world, graph and inputs through `View`, even when it draws one camera.
		//
		// @return Submitted draw counts and whether the frame was presented.
		// @since v0.17
		FrameResult Render(
			std::span<const View> views,
			OverlayImage &overlay,
			FrameOverlayHook *gameInterfaceHook = nullptr,
			bool present = true,
			FrameOverlayHook *hostOverlayHook = nullptr
		);

		// Increments when Render starts recording a graph frame. Hosts that issue
		// nested renders use it to invalidate frame-scoped source assumptions.
		uint64_t RenderGeneration() const;

		// The newest completed texture for that scene slot.
		//
		// **Slots exist because an editor has more than one viewport.** A game
		// draws one view of one world and only ever uses slot 0. A studio
		// showing a server's world beside a client's keeps a target per panel -
		// and they must be *separate* targets, because the panels are different
		// sizes and a single shared one would be reallocated twice a frame as
		// each panel asked for its own dimensions. That reallocation is
		// measurable: it is a colour and a depth texture destroyed and created
		// per frame.
		//
		// Three completed frames are retained on the device. Submission fences
		// publish a new one only at a CPU synchronization point, so a UI repaint
		// either gets a whole new frame or keeps the previous one. It never binds
		// the target the renderer is currently replacing. An interface layer hands
		// the pointer straight to whatever draws it; Dear ImGui's SDL_GPU backend
		// uses the same `SDL_GPUTexture *` as its `ImTextureID`.
		//
		// @param slot Which offscreen target to ask about. A program with one
		//             viewport uses 0 and never passes this.
		// @return The texture, or `nullptr` before the first frame completes.
		void *SceneTexture(size_t slot = 0) const;

		// The `RenderGeneration` that drew the image `SceneTexture` returns, 0
		// before the first one completes.
		uint64_t SceneTextureGeneration(size_t slot = 0) const;

		// The counters belonging to the completed image `SceneTexture` returns.
		// They publish at the same fence, so a retained image is never labelled
		// with the draw counts of a newer frame still running on the device.
		FrameResult SceneFrameResult(size_t slot = 0) const;

		// A graph resource's current device image. Supports the default PBR
		// resources and `colour`; returns null when the selected slot has not run
		// that graph yet.
		void *ResourceTexture(core::Name resource, size_t slot = 0) const;

		// The most recently refreshed retained copy, or null before its first frame.
		void *ResourcePreviewTexture(core::Name pipeline, core::Name resource, size_t slot = 0) const;

		// Any viewport will do. See `render::RequestSceneCapture`.
		//
		// @since v0.15
		static constexpr size_t ANY_VIEWPORT = static_cast<size_t>(-1);

		// The device and swapchain format a `FrameOverlayHook` builds against.
		//
		// @return The handles, both empty before Initialise.
		BackendHandles Backend() const;

		// Readies a pass to draw an interface with this renderer.
		//
		// Its pipelines, samplers and glyph atlas are made for the first pass of a
		// window format and glyph size and lent to every later one, so a pass for a
		// world behind a doorway costs next to nothing. They go with the device, and
		// a pass that outlives it draws nothing until it is opened again.
		//
		// @param pixelSize The em size to bake glyphs at.
		// @return `false` without a device, or when a shader, a pipeline or the atlas
		//         failed. The caller draws no interface rather than failing the frame.
		bool OpenInterface(InterfacePass &pass, float pixelSize = 16.0f);
		// Supplies fixed world/view ownership; Runtime adds its VM and storage identities.
		script::ComputeBridgeFactory ComputeForWorld(std::string world, uint32_t view = UINT32_MAX);
		// Pumps copied compute work even when presentation is skipped or minimized.
		void PumpCompute();

	  private:
		bool AdoptResourceImagesInternal(
			std::span<const uint64_t> tokens,
			std::span<const PortalImageBinding> bindings,
			std::span<uint64_t> handles,
			bool replaceExisting
		);
		// Records one prepared view for the graph batch. Kept private so a host
		// cannot bypass graph-owned world grouping and frame dispatch.
		FrameResult RenderView(
			const core::CFrame &cameraFrame,
			const scene::Camera &camera,
			std::span<const scene::DrawInstance> instances,
			OverlayImage &overlay,
			std::span<const SurfaceView> surfaces,
			FrameOverlayHook *gameInterfaceHook,
			FrameOverlayHook *hostOverlayHook,
			const SceneTarget *sceneTarget,
			size_t targetSlot,
			const View &source,
			std::span<const ParticleBatch> particles,
			std::span<const effects::RibbonVertex> ribbonVertices,
			std::span<const effects::RibbonRun> ribbonRuns,
			std::span<const SceneLight> lights,
			bool present,
			core::Name pipeline,
			uint64_t world
		);

		// Aborts when the caller is not the owning thread. See `IsOnOwningThread`.
		//
		// @param what The call being refused, for the message.
		void RequireOwningThread(const char *what) const;

		// Checks an explicitly installed graph name. This deliberately does not
		// resolve the unnamed fallback for an arbitrary missing name.
		bool HasPipelineRevision(core::Name name, uint64_t revision) const;

		// Rebuilds the unnamed fallback from the selected capability tier.
		bool InstallEngineDefault(const graph::PipelineDocument &document);

		// Admits every named graph again for the device that now exists, and
		// removes the ones it cannot serve, so their views draw the fallback.
		// A graph installed before the device was opened was checked without one.
		void ReadmitPipelines();

		struct Impl;
		std::unique_ptr<Impl> State;
		std::unique_ptr<DataFactoryHookBind> HookBind;

		struct InstalledNodeHandler {
			core::Name Kind;
			NodeHandler Handler;
			NodeHandlerLifecycle Lifecycle;
			bool Live = false;
		};
		std::vector<InstalledNodeHandler> CustomNodeHandlers;

		// The recording of one view, which is where the node families reach
		// this state from.
		//
		// **A friend rather than a public `Impl`, and rather than lifting the
		// state out of this class.** Splitting `RenderView` put each node
		// family in its own translation unit, and every one of them records
		// against the device objects `Impl` holds - so the type has to be
		// nameable from `src/nodes/`. Naming it through one class keeps the
		// definition private to `src/RendererState.hpp` and adds no type a
		// consumer of this header can do anything with. `src/capture/ViewRecording.hpp`
		// carries the split's argument; `docs/retired/ARCH_REVIEW.md` C2 is the finding.
		friend class ViewRecording;
		friend class DataFactoryHookBind;
		friend class FrameBatch;
		// Every feature's free functions reach `State` through this one class,
		// so a new feature adds a header beside this one instead of members
		// here. See `src/RendererAccess.hpp`.
		friend class RendererAccess;

		// The thread that called `Initialise`, and the only one that may record.
		//
		// Not atomic, unlike `ecs::Store::Owner`, and the difference is the
		// point: a store's owner is written every tick by whichever worker
		// picked the world up, so that write races other threads' reads. This is
		// written by the constructor and again by `Initialise`, then only read -
		// so any thread that could observe a torn value is a thread already
		// violating the contract this exists to state.
		std::thread::id Owner;
	};
}

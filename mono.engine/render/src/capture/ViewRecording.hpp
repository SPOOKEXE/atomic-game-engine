#pragma once

// Everything one view's recording holds while the render graph walks it.
//
// **This is what the node handlers used to close over.** Until v0.19
// `Renderer::RenderView` was 5,485 lines: it worked the frame out, then
// registered two dozen node handlers as lambdas that captured its locals by
// reference, so every pass in the engine had to be written inside that one
// function and inside that one translation unit. The state is named here
// instead, the handlers live in `src/nodes/` one file per node family, and the
// `SDL_BeginGPURenderPass` calls that were inline in `RenderView` are inside a
// family's runner where the graph can see them. `docs/retired/ARCH_REVIEW.md` C2 is the
// finding; `D00016` is the entry.
//
// **Named for what it is rather than `Context`.** It is the recording of one
// view: what was asked for, what the frame worked out about it, and the device
// objects the passes write into. A handler may read all of it and there is
// nothing else it is allowed to see.
//
// Private, and it has to be: it names `SDL_GPURenderPass` and
// `Renderer::Impl`, and `render/AGENTS.md` keeps both out of `include/`.

#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "pipeline/ContextNodeTable.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/pipeline/GraphRunner.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/content/SurfaceTable.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	struct WeatherShadowLightingUniforms;
	struct AtlasQuadrant;

	// One prepared view, exactly as `Renderer::Render` handed it over.
	//
	// **A struct rather than nineteen parameters carried twice.** `RenderView`
	// took nineteen arguments and every one of them had to be threaded into the
	// recording as well; naming them once is what stops the two lists drifting.
	struct ViewRequest {
		core::CFrame CameraFrame;
		core::CFrame VisibilityCameraFrame;
		scene::Camera Camera;
		std::span<const scene::DrawInstance> Instances;
		std::span<const core::CFrame> JointFrames;
		OverlayImage *Overlay = nullptr;
		std::span<const SurfaceView> Surfaces;
		FrameOverlayHook *GameInterfaceHook = nullptr;
		FrameOverlayHook *HostOverlayHook = nullptr;
		const SceneTarget *Target = nullptr;
		size_t TargetSlot = 0;
		const View *Source = nullptr;
		std::span<const ParticleBatch> Particles;
		std::span<const effects::RibbonVertex> RibbonVertices;
		std::span<const effects::RibbonRun> RibbonRuns;
		std::span<const SceneLight> Lights;
		std::span<const scene::DrawInstance> Foreign;
		std::span<const core::CFrame> ForeignJointFrames;
		bool Present = false;
		core::Name Pipeline;
		uint64_t World = 0;
		PresentationDamage Damage;
	};

	// A surface camera this frame accepted, with what it resolved to.
	struct AcceptedView {
		size_t Index = 0;
		const SurfaceView *View = nullptr;

		// **Held here rather than written straight to the slot**, because
		// whether it may be written is not known yet. A slot's `ViewProjection`
		// has to keep describing the camera that rendered the texture the slot
		// holds - so a surface that turns out to be unchanged, and therefore
		// does not re-render, must not take this frame's matrix. See the refresh
		// decision in `ViewRecording::Begin`.
		glm::mat4 ViewProjection{1.0f};

		// The same with the pane's map folded in, which is what the pane reads
		// the image back through. `SurfaceView::Mapping` says why they are two
		// matrices rather than one.
		glm::mat4 Sampling{1.0f};

		float ImageOpacity = 1.0f;

		// What the pane puts the image through. Carried for the same reason the
		// opacity is: it is composited with, not rendered with.
		scene::SurfaceEffect Effect = scene::SurfaceEffect::None;

		// Whether this surface renders this frame. False when its signature
		// matches the one its texture was drawn with.
		bool Refresh = true;
	};

	// The shadow map and the sampler that reads it, or the stand-ins bound where
	// the real ones do not exist. The pipelines declare both slots and a draw
	// must bind both - an unbound sampler is undefined behaviour on several
	// backends where a wrongly bound one is merely ignored.
	struct ShadowBinding {
		SDL_GPUTexture *Texture;
		SDL_GPUSampler *Sampler;
	};

	// Whether a view got as far as recording.
	enum class ViewStart : uint8_t {
		// The frame is set up and the graph may run.
		Recording,

		// Nothing to draw into, nothing allocatable, or a graph that is not
		// installed. The command buffer has already been dealt with and the
		// caller returns the result it holds.
		Abandoned,
	};

	class ViewRecording {
	  public:
		// **The renderer's device state, nameable here because `Renderer` makes
		// this class a friend.** Everything the node families record against is
		// reached through it, and spelling it once here is what keeps the
		// definition in `src/RendererState.hpp` rather than in `include/`.
		using Impl = Renderer::Impl;

		// Binds a recording to the renderer it belongs to.
		//
		// @param owner  The renderer, for `CurrentLighting`.
		// @param state  Its device objects. Borrowed for the call.
		// @param result What the view reports back. Written throughout.
		ViewRecording(Renderer &owner, Impl &state, FrameResult &result)
			: Owner(owner), State(&state), Result(result) {}

		// Works the frame out: the target, the draw list, the plan, the surface
		// and portal budgets, the uploads and the device targets every pass
		// writes into.
		//
		// **Everything here used to be the first sixteen hundred lines of
		// `RenderView`.** It is separated from the passes because it is the half
		// that decides and they are the half that records.
		//
		// @param request What to draw.
		// @return Whether the graph may run. `Abandoned` has already ended the
		//         command buffer.
		ViewStart Begin(const ViewRequest &request);

		// Runs the compiled graph over the immutable handlers, then serves the
		// capture, the host chrome and the submit.
		//
		// @return The view's result, which is the same object `Result` names.
		void Finish();

		// Borrows this view for graph execution without rebuilding handler closures.
		NodeDispatch Dispatch();

		// --- what the passes read ------------------------------------------

		Renderer &Owner;
		Impl *State = nullptr;
		FrameResult &Result;
		ViewRequest Request;

		// The installed graph this view is drawing.
		const Impl::InstalledPipeline *Pipeline = nullptr;
		PassActivity Activity;
		glm::vec4 GodRayClip{};
		std::span<Impl::NamedTexture> ForwardedTextures;
		bool IdentityWriterInactive(core::Name kind) const;
		bool
		ForwardImage(const graph::RunContext &context, graph::ResourceId source, graph::ResourceId target);
		bool
		PublishIdentity(const graph::RunContext &context, graph::ResourceId source, graph::ResourceId target);

		// The buffer every pass records into, and the image it presents to.
		SDL_GPUCommandBuffer *Command = nullptr;
		SDL_GPUTexture *Swapchain = nullptr;
		uint32_t Width = 0;
		uint32_t Height = 0;

		// Where the world goes. `SceneWidth`/`SceneHeight` is the rectangle the
		// world fills; `TargetWidth`/`TargetHeight` is the attachment holding
		// it, which is block-rounded and usually bigger. See `SCENE_TARGET_BLOCK`.
		bool Offscreen = false;
		uint32_t SceneWidth = 0;
		uint32_t SceneHeight = 0;
		uint32_t TargetWidth = 0;
		uint32_t TargetHeight = 0;

		// The camera every projection in this frame is built from.
		// arch-waiver ecs-copy: the camera this recording was built from, held so
		// every pass in the frame projects with the same copy.
		scene::Camera DrawCamera;
		scene::CameraMatrices Matrices;
		scene::CameraMatrices BehaviourMatrices;
		// The directional shadow fit. In a large world it is the near cascade,
		// focused on the eye; see `graph::DirectionalShadowDomain`.
		glm::mat4 LightViewProjection{1.0f};
		// The whole-world far cascade, drawn into the beam atlas and read beyond
		// the near map's edge. Only meaningful while `SunCascade` is set.
		glm::mat4 FarLightViewProjection{1.0f};
		bool SunCascade = false;
		core::AABB SceneBounds;
		core::AABB DirectionalShadowBounds;

		// The draw list after `scene::KeepLoaded`, and the other worlds' rows
		// behind it.
		std::span<const scene::DrawInstance> Instances;
		std::span<const scene::DrawInstance> Foreign;

		// Every range the three scene passes submit. See `scene::ScenePlan`.
		scene::ScenePlan Plan;
		uint32_t OwnCount = 0;
		uint32_t SceneCount = 0;
		// Whether any scene row, own or foreign, draws a skin or authored LOD.
		static constexpr uint8_t SCENE_ROWS_SKINNED = 1;
		static constexpr uint8_t SCENE_ROWS_AUTHORED_LOD = 2;
		uint8_t SceneRowFlags = 0;
		size_t SceneOpaque = 0;
		uint32_t SceneTransparent = 0;
		uint32_t SceneReflected = 0;
		uint32_t ReflectedCasters = 0;
		uint32_t SurfaceCasters = 0;

		// The camera range's own partition: plain opaque, then the mirrors, then
		// the blended tail with its own mirrors last.
		size_t OpaqueCount = 0;
		uint32_t PlainOpaque = 0;
		uint32_t SurfaceInCamera = 0;
		uint32_t TransparentCount = 0;
		uint32_t PlainTransparent = 0;
		uint32_t TransparentSurfaces = 0;
		uint32_t InstanceCount = 0;
		uint32_t UploadCount = 0;
		scene::SurfaceRun CameraRuns[scene::MAX_SURFACES];

		bool HaveInstances = false;
		// Successful empty G-buffer clears prove every normal has zero alpha.
		bool EmptyGBufferNormals = false;
		SDL_GPUTexture *EmptyHardwareDepth = nullptr;
		SDL_GPUTexture *FarLinearDepth = nullptr;
		SDL_GPUTexture *OpaqueSkyTexture = nullptr;
		SDL_GPUTexture *BlackSkyLit = nullptr;
		SDL_GPUTexture *ClearedInterfaceTexture = nullptr;
		void InvalidateBackgroundTexture(SDL_GPUTexture *texture, core::Name writerKind = {});
		bool HaveOverlay = false;
		bool UploadOverlay = false;
		bool HaveShadow = false;
		bool OcclusionCulling = false;

		// This viewport's surfaces, and not the renderer's. See
		// `Impl::SurfaceBanks`.
		Impl::SurfaceBank *Bank = nullptr;

		AcceptedView Accepted[scene::MAX_SURFACES];
		size_t AcceptedCount = 0;
		bool Claimed[scene::MAX_SURFACES] = {};
		bool WantSurface = false;
		uint64_t SurfaceSignature = 0;
		uint64_t ContentSignature = 0;
		size_t RefreshCount = 0;
		core::Vector3 SceneEye;
		double FrameSeconds = 0.0;

		// How many levels the shared capture tree may descend this frame.
		uint32_t CaptureLevels = 0;

		// Whether this frame's shared root captures draw into atlas cells,
		// several to a render pass. Off while anything a capture draws needs its own
		// pass or a target origin at zero: weather, ribbons, particles or a
		// world-space interface. See `RecordNodeSurfaceCapture`.
		bool AtlasCaptures = false;

		// The panes, by slot, for the levels below the first.
		scene::SurfacePane Panes[scene::MAX_SURFACES];
		bool HavePanes[scene::MAX_SURFACES] = {};
		bool AnyPane = false;
		uint32_t PaneWidth[scene::MAX_SURFACES] = {};
		uint32_t PaneHeight[scene::MAX_SURFACES] = {};

		// How deep the mirrors go this frame, and what the descent found.
		uint32_t SurfaceBounces = 1;
		uint32_t MirrorLevels = 0;
		SDL_GPUTextureFormat MirrorFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
		bool MirrorHistory = true;
		bool SurfaceVisible[scene::MAX_SURFACES] = {};
		float SurfaceCoverage[scene::MAX_SURFACES] = {};
		scene::SurfaceBounceProbe SurfaceDepth;

		// The world's lighting, and the blocks the passes push from it.
		scene::WorldLighting CurrentLighting;
		LightUniforms SceneLights;
		std::array<core::Name, MAX_SCENE_LIGHTS> SceneLightIds{};
		std::array<bool, MAX_SCENE_LIGHTS> SceneLightShadows{};
		std::array<float, MAX_SCENE_LIGHTS> SceneLightShadowNear{};
		std::array<core::Name, 4> LocalLightCaptureIds{};
		std::array<bool, 4> LocalLightCaptureMatched{};
		std::array<bool, 4> LocalLightShadowCaptureAvailable{};
		LightingUniforms Lighting;
		FrameUniforms Frame;
		PbrUniforms Uniforms;
		// These describe products recorded for this view, not canonical world state.
		bool WeatherFallbackApplied = false;
		bool WeatherIntegrationRecorded = false;

		// Lenses arrive ordered by priority. A run only combines consecutive
		// entries with one shader, because combining the same shader across an
		// intervening program would change the authored composition order. There
		// can be at most one run per selected lens, so this has the exact bound of
		// the scene snapshot and never silently drops a program.
		inline static constexpr size_t MAX_LENS_SHADER_RUNS = scene::MAX_SCENE_SHADER_LENSES;
		struct LensGroup {
			core::Name Shader;
			size_t First = 0;
			size_t Count = 0;
		};
		std::array<LensPassUniforms::LensUniform, scene::MAX_SCENE_SHADER_LENSES> LensEntries{};
		LensPassUniforms LensPassData;
		std::array<LensGroup, MAX_LENS_SHADER_RUNS> LensGroups{};
		size_t LensGroupCount = 0;

		// The material head's targets and how big each of its images is.
		Impl::PbrDimensions PbrDimensions;
		Impl::PbrSlot *Pbr = nullptr;

		// What the world, the window and the depth are drawn onto. Mutated as
		// the graph proceeds: the first pass to reach a target clears it and
		// everything after loads.
		SDL_GPUColorTargetInfo ColourTarget{};
		SDL_GPUColorTargetInfo WindowTarget{};
		SDL_GPUDepthStencilTargetInfo DepthTarget{};
		SDL_GPUTexture *ViewTarget = nullptr;
		SDL_GPUViewport SceneViewport{};
		SDL_Rect SceneScissor{};
		SDL_GPUSampler *Sampler = nullptr;

		// The sampler sets the shading nodes bind, built once because their
		// contents are this frame's textures.
		std::array<SDL_GPUTextureSamplerBinding, 1> DepthBindings{};
		std::array<SDL_GPUTextureSamplerBinding, 7> LightingBindings{};

		// The interface hooks, once each has agreed to draw. `Prepare` opens a
		// copy pass, so it has to have run before any render pass is open.
		bool DrawInterface = false;
		OverlayRecordStatus SnapshotPreparationStatus = OverlayRecordStatus::Unknown;
		OverlayRecordStatus SnapshotLayerStatus = OverlayRecordStatus::Unknown;
		bool DrawHostOverlay = false;
		SpatialDepthFrameKey SpatialDepth;
		SpatialDepthFrameInfo SpatialDepthProjection;
		bool SpatialDepthRecorded = false;
		OverlayRecordStatus SpatialWorldStatus = OverlayRecordStatus::Unknown;
		OverlayRecordStatus SnapshotScreenStatus = OverlayRecordStatus::Unknown;
		bool SnapshotNodePerformed = false;
		bool SnapshotNodeComposited = false;
		bool SnapshotOutputValid = false;
		SDL_GPUTexture *SnapshotNodeOutput = nullptr;
		bool ReserveSpatialDepth();
		bool RecordSpatialDepth(SDL_GPUTexture *source);

		// The particles and ribbons packed for this frame.
		uint32_t ParticleCount = 0;
		uint32_t RibbonCount = 0;

		// What the `capture` node claimed, served after the graph has run.
		Impl::NamedTexture AuthoredCapture;
		std::filesystem::path AuthoredCapturePath;
		core::Name AuthoredCaptureNode;
		bool AuthoredCaptureOnce = false;

		// The per-node timing record. `TimingSlot` moves when a dispatch takes
		// its own command buffer, which is why it is not const.
		uint32_t TimingSlot = 0;
		core::Name TimedName;
		uint32_t OpenedMark = 0;
		SDL_GPUCommandBuffer *TimedCommand = nullptr;
		std::chrono::steady_clock::time_point OpenedWall;
		bool MainGpuWorkRecorded = false;
		bool DedicatedComputeSubmitted = false;
		bool NodeProfileActive = false;
		size_t DroppedNodeMarks = 0;
		std::unordered_map<uint32_t, double> CpuNodeWall;

		// --- what the passes call ------------------------------------------

		// The first enabled node of a kind in the selected graph.
		//
		// @param kind The node kind.
		// @return The node, or null when the graph has none enabled.
		const graph::Node *GraphNode(core::Name kind) const;

		// Whether the selected graph has an enabled node of a kind.
		//
		// @param kind The node kind.
		// @return `true` when one is enabled.
		bool GraphEnabled(core::Name kind) const;
		bool WeatherVolumeAvailable() const;
		bool RecordWeatherFallback(
			const graph::RunContext &context,
			const Impl::NamedTexture &source,
			const Impl::NamedTexture &depth,
			const Impl::NamedTexture &target,
			const Impl::NamedTexture &environment,
			bool drawSky,
			bool drawClouds,
			bool linearDepth,
			const PbrUniforms *captureUniforms = nullptr,
			const scene::WorldLighting *captureLighting = nullptr
		);
		// Whether `RecordCaptureWeather` would draw anything under `lighting`.
		static bool CaptureWeatherVisible(const scene::WorldLighting &lighting);

		// Applies the accepted world field to a completed local capture before its
		// parent samples it. Captures use their own depth and no temporal history.
		bool RecordCaptureWeather(
			const graph::RunContext &context,
			SDL_GPUTexture *colour,
			SDL_GPUTexture *depth,
			const glm::mat4 &viewProjection,
			const core::CFrame &camera,
			uint32_t width,
			uint32_t height,
			const scene::WorldLighting &lighting,
			uint32_t backingWidth = 0,
			uint32_t backingHeight = 0
		);

		// Where the schedule placed a node.
		//
		// @param id The node.
		// @return Its scheduled entry, or null.
		const graph::ScheduledNode *ScheduledFor(graph::NodeId id) const;

		// Whether this authored node participates in the current profile.
		bool ProfileEnabled(const graph::RunContext &context) const;

		// Assigns GPU mark ownership to one GraphRunner invocation.
		void BeginNodeProfile(const graph::RunContext &context);

		// Closes that invocation and returns mark writes lost to the query budget.
		size_t EndNodeProfile(const graph::RunContext &context);

		// Closes the open timing span, recording its wall time and its GPU
		// marks. Safe to call when nothing is open.
		void ClosePass();

		// Opens a timing span for an authored node, closing whatever was open.
		//
		// @param name            The authored node name, which is what the
		//                        profiler and `FrameResult::Nodes` report.
		// @param recordedCommand The buffer this node records into, or null for
		//                        the frame's own.
		void EnterNamedPass(core::Name name, SDL_GPUCommandBuffer *recordedCommand = nullptr);

		// Ends a node that did its work on the CPU before any pass opened, and
		// attributes the time the entity stage already measured for it.
		//
		// @param context What the graph decided this invocation is.
		// @return Always `true`; a CPU node cannot fail the frame here.
		bool FinishCpuNode(const graph::RunContext &context);

		// Records the frame's dynamic deltas, once. Every node that draws
		// instances, ribbons or the overlay calls it first.
		//
		// @return `false` when a map or copy pass failed, which
		//         fails the frame rather than drawing from a stale buffer.
		// Debits one actual recursive render before targets are allocated or drawn.
		bool AdmitSurfaceCapture(uint32_t width, uint32_t height, uint32_t depth);
		uint64_t SurfacePixelsUsed = 0;

		bool RecordUploads(bool allowInstancePrefixes);

		// Makes packed world rows, scene order, and skin data readable by the
		// shared shadow node. The delta node calls this too when another camera
		// reuses the world's shared work.
		bool RecordWorldResidency(bool allowInstancePrefixes);

		// Records pending mesh and world-row residency through the graph-owned
		// command buffer.
		bool RecordMeshResidency(bool allowInstancePrefixes);

		// Builds the per-draw lighting block from world lighting and the camera
		// a pass is drawing from.
		//
		// **Fog is eye-relative**, so a reflected or portal sub-view must not
		// reuse the screen eye even though every other authored term is shared.
		//
		// @param worldLighting Which world's lighting to read.
		// @param eye           Where this pass is looking from.
		// @param surfaceMode   `Flags.z`: which branch `opaque.frag` takes.
		// @param imageOpacity  `Flags.w`: how far a projected image is faded in.
		// @return The block.
		LightingUniforms LightingFrom(
			const scene::WorldLighting &worldLighting,
			const core::Vector3 &eye,
			float surfaceMode,
			float imageOpacity
		) const;

		// `LightingFrom` against this world's own lighting.
		//
		// @param eye          Where this pass is looking from.
		// @param surfaceMode  `Flags.z`.
		// @param imageOpacity `Flags.w`.
		// @return The block.
		LightingUniforms LightingAt(const core::Vector3 &eye, float surfaceMode, float imageOpacity) const;

		// The shadow map and its sampler, or the stand-ins.
		//
		// **Asked at each pass rather than resolved once for the frame**:
		// `State->SurfaceSampler` is made by whichever pass first needs it, and
		// a world of nothing but holes never reaches `EnsureSurface`.
		//
		// @return Both, never null.
		ShadowBinding ShadowBindings() const;

		// Opens a scene pass onto a colour/depth pair and primes it with the
		// state every scene pass shares: the clear, the light set, the beams,
		// the opaque pipeline and the one buffer pair every mesh lives in.
		//
		// @param colour      What the world is drawn into.
		// @param depth       Its depth attachment.
		// @param cycle       Whether to ask for fresh backing storage. A surface
		//                    slot is written and sampled in the same frame so it
		//                    cycles; a portal target is not.
		// @param viewport    The rectangle of the target the world fills, or
		//                    null for the whole of it. The scissor follows it.
		// @param passLights  The light set, pushed once for the pass.
		// @param clearColour Overrides the fog clear. The seam light captures
		//                    clear to the world's ambient - the lit void.
		// @param storeDepth Retains local capture depth for subsequent weather sampling.
		// @param loadColour  Keeps the colour target's texels instead of
		//                    clearing it, for an atlas page whose other cells
		//                    hold pictures still in use.
		// @return The open pass.
		SDL_GPURenderPass *OpenScenePass(
			SDL_GPUTexture *colour,
			SDL_GPUTexture *depth,
			bool cycle,
			const SDL_GPUViewport *viewport,
			const LightUniforms &passLights,
			const SDL_FColor *clearColour = nullptr,
			WorldColourTarget target = WorldColourTarget::Display,
			bool storeDepth = false,
			bool loadColour = false
		);

		// The state `OpenScenePass` primes a pass with, again: what a capture
		// sharing an atlas page pass needs before it draws, since the capture
		// before it left its own pipeline and uniforms bound.
		void
		PrimeScenePass(SDL_GPURenderPass *pass, const LightUniforms &passLights, WorldColourTarget target);

		// Draws the requested editor grid over the opaque world, using this capture's camera and clip.
		void DrawGroundGrid(
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::CFrame &cameraFrame,
			WorldColourTarget target
		);

		// Composes a grid-only tail while preserving opaque colour and depth.
		// Unsupported inputs decline before recording so the caller can copy and draw.
		bool ComposeGroundGrid(
			core::Name name, const Impl::NamedTexture &source, const Impl::NamedTexture &target
		);

		// The world minus every pane, drawn into whatever pass is open.
		//
		// @param pass          The open pass.
		// @param plainLighting Its per-draw lighting.
		// @param filter        The tag filter this view draws through.
		void DrawWorldInto(SDL_GPURenderPass *pass, const LightingUniforms &plainLighting, uint32_t filter);

		// The blended tail, minus the panes in it.
		//
		// @param pass          The open pass.
		// @param frame         The vertex block for the plain draws.
		// @param plainLighting Their lighting.
		// @param filter        The tag filter.
		// @param panesFollow   Whether the caller submits blended panes straight
		//                      after, which is what decides whether the
		//                      transparent pipeline still has to be bound.
		void DrawBlendedInto(
			SDL_GPURenderPass *pass,
			const FrameUniforms &frame,
			const LightingUniforms &plainLighting,
			uint32_t filter,
			bool panesFollow,
			WorldColourTarget target = WorldColourTarget::Display
		);

		// One fullscreen triangle into a colour target, named as a graph node.
		//
		// @param name         The authored node name, for the timing span.
		// @param pipeline     What to draw with.
		// @param target       Where to draw.
		// @param passWidth    The viewport width.
		// @param passHeight   The viewport height.
		// @param bindings     The fragment samplers.
		// @param passUniforms Fragment set 0, or null.
		// @param passLights   Fragment set 1, or null.
		// @param clear        The clear colour.
		void Fullscreen(
			core::Name name,
			SDL_GPUGraphicsPipeline *pipeline,
			SDL_GPUTexture *target,
			uint32_t passWidth,
			uint32_t passHeight,
			std::span<const SDL_GPUTextureSamplerBinding> bindings,
			const PbrUniforms *passUniforms,
			const LightUniforms *passLights,
			SDL_FColor clear,
			const void *rawUniforms = nullptr,
			size_t rawUniformBytes = 0,
			const BeamUniforms *passBeams = nullptr,
			SDL_GPUBuffer *fragmentStorage = nullptr,
			const WeatherShadowLightingUniforms *weatherShadows = nullptr
		);

		bool UploadCloudDensity();

		static void RegisterWeatherShadowNodes(ContextNodeTable<ViewRecording> &frameNodes);
		// `rain-exposure` and `surface-wetness`; see `nodes/RainNodes.cpp`.
		static void RegisterRainNodes(ContextNodeTable<ViewRecording> &frameNodes);
		bool RecordNodeRainExposure(const graph::RunContext &context);
		bool RecordNodeSurfaceWetness(const graph::RunContext &context);
		// Screen-space reflections over the lit image, when the world asks for
		// them; run by deferred lighting before the passes scripts add.
		bool RecordScreenSpaceReflections(core::Name name);
		// The view's highlights over the transparent pass's finished image:
		// a mask of the covered rows, then their fill and outline composited
		// into `target`. Run by the transparent node after its last draw; see
		// `nodes/HighlightNodes.cpp`.
		//
		// @param target The transparent node's output.
		// @param depth  The scene depth the transparent pass tested against.
		// @return False when a GPU pass could not open.
		bool RecordHighlights(const Impl::NamedTexture &target, SDL_GPUTexture *depth);

		// The renderer-owned texture a named resource role resolves to.
		//
		// @param resource The authored resource name.
		// @param slot     Which viewport's copy of it.
		// @return The texture, or an invalid one when the role has none here.
		Impl::NamedTexture FixedTexture(core::Name resource, size_t slot) const;

		// The texture backing a graph resource, allocating it when asked.
		//
		// @param resource     The resource.
		// @param selectedSlot Which viewport's copy.
		// @param make         Whether to allocate one that does not exist.
		// @return The texture, or an invalid one.
		Impl::NamedTexture ResourceTexture(
			graph::ResourceId resource,
			size_t selectedSlot,
			bool make,
			SDL_GPUCommandBuffer *readCommand = nullptr
		);

		// The buffer backing a graph resource, allocating it when asked.
		SDL_GPUBuffer *
		ResourceBuffer(graph::ResourceId resource, size_t selectedSlot, bool make, uint64_t actualBytes = 0);

		// The selected slot has to be shared by graph target allocation and history writes.
		size_t GraphTextureSlot(const graph::RunContext &context) const;

		// `ResourceTexture` for the viewport this node names, or this view's.
		//
		// @param resource The resource.
		// @param context  What the graph decided this invocation is.
		// @param make     Whether to allocate one that does not exist.
		// @return The texture, or an invalid one.
		Impl::NamedTexture GraphTexture(
			graph::ResourceId resource,
			const graph::RunContext &context,
			bool make,
			SDL_GPUCommandBuffer *readCommand = nullptr
		);

		// Marks successful history writers as readable by later nodes in this command
		// buffer. Submission still decides when that generation becomes temporal history.
		void StageHistoryWrites(const graph::RunContext &context, SDL_GPUCommandBuffer *command);

		// `ResourceBuffer` for the viewport this node names, or this view's.
		SDL_GPUBuffer *GraphBuffer(
			graph::ResourceId resource, const graph::RunContext &context, bool make, uint64_t actualBytes = 0
		);

		// The fragment samplers for everything a node reads, in read order. An
		// absent image binds the fallback texel rather than nothing.
		//
		// @param context What the graph decided this invocation is.
		// @return The bindings.
		std::vector<SDL_GPUTextureSamplerBinding>
		TextureBindings(const graph::RunContext &context, SDL_GPUCommandBuffer *readCommand = nullptr);

		// Publishes an identical image without running a fullscreen shader.
		bool CopyImage(core::Name name, const Impl::NamedTexture &source, const Impl::NamedTexture &target);

		// Initializes a declared colour output without running a shader.
		bool ClearImage(core::Name name, const Impl::NamedTexture &target, SDL_FColor colour);

		// Copies one image into another through the image pipeline.
		//
		// @param source          What to read.
		// @param target          What to write.
		// @param load            Whether the target clears or loads first.
		// @param reverseSpectrum Whether a single-channel source is coloured the
		//                        other way round, for the resource previews.
		// @return `false` when either image is absent, which the caller reports.
		bool DrawImage(
			const Impl::NamedTexture &source,
			const Impl::NamedTexture &target,
			SDL_GPULoadOp load,
			bool reverseSpectrum = false
		);

		// Composites a premultiplied overlay image onto a target.
		//
		// @param source What to read.
		// @param target What to write.
		// @param load   Whether the target clears or loads first.
		// @return `false` when either image is absent.
		bool DrawOverlayImage(SDL_GPUTexture *source, const Impl::NamedTexture &target, SDL_GPULoadOp load);

		// Fills the occlusion image with "nothing is occluded", for a graph that
		// lights without having authored an `ssao` node.
		void ClearOcclusion(AmbientOcclusionSourceState sourceState, bool enabled);

		// --- the node families ---------------------------------------------
		//
		// **One registration function per family, and each of them owns its
		// render passes.** A node whose pass is opened anywhere else is
		// invisible to the graph, which is the failure `render/AGENTS.md`
		// records and this layout exists to make impossible: there is nowhere
		// else to put one. Each is defined in its own file under `src/nodes/`,
		// which is what lets the module's passes compile in parallel.
		//
		// @param nodes The immutable descriptor table, built once for all views.

		// `mesh-residency`, `delta-upload`, and the CPU stages that resolve before them.
		static void RegisterUploadNodes(ContextNodeTable<ViewRecording> &nodes);

		// `shadow`, which is the sun's map and the portal beam atlas beside it.
		static void RegisterShadowNodes(ContextNodeTable<ViewRecording> &nodes);
		bool RecordLocalLightShadow(const glm::mat4 &viewProjection);
		// Clears `target` and draws every shadow caster into it with
		// `viewProjection`, confined to `region` when one is given.
		// @param clear Clears the whole target first; later tiles of one atlas load it.
		bool RecordCasterDepth(
			SDL_GPUTexture *target,
			const glm::mat4 &viewProjection,
			const AtlasQuadrant *region = nullptr,
			bool clear = true,
			SDL_GPUGraphicsPipeline *pipeline = nullptr
		);

		// Renders every shadow-casting local light's faces into the local shadow
		// atlas that fog and particles read, and fills `LocalShadows`.
		bool RecordLocalShadowAtlas();

		// Records the atlas once per view, from the first graphics node that
		// needs it, after `delta-upload` has landed this frame's instances. A
		// failure leaves the atlas disabled rather than failing the node.
		void EnsureLocalShadowAtlas();
		bool LocalShadowAtlasRecorded = false;

		// `mirror-capture` and `mirror-overlay`: what a pane shows, and the
		// panes composited back over the frame.
		static void RegisterMirrorNodes(ContextNodeTable<ViewRecording> &nodes);

		// `surface-capture`: the shared mirror capture tree.
		static void RegisterSurfaceNodes(ContextNodeTable<ViewRecording> &nodes);

		// `gbuffer` and `transparent`: the material head and the ordered tail.
		static void RegisterGeometryNodes(ContextNodeTable<ViewRecording> &nodes);

		// `last-frame`, `depth-linearise`, `hzb`, `ssao`, `deferred-lighting`,
		// `sky`, `dof`, `god-rays`, `bloom` and `tonemap`: the screen-space chain over the material head.
		static void RegisterShadingNodes(ContextNodeTable<ViewRecording> &nodes);
		// The `wormholes` node, in `nodes/WormholeNodes.cpp`.
		static void RegisterWormholeNodes(ContextNodeTable<ViewRecording> &nodes);

		// `raster` and `dispatch`: the two nodes a pipeline document can author
		// a shader into.
		static void RegisterAuthoredNodes(ContextNodeTable<ViewRecording> &nodes);

		// `interface`, `overlay`, `present`, `viewer`, `capture` and
		// `output-image`: everything that composes or hands out the finished
		// image.
		static void RegisterOutputNodes(ContextNodeTable<ViewRecording> &nodes);

	  private:
		// Custom callables retain the per-view copy semantics of the mutable table.
		// The normal built-in path leaves this vector empty and unallocated.
		std::vector<std::pair<core::Name, NodeHandler>> CustomHandlers;
		static const ContextNodeTable<ViewRecording> &BuiltInNodes();
		bool HasNode(core::Name kind) const;
		bool RunNode(const graph::RunContext &context);
		bool RecordAuthoredRaster(const graph::RunContext &context);
		bool RecordAuthoredDispatch(const graph::RunContext &context);
		bool RecordNodeTessellate(const graph::RunContext &context);
		bool RecordNodeTessellatedDraw(const graph::RunContext &context);
		bool RecordNodeForward(const graph::RunContext &context);
		bool RecordNodeGbuffer(const graph::RunContext &context);
		bool RecordNodeDepthPeel(const graph::RunContext &context);
		bool RecordNodeTransparentLayer(const graph::RunContext &context);
		bool RecordNodeTransparent(const graph::RunContext &context);
		// The transparent node's draws, before any authored passes.
		bool RecordTransparentDraws(const graph::RunContext &context);

		// Draws the world's `RenderPass`es of `stage` over `colourImage`, a colour
		// image of `width` by `height`.
		bool RunAuthoredPasses(
			scene::PassStage stage,
			SDL_GPUTexture *colourImage,
			uint32_t width,
			uint32_t height,
			core::Name node
		);
		bool RecordNodeMirrorCapture(const graph::RunContext &context);
		bool RecordNodeMirrorOverlay(const graph::RunContext &context);
		bool RecordNodeSpatialOverlay(const graph::RunContext &context);
		bool RecordNodeEyeImage(const graph::RunContext &context);
		bool RecordNodeInterface(const graph::RunContext &context);
		bool RecordNodeOverlay(const graph::RunContext &context);
		bool RecordNodePresent(const graph::RunContext &context);
		bool RecordNodeViewer(const graph::RunContext &context);
		bool RecordNodeCapture(const graph::RunContext &context);
		bool RecordNodeOutputImage(const graph::RunContext &context);
		bool RecordNodeAmbientComposition(const graph::RunContext &context);
		bool RecordNodeColourCompose(const graph::RunContext &context);
		bool RecordNodeDepthCompose(const graph::RunContext &context);
		bool RecordNodeLastFrame(const graph::RunContext &context);
		bool RecordNodePackChannels(const graph::RunContext &context);
		bool RecordNodeBlit(const graph::RunContext &context);
		bool RecordNodeDepthLinearise(const graph::RunContext &context);
		bool RecordNodeDepthValidity(const graph::RunContext &context);
		bool RecordNodeCameraMotion(const graph::RunContext &context);
		bool RecordNodeHzb(const graph::RunContext &context);
		bool RecordNodeSsao(const graph::RunContext &context);
		bool RecordNodeDeferredLighting(const graph::RunContext &context);
		bool RecordNodeWeatherResidency(const graph::RunContext &context);
		bool RecordNodeWeatherField(const graph::RunContext &context);
		bool RecordNodeWeatherSummary(const graph::RunContext &context);
		bool RecordNodeWeatherIntegrate(const graph::RunContext &context);
		bool RecordNodeWeatherHistory(const graph::RunContext &context);
		bool RecordNodeWeatherReconstruct(const graph::RunContext &context);
		bool RecordNodeSkyboxCompute(const graph::RunContext &context);
		bool RecordNodeCloudsCompute(const graph::RunContext &context);
		bool RecordNodeSky(const graph::RunContext &context);
		bool RecordNodeFog(const graph::RunContext &context);
		bool RecordNodeShaderLenses(const graph::RunContext &context);
		bool RecordNodeWormholes(const graph::RunContext &context);
		bool RecordNodeBloom(const graph::RunContext &context);
		bool RecordNodeDof(const graph::RunContext &context);
		bool RecordNodeGodRays(const graph::RunContext &context);
		bool RecordNodeTonemap(const graph::RunContext &context);
		// `adornments`; see `nodes/AdornmentNodes.cpp`.
		bool RecordNodeAdornments(const graph::RunContext &context);
		bool RecordNodeShadow(const graph::RunContext &context);
		bool RecordNodeSurfaceCapture(const graph::RunContext &context);
		bool RecordNodeCpuStage(const graph::RunContext &context);
		bool RecordNodeMeshResidency(const graph::RunContext &context);
		bool RecordNodeDeltaUpload(const graph::RunContext &context);
		bool RecordNodeSelectLod(const graph::RunContext &context);
		bool RecordNodeWeatherShadowMap(const graph::RunContext &context);
		bool RefuseWeather();
		std::optional<WeatherGpuInputs> WeatherInputs();
		// Converts the frame's draw list into device rows and stages them.
		//
		// **A phase of `Begin` rather than a node**, because nothing in it
		// touches the device queue: it fills the mapped transfer buffer and
		// builds the occlusion plan, and `RecordUploads` records their copies.
		void PackInstances();

		// Ends a view that cannot draw: the batch owner drops its downloads, and
		// a lone view submits what it has so the buffer is not leaked.
		void EndIncompleteView();

		// Whether the frame's uploads have already been recorded.
		bool UploadsRecorded = false;
	};

	// Copies the current recording into the render hook's owned observation
	// value. This is outside ViewRecording so asynchronous capture has one owner.
	RenderObservationContext DataFactoryObservation(
		const ViewRecording &recording,
		const graph::RunContext &context,
		core::Name pipeline,
		size_t viewSlot,
		const DataCaptureSource &captureSource
	);
}

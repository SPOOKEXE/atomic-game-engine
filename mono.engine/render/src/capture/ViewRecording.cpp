// What one view works out before any pass records. `ViewRecordingPack.cpp`
// packs its instances and `ViewRecordingFinish.cpp` holds what it does once
// every pass has recorded.
//
// **`Begin` is the first sixteen hundred lines of what `Renderer::RenderView`
// used to be**, and it is separated from the node families because it is the
// half that decides where the world goes, what survives culling, which mirrors
// and holes are worth drawing, and how big every image is - while they are the
// half that records. `Finish` is the other end: the compiled graph runs, the
// capture is served, the host chrome goes on, and the buffers are submitted.
//
// The declarations in `Begin` write straight into the recording's own members
// rather than into locals that are copied out afterwards. A second copy is a
// second thing to forget, and the passes read these values a thousand lines
// away from where they were decided.

#include "capture/ViewRecording.hpp"

#include "DisplayColour.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "portal/WormholeLens.hpp"
#include "presentation/GpuCommandIdentity.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>
#include <sstream>
#include <vector>

namespace engine::render {

	namespace {
		// Shared capture tree depth for a view without an explicit budget.
		constexpr uint32_t DEFAULT_CAPTURE_DEPTH = 2;

		bool NeedsMeshResidencyFilter(std::span<const scene::DrawInstance> rows) {
			return std::any_of(rows.begin(), rows.end(), [](const scene::DrawInstance &row) {
				return row.Mesh.IsValid();
			});
		}

		// Drops each skin range `available` joint frames cannot hold, and says
		// whether any row draws authored LOD or a skin.
		uint8_t ValidateSceneRows(std::span<scene::DrawInstance> rows, size_t available) {
			uint8_t flags = 0;
			for (scene::DrawInstance &instance : rows) {
				const uint64_t end = static_cast<uint64_t>(instance.SkinFirst) + instance.SkinCount;
				if (instance.SkinCount == 0 || end > available) {
					instance.SkinFirst = 0;
					instance.SkinCount = 0;
				} else {
					flags |= ViewRecording::SCENE_ROWS_SKINNED;
				}
				if (instance.LodStrategyMode != scene::LodStrategy::None && instance.LodLevels >= 2)
					flags |= ViewRecording::SCENE_ROWS_AUTHORED_LOD;
			}
			return flags;
		}
	}

	bool ViewRecording::UploadCloudDensity() {
		const auto &cloud = Request.Source->CloudDensity;
		scene::CloudDensityGpuNode empty{};
		empty.ChildrenLow.fill(UINT32_MAX);
		empty.ChildrenHigh.fill(UINT32_MAX);
		const std::span<const scene::CloudDensityGpuNode> nodes =
			cloud && cloud->IsValid() ? std::span(cloud->Nodes) : std::span(&empty, size_t{1});
		const size_t bytes = nodes.size_bytes();
		if (bytes > UINT32_MAX) return false;
		if (State->CloudDensityCapacity < bytes) {
			State->CloudDensityUploadedNodes.clear();
			if (State->CloudDensityBuffer) gpu::ReleaseBuffer(State->Device, State->CloudDensityBuffer);
			if (State->CloudDensityTransfer)
				gpu::ReleaseTransferBuffer(State->Device, State->CloudDensityTransfer);
			State->CloudDensityBuffer = nullptr;
			State->CloudDensityTransfer = nullptr;
			SDL_GPUBufferCreateInfo buffer{};
			buffer.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			buffer.size = static_cast<uint32_t>(bytes);
			State->CloudDensityBuffer = gpu::CreateBuffer(State->Device, &buffer);
			SDL_GPUTransferBufferCreateInfo transfer{};
			transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transfer.size = static_cast<uint32_t>(bytes);
			State->CloudDensityTransfer = gpu::CreateTransferBuffer(State->Device, &transfer);
			if (!State->CloudDensityBuffer || !State->CloudDensityTransfer) return false;
			State->CloudDensityCapacity = static_cast<uint32_t>(bytes);
		}
		// The fallback node is present in every ordinary frame. Reuse the resident
		// buffer when its packed contents are unchanged, including across views.
		if (State->CloudDensityUploadedNodes.size() == nodes.size() &&
			std::memcmp(State->CloudDensityUploadedNodes.data(), nodes.data(), bytes) == 0)
			return true;
		void *mapped = SDL_MapGPUTransferBuffer(State->Device, State->CloudDensityTransfer, false);
		if (!mapped) return false;
		std::memcpy(mapped, nodes.data(), bytes);
		SDL_UnmapGPUTransferBuffer(State->Device, State->CloudDensityTransfer);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Command);
		if (!copy) return false;
		const SDL_GPUTransferBufferLocation source{State->CloudDensityTransfer, 0};
		const SDL_GPUBufferRegion destination{State->CloudDensityBuffer, 0, static_cast<uint32_t>(bytes)};
		gpu::UploadBuffer(copy, &source, &destination, true, "cloud density");
		SDL_EndGPUCopyPass(copy);
		State->CloudDensityUploadedNodes.assign(nodes.begin(), nodes.end());
		Result.UploadedBytes += bytes;
		return true;
	}

	ViewStart ViewRecording::Begin(const ViewRequest &request) {
		ENGINE_PROFILE_CAT("ViewRecording::Begin", core::ProfileCategory::Render);

		Request = request;
		if (request.Source != nullptr && request.Source->SpatialSnapshotSequence != 0)
			Result.SpatialSnapshot = SpatialSnapshotStatus::Unavailable;
		Instances = request.Instances;
		if (request.Source->Projection) {
			const glm::mat4 &projection = *request.Source->Projection;
			bool finite = true;
			for (int column = 0; column < 4; column++) {
				for (int row = 0; row < 4; row++) {
					finite = finite && std::isfinite(projection[column][row]);
				}
			}
			const float determinant = glm::determinant(projection);
			if (!finite || !std::isfinite(determinant) || determinant == 0.0f) {
				ENGINE_WARN("view {} has an invalid fitted projection", request.TargetSlot);
				return ViewStart::Abandoned;
			}
		}

		// **The names the body below works in, bound to what the recording
		// keeps.** Each one *is* the member rather than a copy of it, which is
		// what makes a value the passes read impossible to forget to publish:
		// there is nothing to publish. See `src/nodes/` for the other half of
		// the same arrangement.
		Impl *const State = this->State;
		FrameResult &result = Result;
		const core::CFrame &cameraFrame = Request.CameraFrame;
		const core::CFrame &behaviourFrame = Request.VisibilityCameraFrame;
		const scene::Camera &camera = Request.Camera;
		OverlayImage &overlay = *Request.Overlay;
		const std::span<const SurfaceView> surfaces = Request.Surfaces;
		FrameOverlayHook *const gameInterfaceHook = Request.GameInterfaceHook;
		FrameOverlayHook *const hostOverlayHook = Request.HostOverlayHook;
		const SceneTarget *const sceneTarget = Request.Target;
		const size_t targetSlot = Request.TargetSlot;
		const View &source = *Request.Source;
		State->ActiveContentOwner = source.ContentOwner;
		State->ActiveShaderOwner = State->ShaderOwnerOf(source, {});
		State->ActiveImageGraphWorld = source.WorldName;
		State->ActiveLocalImageGraphWorld =
			source.ImageGraphWorldName.IsValid() ? source.ImageGraphWorldName : source.WorldName;
		ContentSignature = scene::MixSignature(State->ResourceEpoch, source.ContentOwner.Id());
		ContentSignature =
			scene::MixSignature(ContentSignature, source.LensContentOwner.value_or(source.ContentOwner).Id());
		ContentSignature = scene::MixSignature(ContentSignature, source.LensPrograms);
		ContentSignature = scene::MixSignature(ContentSignature, source.LensTimeSeconds.has_value());
		if (source.LensTimeSeconds)
			ContentSignature =
				scene::MixSignature(ContentSignature, std::bit_cast<uint32_t>(*source.LensTimeSeconds));
		ContentSignature = scene::MixSignature(ContentSignature, source.World);
		ContentSignature = scene::MixSignature(ContentSignature, source.WorldName.Id());
		ContentSignature = scene::MixSignature(ContentSignature, source.ImageGraphWorldName.Id());
		// Replacing a graph releases its targets even when world inputs stay unchanged.
		if (const auto *installed = State->PipelineFor(Request.Pipeline))
			ContentSignature = scene::MixSignature(ContentSignature, installed->Revision);
		for (const WorldContentOwner &binding : source.ForeignContentOwners) {
			ContentSignature = scene::MixSignature(ContentSignature, binding.World.Id());
			ContentSignature = scene::MixSignature(ContentSignature, binding.Owner.Id());
		}
		if (State->SlotAt(targetSlot).ContentSignature != ContentSignature) {
			Request.Damage.Scene = true;
			Request.Damage.Objects = true;
			Request.Damage.Environment = true;
			Request.Damage.Particles = true;
			Request.Damage.Portals = true;
			State->SlotAt(targetSlot).InstanceSourcesReady = false;
		}

		const std::span<const effects::RibbonVertex> ribbonVertices = Request.RibbonVertices;
		const std::span<const SceneLight> lights = Request.Lights;
		const bool present = Request.Present;
		const core::Name pipeline = Request.Pipeline;

		auto &selectedPipeline = Pipeline;
		auto &instances = Instances;
		auto &command = Command;
		auto &swapchain = Swapchain;
		auto &width = Width;
		auto &height = Height;
		auto &offscreen = Offscreen;
		auto &sceneWidth = SceneWidth;
		auto &sceneHeight = SceneHeight;
		auto &targetWidth = TargetWidth;
		auto &targetHeight = TargetHeight;
		auto &drawCamera = DrawCamera;
		auto &matrices = Matrices;
		auto &behaviourMatrices = BehaviourMatrices;
		auto &lightViewProjection = LightViewProjection;
		auto &sceneBounds = SceneBounds;
		auto &plan = Plan;
		auto &sceneCount = SceneCount;
		auto &sceneOpaque = SceneOpaque;
		auto &sceneTransparent = SceneTransparent;
		auto &sceneReflected = SceneReflected;
		auto &reflectedCasters = ReflectedCasters;
		auto &surfaceCasters = SurfaceCasters;
		auto &opaqueCount = OpaqueCount;
		auto &plainOpaque = PlainOpaque;
		auto &surfaceInCamera = SurfaceInCamera;
		auto &transparentCount = TransparentCount;
		auto &plainTransparent = PlainTransparent;
		auto &transparentSurfaces = TransparentSurfaces;
		auto &instanceCount = InstanceCount;
		auto &uploadCount = UploadCount;
		auto &cameraRuns = CameraRuns;
		auto &haveInstances = HaveInstances;
		auto &haveOverlay = HaveOverlay;
		auto &haveShadow = HaveShadow;
		auto &occlusionCulling = OcclusionCulling;
		auto &accepted = Accepted;
		auto &acceptedCount = AcceptedCount;
		auto &claimed = Claimed;
		auto &wantSurface = WantSurface;
		auto &surfaceSignature = SurfaceSignature;
		auto &refreshCount = RefreshCount;
		auto &sceneEye = SceneEye;
		auto &frameSeconds = FrameSeconds;
		auto &captureLevels = CaptureLevels;
		auto &currentLighting = CurrentLighting;
		auto &lightUniforms = SceneLights;
		auto &lighting = Lighting;
		auto &frameUniforms = Frame;
		auto &uniforms = Uniforms;
		auto &pbrDimensions = PbrDimensions;
		auto &viewTarget = ViewTarget;
		auto &colourTarget = ColourTarget;
		auto &windowTarget = WindowTarget;
		auto &depthTarget = DepthTarget;
		auto &sceneViewport = SceneViewport;
		auto &sceneScissor = SceneScissor;
		auto &sampler = Sampler;
		auto &depthBindings = DepthBindings;
		auto &lightingBindings = LightingBindings;
		auto &particleCount = ParticleCount;
		auto &ribbonCount = RibbonCount;
		auto &uploadOverlay = UploadOverlay;
		auto &drawInterface = DrawInterface;
		auto &drawHostOverlay = DrawHostOverlay;
		auto &timingSlot = TimingSlot;
		auto &openedMark = OpenedMark;
		auto &timedCommand = TimedCommand;
		auto &openedWall = OpenedWall;
		auto &mainGpuWorkRecorded = MainGpuWorkRecorded;
		auto &dedicatedComputeSubmitted = DedicatedComputeSubmitted;
		auto &cpuNodeWall = CpuNodeWall;

		const auto graphNode = [this](core::Name kind) { return GraphNode(kind); };
		const auto graphEnabled = [this](core::Name kind) { return GraphEnabled(kind); };
		const auto endIncompleteView = [this] { EndIncompleteView(); };
		const auto closePass = [this] { ClosePass(); };

		// **Which target this frame draws into, read by `EnsureScene`.** Passed
		// through a member rather than an argument because `EnsureScene` is
		// called from two places and threading a slot through both would put
		// the same value in two signatures that must agree.
		State->ActiveSlot = targetSlot;

		if (!State->Device) {
			return ViewStart::Abandoned;
		}

		State->ActiveGraph = pipeline;
		selectedPipeline = State->PipelineFor(pipeline);
		if (selectedPipeline == nullptr) {
			ENGINE_ERROR("render graph '{}' is not installed", pipeline.Text());
			State->BatchFailed = State->BatchActive;
			return ViewStart::Abandoned;
		}

		// The combined color must use the same screen layer as the captured GUI.
		// An idle view keeps its previously published snapshot without repainting.
		if (source.SpatialSnapshotSequence != 0 && Request.Damage.SceneImage()) {
			Request.Damage.GameInterface = true;
			// A new snapshot must pair its color with the scene depth from the same
			// render. Reuse is safe only while both remain unchanged.
			if (source.SnapshotLayersKnown && source.CaptureSpatialDepth) Request.Damage.Scene = true;
		}

		drawCamera = camera;
		const scene::Camera &behaviourCamera = camera;

		// **Claimed here only if the caller did not claim it first.** `WaitForFrame`
		// is what a latency-sensitive loop calls before it reads its input; a
		// caller that does not is no worse off than before, because this is the
		// same acquisition at the same point in the frame. See `Impl::BeginFrame`.
		if (State->BatchActive) {
			command = State->BatchSubmit.Command;
			State->GpuQueues.BindView(&Command);
			if (State->BatchFinal) {
				swapchain = State->BatchSwapchain;
				width = State->BatchWidth;
				height = State->BatchHeight;
			}
		} else if (present) {
			ENGINE_PROFILE_CAT("begin frame", core::ProfileCategory::Render);
			if (!State->BeginFrame()) {
				return ViewStart::Abandoned;
			}
			State->TakeFrame(command, swapchain, width, height);
		} else {
			command = SDL_AcquireGPUCommandBuffer(State->Device);
			if (command == nullptr) {
				ENGINE_ERROR("SDL_AcquireGPUCommandBuffer (texture-only): {}", SDL_GetError());
				return ViewStart::Abandoned;
			}
		}
		if (State->BatchFirst || !State->BatchActive) {
			State->FrameCounter++;
			State->PreviewSubmitted = false;
			State->PollPreview();
		}

		// **Headless has no swapchain, so its size comes from the target** -
		// nothing else has an opinion about it.
		if (swapchain == nullptr) {
			if (sceneTarget == nullptr || !sceneTarget->IsValid()) {
				// A headless renderer with nowhere to draw is a caller mistake
				// rather than a state to tolerate: every pass would run and its
				// result would be discarded.
				endIncompleteView();
				return ViewStart::Abandoned;
			}

			width = sceneTarget->Width;
			height = sceneTarget->Height;
		}

		// --- where the world goes -------------------------------------------
		//
		// Resolved once, here, and everything downstream reads `sceneWidth` and
		// `sceneHeight` rather than the swapchain's. That is the whole reason
		// this is a few lines in one place instead of a conditional at each use:
		// the cull frustum, the projection and the depth buffer all have to
		// agree about how big the image is, and they are decided hundreds of
		// lines apart.
		//
		// The ordinary path falls back to the window when a target cannot be allocated.
		// A caller asking for a texture and getting a frame
		// it did not expect can see that something is wrong; one that gets no
		// frame at all sees a frozen editor.
		{
			ENGINE_PROFILE_CAT("ensure scene target", core::ProfileCategory::Render);
			offscreen = sceneTarget != nullptr && sceneTarget->IsValid() &&
						State->EnsureScene(sceneTarget->Width, sceneTarget->Height);
		}
		// The acquired swapchain belongs to P, so W must never take that fallback.
		if (State->BatchPresentationCommand && !offscreen) {
			endIncompleteView();
			return ViewStart::Abandoned;
		}

		if (State->Headless() && !offscreen) {
			// The target could not be allocated. Headless has no window to fall
			// back to, so the frame ends here rather than drawing into nothing.
			endIncompleteView();
			return ViewStart::Abandoned;
		}

		if (!offscreen && State->SlotAt(targetSlot).Texture != nullptr) {
			// Nothing asked for a texture this frame, so last frame's is
			// released rather than kept against a caller who might come back. A
			// viewport panel that was closed should not go on costing its
			// pixels.
			State->EnsureScene(0, 0);
		}

		sceneWidth = offscreen ? sceneTarget->Width : width;
		sceneHeight = offscreen ? sceneTarget->Height : height;

		// **What the pass is drawing *onto*, which is not what it draws.** An
		// offscreen target is allocated in blocks, so the attachment is at least
		// as big as the world's rectangle and usually bigger; the world fills
		// the corner and the viewport below is what confines it there. See
		// `SCENE_TARGET_BLOCK`.
		targetWidth = offscreen ? State->SlotAt(targetSlot).Width : width;
		targetHeight = offscreen ? State->SlotAt(targetSlot).Height : height;

		{
			// Nothing at all on a steady window, and a texture allocation on the
			// frame after a resize. Worth telling apart from the pass that uses
			// it, because one is every frame and the other is one frame.
			//
			// **Sized to the attachment rather than to the world.** SDL wants a
			// depth target whose dimensions match the colour target it is bound
			// beside, and the colour target is the block-rounded allocation -
			// not the rectangle the world is drawn into. Sizing this to the
			// world instead is a validation failure on the frames where the two
			// differ, which is nearly all of them.
			//
			// **The slot's own depth when drawing offscreen.** Two viewports of
			// different sizes sharing one depth texture made every frame
			// reallocate it twice - see `SceneSlot::Depth`.
			ENGINE_PROFILE_CAT("ensure depth", core::ProfileCategory::Render);

			bool depthReady = false;
			if (offscreen) {
				Impl::SceneSlot &slot = State->SlotAt(targetSlot);
				depthReady = State->EnsureDepthIn(
					slot.Depth, slot.DepthWidth, slot.DepthHeight, targetWidth, targetHeight
				);
			} else {
				depthReady = State->EnsureDepth(targetWidth, targetHeight);
			}

			if (!depthReady) {
				endIncompleteView();
				return ViewStart::Abandoned;
			}
		}

		// --- what is ready to be drawn ---------------------------------------
		//
		// **An instance naming a mesh this table does not hold is not drawn at
		// all**, and the distinction from an instance naming *no* mesh is the
		// whole of it:
		//
		//   - no mesh named - an ordinary `Part` - draws the default cube, which
		//     is what a part is.
		//   - a mesh named and not resident - a `MeshPart` whose geometry has
		//     not arrived - draws nothing.
		//
		// Without the second, `MeshTable::Resolve` hands back the default and a
		// scene of mesh parts comes up as a field of cubes that turn into models
		// one by one as the content lands. That is worse than an empty space: an
		// empty space reads as "still loading" and a wrong cube reads as the
		// asset being broken.
		//
		// **Filtered once here rather than inside the cull and the scene gather
		// separately.** Both read this span, and a test written into each would
		// be two places to keep in step - the exact duplication that made the
		// mirror pass and the camera pass disagree about `Transparency` before
		// `OrderScene` was one function.
		//
		// A span with no named meshes cannot lose rows. Keep it borrowed instead
		// of copying every default Part into a per-view buffer. Named meshes still
		// take the residency path so a missing asset never becomes a default cube.
		{
			ENGINE_PROFILE_CAT("classify/filter mesh rows", core::ProfileCategory::Render);

			State->DrawableHidden.clear();
			if (NeedsMeshResidencyFilter(instances)) {
				scene::KeepLoaded(
					instances,
					[State, &source](const scene::DrawInstance &row) {
						return State->Meshes.Has(
							row.Mesh,
							State->ViewMeshOwner(
								row.Mesh,
								source.ContentOwnerOf(row.SourceWorld),
								row.SourceWorld.IsValid() ? row.SourceWorld : source.WorldName
							)
						);
					},
					State->Drawable,
					source.EyeHiddenRows,
					source.EyeHiddenRows.empty() ? nullptr : &State->DrawableHidden
				);
				instances = State->Drawable;
			} else {
				// No row was removed, so source indices remain the drawable indices.
				State->DrawableHidden.assign(source.EyeHiddenRows.begin(), source.EyeHiddenRows.end());
			}

			// Hide distances are per view: each view measures from its own eye.
			if (scene::AnyLodHider(instances)) {
				ENGINE_PROFILE_CAT("hide by distance", core::ProfileCategory::Render);
				scene::HideByDistance(
					instances,
					behaviourFrame.Position,
					State->DrawableNear,
					State->DrawableHidden,
					&State->DrawableNearHidden
				);
				State->DrawableHidden.swap(State->DrawableNearHidden);
				instances = State->DrawableNear;
			}
		}

		// --- uploads --------------------------------------------------------

		const auto totalCount = static_cast<uint32_t>(instances.size());
		haveInstances = false;
		haveOverlay = false;

		// **Culled, then ordered, then uploaded** - and the sequence is the
		// point. Culling first means the sort runs over what survives rather
		// than over the world, and the upload carries only what is drawn.
		//
		// Culling follows the behavior camera. The screen matrices remain attached
		// to `cameraFrame`, so inspection can move without changing what the world
		// submits, the selected LOD, or the portal captures.

		// **Every surface camera's view, resolved before any pass runs.** The
		// accepted views are gathered here rather than filtered at each use, so
		// the passes that draw mirrors iterate the same list and cannot disagree
		// about which indices are live. A duplicate index is the one case worth
		// refusing outright: two views writing one texture would race for it and
		// neither would be the frame the screen then samples.
		acceptedCount = 0;

		// **This viewport's surfaces, and not the renderer's.** A reflection is
		// of the viewer, so a world drawn from two panels wants two images per
		// pane. Resolved once here and read everywhere below, so no pass can
		// reach the wrong bank. See `Impl::SurfaceBanks`.
		Bank = &State->SurfacesAt(targetSlot);
		Impl::SurfaceBank &bank = *Bank;

		// The default recursion depth of the shared capture tree; an explicit
		// view budget replaces it.
		captureLevels = Request.Source != nullptr && Request.Source->SurfaceBudget
							? std::min(Request.Source->SurfaceBudget->Depth, MAX_PORTAL_DEPTH)
							: DEFAULT_CAPTURE_DEPTH;

		// A pipeline with no capture node draws no mirror pictures, so its panes
		// show as plain glass and no surface is accepted.
		const bool captureSurfaces = graphEnabled(core::Name("surface-capture"));
		for (const SurfaceView &view : surfaces) {
			if (view.Index < 0 || static_cast<size_t>(view.Index) >= scene::MAX_SURFACES) {
				ENGINE_WARN(
					"surface camera index {} is outside 0..{}, so it renders nothing",
					view.Index,
					scene::MAX_SURFACES - 1
				);
				continue;
			}

			const auto index = static_cast<size_t>(view.Index);
			if (claimed[index]) {
				ENGINE_WARN("two surface cameras claim index {}; the second is ignored", view.Index);
				continue;
			}

			claimed[index] = true;

			// **No aspect ratio, and its absence is load-bearing.** A surface
			// frustum is fitted to the pane's four corners, so the texture's
			// shape is already inside the extents that produced this
			// projection; widening by the aspect again here would apply it
			// twice and stretch every mirror in the scene.
			AcceptedView entry;
			entry.Index = index;
			entry.View = &view;
			entry.ViewProjection = scene::ResolveSurfaceCamera(view.Frame, view.Projection).ViewProjection;
			entry.ImageOpacity = std::clamp(view.ImageOpacity, 0.0f, 1.0f);
			entry.Effect = view.Effect;

			accepted[acceptedCount++] = entry;
		}

		const float cameraAspect = static_cast<float>(sceneWidth) / static_cast<float>(sceneHeight);
		matrices = source.Projection ? scene::ResolveSurfaceCamera(cameraFrame, *source.Projection)
									 : scene::ResolveCamera(cameraFrame, drawCamera, cameraAspect);
		behaviourMatrices = behaviourFrame.FuzzyEq(cameraFrame, 0.0f) ? matrices
							: source.Projection
								? scene::ResolveSurfaceCamera(behaviourFrame, *source.Projection)
								: scene::ResolveCamera(behaviourFrame, behaviourCamera, cameraAspect);
		State->ActiveDataCaptureSource.ProjectionAvailable = true;
		State->ActiveDataCaptureSource.Width = sceneWidth;
		State->ActiveDataCaptureSource.Height = sceneHeight;
		for (size_t column = 0; column < 4; ++column)
			for (size_t row = 0; row < 4; ++row)
				State->ActiveDataCaptureSource.Projection[column * 4 + row] =
					matrices.Projection[column][row];
		if (State->DataCaptureSources.size() <= targetSlot) {
			State->DataCaptureSources.resize(targetSlot + 1);
		}
		State->DataCaptureSources[targetSlot] = State->ActiveDataCaptureSource;
		uint32_t mirrorDepth = 0;
		if (captureSurfaces) {
			const auto budget = source.SurfaceBudget.value_or(
				View::SurfaceCaptureBudget{
					std::max(captureLevels, std::max(1u, State->SurfaceBounces)), UINT64_MAX
				}
			);
			captureLevels = budget.Depth;
			// An explicit capture budget owns the whole path. Otherwise the
			// authored mirror count must not inherit the default capture depth.
			mirrorDepth = source.SurfaceBudget || State->SurfaceBounces == 0 ? MAX_CAPTURE_DEPTH
																			 : State->SurfaceBounces;
			const uint64_t capturePixels = budget.Pixels;
			// What each root slot holds now, so a mirror's screen-sized capture
			// keeps its size inside the hysteresis band instead of reallocating.
			std::array<uint32_t, scene::MAX_SURFACES> heldExtents;
			for (size_t slot = 0; slot < heldExtents.size(); ++slot) {
				heldExtents[slot] = std::max(bank.Surfaces[slot].Width, bank.Surfaces[slot].Height);
			}
			const SurfaceCaptureRequest keyedCaptureRequest{
				.Mirrors = surfaces,
				.Frame = behaviourFrame,
				.Projection = BehaviourMatrices.Projection,
				.PixelBudget = capturePixels,
				.Width = sceneWidth,
				.Height = sceneHeight,
				.Depth = budget.Depth,
				.MirrorDepth = mirrorDepth,
				.RootLimit = State->SurfaceLimit,
				.Held = heldExtents
			};
			const uint64_t captureSignature = SurfaceCaptureSignature(keyedCaptureRequest);
			if (bank.CaptureCache.NeedsRefresh(captureSignature)) {
				result.SurfaceCapturePlanWrite = true;
				SurfaceCaptureStatus captureStatus;
				{
					ENGINE_PROFILE_CAT("plan surface captures", core::ProfileCategory::Render);
					captureStatus = PlanSurfaceCaptures(keyedCaptureRequest, bank.CapturePlan);
				}
				if (captureStatus == SurfaceCaptureStatus::Invalid) {
					EndIncompleteView();
					return ViewStart::Abandoned;
				}
				result.SurfaceBudgetExceeded = captureStatus == SurfaceCaptureStatus::BudgetExceeded;
				bank.CaptureCache.Commit(captureSignature, result.SurfaceBudgetExceeded);
			} else {
				result.SurfaceBudgetExceeded = bank.CaptureCache.BudgetExceeded;
			}
		}

		bool sceneBoundsReady = false;

		graph::EntityFlow &entityFlow = State->GraphEntities;
		graph::Viewpoints &viewpoints = State->GraphViewpoints;
		entityFlow.Clear();
		viewpoints.Clear();
		graph::Viewpoint fallbackViewpoint;
		fallbackViewpoint.Frame = behaviourFrame;
		fallbackViewpoint.Lens = behaviourCamera;
		fallbackViewpoint.Projection = behaviourMatrices.ViewProjection;
		fallbackViewpoint.Fitted = true;

		size_t visibleCount = instances.size();
		opaqueCount = 0;
		core::Name orderedEntities;
		const bool profileCpuNodes = State->ProfileTier != ProfilingTier::Off;
		{
			ENGINE_PROFILE_CAT("observe scene visibility", core::ProfileCategory::Render);
			State->VisibilityWorking.Begin(
				State->FrameCounter, Request.TargetSlot, Request.Source->WorldName
			);
			// The tables hold a few thousand entities; past that an observation
			// finds or drops a row without changing the record.
			for (const scene::DrawInstance &instance : instances) {
				if (State->VisibilityWorking.Saturated()) break;
				State->VisibilityWorking.Observe(instance);
			}
		}

		// **The whole CPU half of the pipeline, and it had no span.** Frustum
		// culling, distance culling, tag filtering and the draw-order sort all
		// run here, before a single GPU call, and every one of them walks the
		// draw list. `cpuNodeWall` beside it has been measuring them for the
		// pipeline panel the whole time; the frame graph could not see them at
		// all, so they read as a blank at the top of `Renderer::RenderView`.
		{
			ENGINE_PROFILE_CAT("entity nodes", core::ProfileCategory::Render);
			for (const graph::NodeId id : selectedPipeline->EntityNodes) {
				const graph::Node *node = selectedPipeline->Graph.Find(id);
				if (node == nullptr) {
					continue;
				}
				std::span<const uint32_t> frustumInput;
				if (node->Kind == core::Name("cull-frustum")) {
					for (const graph::ResourceId resource : node->Reads) {
						const graph::ResourceDesc *desc = selectedPipeline->Graph.FindResourceDesc(resource);
						if (desc != nullptr && desc->Kind == graph::ResourceKind::Entities) {
							frustumInput = entityFlow.Get(desc->Name);
							break;
						}
					}
				}
				const auto started = profileCpuNodes ? std::chrono::steady_clock::now()
													 : std::chrono::steady_clock::time_point{};
				const graph::EntityNodeRun run = graph::RunEntityNode(
					selectedPipeline->Graph,
					*node,
					instances,
					fallbackViewpoint,
					cameraAspect,
					entityFlow,
					viewpoints
				);
				if (!run.Handled) {
					continue;
				}
				if (!frustumInput.empty() && run.Output.IsValid()) {
					const std::span<const uint32_t> survivors = entityFlow.Get(run.Output);
					size_t survivor = 0;
					for (const uint32_t candidate : frustumInput) {
						if (survivor < survivors.size() && survivors[survivor] == candidate) {
							survivor++;
							continue;
						}
						if (candidate < instances.size()) {
							State->VisibilityWorking.FrustumCulled(instances[candidate]);
						}
					}
				}
				if (run.BoundedAll) {
					sceneBounds = run.Bounds;
					sceneBoundsReady = true;
				}
				visibleCount = run.Output.IsValid() ? run.Count : visibleCount;
				if (run.Ordered) {
					opaqueCount = run.Opaque;
					orderedEntities = run.Output;
				}
				if (profileCpuNodes) {
					cpuNodeWall[node->Name.Id()] +=
						std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started)
							.count();
				}
			}
		}
		if (!sceneBoundsReady) {
			sceneBounds = graph::BoundsOfAll(instances);
		}

		const std::span<const uint32_t> ordered = entityFlow.Get(orderedEntities);
		{
			// The caller or Drawable retains the source; copy only its camera order.
			ENGINE_PROFILE_CAT("copy draw lists", core::ProfileCategory::Render);
			State->VisibleInstances = instances;
			State->DrawOrder.assign(ordered.begin(), ordered.end());
		}
		const auto isEyeBody = [&source](const scene::DrawInstance &row) {
			const bool ownWorld = !row.SourceWorld.IsValid() || row.SourceWorld == source.WorldName;
			return source.EyeRig != 0 && ownWorld && row.Variant == 0 &&
				   (row.Rig == source.EyeRig || row.Source == source.EyeRig);
		};
		if (source.EyeRig != 0 || !source.EyeHiddenRows.empty()) {
			ENGINE_PROFILE_CAT("eye body selection", core::ProfileCategory::Render);
			size_t kept = 0, opaqueKept = 0;
			for (size_t index = 0; index < State->DrawOrder.size(); ++index) {
				const uint32_t rowIndex = State->DrawOrder[index];
				if (rowIndex >= instances.size()) continue;
				const auto &row = instances[rowIndex];
				if (std::binary_search(State->DrawableHidden.begin(), State->DrawableHidden.end(), rowIndex))
					continue;
				if (isEyeBody(row)) continue;
				State->DrawOrder[kept++] = rowIndex;
				opaqueKept += index < opaqueCount;
			}
			State->DrawOrder.resize(kept);
			opaqueCount = opaqueKept;
		}
		visibleCount = State->DrawOrder.size();

		DirectionalShadowBounds = sceneBounds;
		if (source.EyeRig != 0 || !source.EyeHiddenRows.empty()) {
			// The first-person body does not draw or cast in its own view. Keeping
			// it in the fitted domain still moves the shadow raster with the eye,
			// which is visible as fast crawling in an otherwise static world.
			bool haveCaster = false;
			for (size_t index = 0; index < instances.size(); ++index) {
				if (std::binary_search(
						State->DrawableHidden.begin(),
						State->DrawableHidden.end(),
						static_cast<uint32_t>(index)
					) ||
					isEyeBody(instances[index]))
					continue;
				const core::AABB bounds = graph::BoundsOf(instances[index]);
				DirectionalShadowBounds = haveCaster ? DirectionalShadowBounds.Union(bounds) : bounds;
				haveCaster = true;
			}
		}
		// **Fitted to the whole draw list, not to what survived culling.** A
		// caster outside the camera's frustum still shadows into it, so the
		// light has to see everything - and fitting to the culled set is the
		// classic version of this bug: shadows that vanish as their casters
		// leave the screen. That is why `sceneBounds` is the union over
		// `instances` and not over `State->Visible`.
		//
		// The graph cull only changes what the view draws. Shadows still fit the
		// whole world so an off-screen caster cannot disappear from the map.
		const core::Vector3 sun{State->Sun.x, State->Sun.y, State->Sun.z};
		lightViewProjection = graph::FitDirectionalLight(DirectionalShadowBounds, sun, SHADOW_RESOLUTION);
		FarLightViewProjection = lightViewProjection;
		SunCascade = false;
		static_assert(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION == SHADOW_RESOLUTION);

		// Focuses the fit on the eye in a large world: a near cascade around the
		// eye, with the whole-world fit as the far one.
		const core::AABB focus =
			graph::DirectionalShadowDomain(DirectionalShadowBounds, cameraFrame.Position);
		if (focus.Minimum != DirectionalShadowBounds.Minimum ||
			focus.Maximum != DirectionalShadowBounds.Maximum) {
			lightViewProjection = graph::FitDirectionalLight(focus, sun, SHADOW_RESOLUTION);
			SunCascade = true;
		}
		transparentCount = static_cast<uint32_t>(visibleCount - opaqueCount);
		// **Surface instances moved to the back of the opaque head**, so the
		// camera range is three contiguous runs - plain opaque, then mirrors,
		// then transparent - and each is one draw with one `first_instance`.
		// Whether an instance samples the surface is per instance and the
		// uniform that says so is per draw, so the alternative is a branch on
		// data the fragment shader does not have.
		//
		// Stable, for the reason the ordering itself is: an opaque scene with no
		// mirrors must come out of this exactly as it went in.
		surfaceInCamera = 0;
		if (opaqueCount > 0) {
			ENGINE_PROFILE_CAT("partition surfaces", core::ProfileCategory::Render);

			// **`scene::PartitionSurfaces`, not a fourth copy of it.** The
			// comment forty lines down insists the mirror partition lives in
			// `scene` "where a headless suite can get at them" - and this file
			// had two hand-rolled copies of it, which is what that sentence
			// exists to prevent. They are one function now, and it is the tested
			// one.
			surfaceInCamera = static_cast<uint32_t>(scene::PartitionSurfaces(
				State->VisibleInstances, std::span<uint32_t>(State->DrawOrder.data(), opaqueCount)
			));
		}
		plainOpaque = static_cast<uint32_t>(opaqueCount) - surfaceInCamera;

		// **Grouped by index within that run, because each index owns a
		// texture.** The screen pass binds a sampler and pushes a projection per
		// surface, so what used to be one draw over "the mirrors" is one draw
		// per surface - and each has to be contiguous for that to be an offset
		// and a count rather than a per-instance branch.
		//
		// `scene::GroupSurfaces`, not a second copy of it: the scene range is
		// grouped by `OrderScene` using the same function, and two groupings
		// that disagreed would put a pane's reflection on another pane's pass.
		if (surfaceInCamera > 0) {
			ENGINE_PROFILE_CAT("group surfaces", core::ProfileCategory::Render);
			scene::GroupSurfaces(
				State->VisibleInstances,
				std::span<uint32_t>(State->DrawOrder.data() + plainOpaque, surfaceInCamera),
				plainOpaque,
				true,
				cameraRuns
			);
		}

		// **And the same split at the end of the blended tail, which is what
		// makes a faded mirror still a mirror.** A part leaves the opaque head
		// the moment its `Transparency` goes above zero - and the head is where
		// the mirror flag was set, so the reflection did not dim, it vanished.
		// That reads as the surface camera having stopped rather than as an
		// ordering rule, and it is the bug this run exists to fix.
		//
		// They go *last* of everything, so they draw over the blended geometry
		// as well as the opaque. Stable, so the back-to-front sort survives
		// inside each run - see `scene::ScenePlan::TransparentSurfaces` for what
		// is given up across the two.
		transparentSurfaces = 0;
		if (transparentCount > 0) {
			ENGINE_PROFILE_CAT("partition blended surfaces", core::ProfileCategory::Render);

			transparentSurfaces = static_cast<uint32_t>(scene::PartitionSurfaces(
				State->VisibleInstances,
				std::span<uint32_t>(State->DrawOrder.data() + opaqueCount, transparentCount)
			));
		}
		plainTransparent = transparentCount - transparentSurfaces;

		if (transparentSurfaces > 0) {
			ENGINE_PROFILE_CAT("group blended surfaces", core::ProfileCategory::Render);
			scene::GroupSurfaces(
				State->VisibleInstances,
				std::span<uint32_t>(
					State->DrawOrder.data() + opaqueCount + plainTransparent, transparentSurfaces
				),
				static_cast<uint32_t>(opaqueCount) + plainTransparent,
				false,
				cameraRuns
			);
		}

		// The flip from transparency to opacity happened where each view was
		// accepted, once per surface, rather than in a shader nobody can put a
		// breakpoint in. `Impl::SurfaceSlotState::ImageOpacity` holds it.

		// **A second range holding everything, for the two passes that are not
		// the camera's.** A caster outside the camera's frustum still shadows
		// into it, and a mirror shows what is behind the viewer - so culling to
		// the eye would give shadows that vanish as their casters leave the
		// screen and a mirror that reflects only what is already on screen.
		// Both are the classic version of this mistake.
		//
		// Ordered from the surface camera when there is one, because the surface
		// pass is the only consumer that needs an order at all - a depth-only
		// pass does not care.
		// **Where surface textures are created and released**, which is device
		// work in the middle of a frame and had nothing naming it. It reads as
		// zero until a pane changes how much of the screen it covers, and as a
		// spike on the frame it does - which is exactly the reading somebody
		// chasing a hitch while walking towards a mirror needs.
		//
		// A slot `EnsureSurface` refuses sits this frame out, as one with no
		// capture does: its pane keeps the picture it had. The per-frame
		// allocation cap makes that the ordinary case on a resize of a view
		// with many mirrors.
		size_t liveCount = 0;
		const uint32_t allocationsBefore = State->SurfaceAllocationsThisFrame();
		// Capture weather runs compute passes over a whole capture texture
		// after its render pass (`RecordCaptureWeather`), so while it shows,
		// every capture keeps a texture of its own.
		AtlasCaptures = captureSurfaces && !CaptureWeatherVisible(Owner.CurrentLighting()) &&
						State->EnsureCaptureClearPipeline();
		{
			ENGINE_PROFILE_CAT("ensure surfaces", core::ProfileCategory::Render);

			for (size_t index = 0; captureSurfaces && index < acceptedCount; index++) {
				const AcceptedView &view = accepted[index];
				const uint16_t root = bank.CapturePlan.Roots[view.Index];
				if (root == NO_SURFACE_CAPTURE) continue;
				const auto &capture = bank.CapturePlan.Entries[root];
				// Slot 0 is the graph's `surface` image, which is read as a whole
				// texture, so it keeps one.
				const bool atlas = AtlasCaptures && view.Index != 0 &&
								   std::max(capture.Width, capture.Height) <= CAPTURE_ATLAS_MAX_ROOT;
				if (State->EnsureSurface(targetSlot, view.Index, capture.Width, capture.Height, atlas)) {
					accepted[liveCount++] = view;
				}
			}
		}
		acceptedCount = liveCount;
		result.SurfaceAllocations += State->SurfaceAllocationsThisFrame() - allocationsBefore;

		// **Ordered from the first surface camera when there is one.** The
		// blended sort is per view and there is only one scene range, so several
		// surfaces cannot each have the tail sorted for them - the first is the
		// one that gets it, and every other surface draws that order. Blended
		// geometry inside a reflection of a reflection is therefore sorted for
		// the wrong eye, which is a compositing error confined to the second
		// bounce and cheaper than an ordering pass per surface.
		wantSurface = acceptedCount > 0;
		sceneEye = wantSurface ? accepted[0].View->Frame.Position : behaviourFrame.Position;

		// **One signature shared by every surface, and that is not a shortcut.**
		// Each camera's matrix is in it because a surface pass draws the *other*
		// mirrors, projecting each one's texture with the camera that rendered
		// it - so a camera that moves changes how it appears inside every other
		// one. Every input to any surface is therefore an input to all of them,
		// and computing several separately would only be several chances for
		// them to disagree.
		//
		// It is still stored per slot rather than once, because slots do not
		// refresh together: one that has never rendered has nothing to compare
		// against, and one that appeared this frame has to draw once before it
		// can be skipped.
		// The frame clock, which is what a rate cap is measured against.
		//
		// **`SetAnimationTime`'s, because the renderer already has exactly one
		// idea of what time it is** and a second clock read here would let a
		// surface's interval drift against the flipbooks in it.
		frameSeconds = State->AnimationSeconds;

		surfaceSignature = 0;
		refreshCount = 0;
		if (wantSurface) {
			ENGINE_PROFILE_CAT("surface signature", core::ProfileCategory::Render);

			// Reuse the presentation boundary's complete view inputs, including
			// lighting and fitted surface cameras, rather than signing rows alone.
			ScenePresentationState mirrorInputs{};
			mirrorInputs.Lighting = Owner.CurrentLighting();
			mirrorInputs.Animation = Owner.TextureAnimationSignature(State->AnimationSeconds);
			// Primary-eye exclusion cannot change a secondary camera's pixels.
			auto surfaceSource = source;
			surfaceSource.EyeRig = 0;
			surfaceSource.EyePlayer.reset();
			surfaceSource.EyeHiddenRows = {};
			surfaceSignature = ScenePresentationSignature(surfaceSource, mirrorInputs);
			surfaceSignature = scene::MixSignature(surfaceSignature, ContentSignature);

			// **And how deep the mirrors are being drawn, which is an input to
			// every one of them.** A capture draws the *other* panes, so a level
			// added or taken away changes what is inside each picture as surely as
			// moving something does.
			surfaceSignature = scene::MixSignature(surfaceSignature, captureLevels);
			surfaceSignature = scene::MixSignature(surfaceSignature, mirrorDepth);

			for (size_t index = 0; index < acceptedCount; index++) {
				surfaceSignature = scene::MixSignature(surfaceSignature, accepted[index].Index);
				surfaceSignature = MixMatrix(surfaceSignature, accepted[index].ViewProjection);
				surfaceSignature = MixFloat(surfaceSignature, accepted[index].ImageOpacity);
			}

			for (size_t index = 0; index < acceptedCount; index++) {
				Impl::SurfaceSlotState &state = bank.Surfaces[accepted[index].Index];

				// **Written whether or not the surface renders.** The opacity is
				// what the *screen* pass composites the pane with and it changes
				// no texel of the texture, so a mirror faded by a script fades
				// this frame rather than on whichever later frame something else
				// happens to move.
				state.ImageOpacity = accepted[index].ImageOpacity;
				state.Effect = accepted[index].Effect;

				// **Independent reasons to skip, and they are not
				// interchangeable.** The signature says the image has not
				// changed; the rate says it drew recently enough; occlusion says
				// nothing is looking at it. A surface has to clear all of them,
				// and each alone leaves the slot holding the frame it has along
				// with the matrix that drew it.
				//
				// **The rate never delays a first picture**: a surface must draw
				// once as soon as something can see it, or a pane walked up to
				// shows its own tint for up to an interval before the picture
				// appears.
				// These live draw streams have no complete retained-input epoch here.
				// A present stream must refresh even while geometry and camera are still.
				const bool liveStream =
					gameInterfaceHook != nullptr || !Request.Particles.empty() || !Request.RibbonRuns.empty();
				const bool changed = !state.Ready || state.Signature != surfaceSignature || liveStream;
				const bool due = DueToDraw(state.Drawn, accepted[index].View->FPS, frameSeconds);

				// **And the pane covered no pixels when last measured.**
				// A root capture is sampled by its own pane in this view and by
				// nothing else, so a pane the GPU saw hidden behind other
				// geometry may keep its old picture. `SkipOccludedCapture` holds
				// the wake-up rules that keep a pane from appearing late.
				const SurfaceView &shown = *accepted[index].View;
				const SurfaceSighting *sighting =
					State->SurfaceVisibility.Sighting(uint32_t(targetSlot), int16_t(accepted[index].Index));
				const bool occluded = state.Ready && sighting != nullptr &&
									  SkipOccludedCapture(
										  *sighting,
										  State->FrameCounter,
										  frameSeconds - state.Drawn,
										  behaviourFrame,
										  shown.PaneCentre,
										  shown.PaneNormal
									  );

				accepted[index].Refresh = changed && due && !occluded;

				refreshCount += accepted[index].Refresh ? 1u : 0u;
			}
		}

		{
			// One pass copies this world's rows, drops a skin range its palette
			// cannot hold, and notes whether any row draws authored LOD or a
			// skin, so packing can skip those walks for a scene with neither.
			// Split across the pool: at 100,000 rows the serial copy and check
			// cost 3 to 4 ms of memory traffic.
			ENGINE_PROFILE_CAT("copy scene instances", core::ProfileCategory::Render);
			constexpr size_t COPY_GRAIN = 4096;
			constexpr size_t COPY_PARALLEL_MINIMUM = 16'384;
			const size_t rows = instances.size();
			const size_t ranges = (rows + COPY_GRAIN - 1) / COPY_GRAIN;
			State->SceneInstances.resize(rows);
			State->SceneRangeFlags.assign(ranges, 0);
			const size_t joints = Request.JointFrames.size();
			parallel::Jobs::For(
				ranges,
				1,
				[&](size_t firstRange, size_t endRange) {
					for (size_t range = firstRange; range < endRange; range++) {
						const size_t begin = range * COPY_GRAIN;
						const size_t end = std::min(rows, begin + COPY_GRAIN);
						std::copy(
							instances.begin() + static_cast<ptrdiff_t>(begin),
							instances.begin() + static_cast<ptrdiff_t>(end),
							State->SceneInstances.begin() + static_cast<ptrdiff_t>(begin)
						);
						State->SceneRangeFlags[range] = ValidateSceneRows(
							std::span(State->SceneInstances).subspan(begin, end - begin), joints
						);
					}
				},
				rows < COPY_PARALLEL_MINIMUM ? std::numeric_limits<size_t>::max() : 2
			);
			SceneRowFlags = 0;
			for (const uint8_t flags : State->SceneRangeFlags) {
				SceneRowFlags |= flags;
			}
			State->SceneJointFrames.assign(Request.JointFrames.begin(), Request.JointFrames.end());
			// Throat riders are drawn once, at their apparent place in the lens.
			State->WormholeRiderSphereCount = PlaceWormholeRiders(
				State->SceneInstances,
				std::span(State->Wormholes).first(std::min(State->WormholeCount, State->Wormholes.size())),
				std::span(State->WormholeRiders)
					.first(std::min(State->WormholeRiderCount, State->WormholeRiders.size())),
				State->WormholeRiderSpheres
			);
		}

		// **Every range the three scene passes submit, from one call.** The
		// ordering, the mirror partition and the caster partition are arithmetic
		// over a `shared` type and they live in `scene::OrderScene` - where a
		// headless suite can get at them. A renderer is the one module a test
		// cannot exercise, so the counts it hands to a draw call are the last
		// place they should be computed. See `scene::ScenePlan` for the runs.
		{
			ENGINE_PROFILE_CAT("order scene", core::ProfileCategory::Render);
			const auto started =
				profileCpuNodes ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
			plan = scene::OrderScene(State->SceneInstances, sceneEye, State->SceneOrder);
			if (profileCpuNodes) {
				if (const graph::Node *worldNode = graphNode(core::Name("world")); worldNode != nullptr) {
					cpuNodeWall[worldNode->Name.Id()] +=
						std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started)
							.count();
				}
			}
		}

		sceneCount = static_cast<uint32_t>(State->SceneInstances.size());
		sceneOpaque = static_cast<size_t>(plan.Opaque);
		sceneTransparent = plan.Transparent;
		sceneReflected = plan.Reflected;
		reflectedCasters = plan.ReflectedCasters;
		surfaceCasters = plan.SurfaceCasters;

		{
			// Allocation, on the frame an overlay first appears or changes size.
			// Zero on every other frame, which is what makes a reading here
			// worth looking at rather than background noise.
			// HasContent, not IsDirty. The texture keeps the last thing uploaded
			// to it, so a frame that redraws nothing still has a panel to show -
			// which is the whole point of the image living on the GPU rather
			// than being pushed there again every frame.
			// **Headless first, because nothing headless can show it.** The
			// overlay pass is the window's, so a headless frame allocated a
			// texture, copied the panels into it and drew none of them - and
			// `MarkUploaded` then told the image the GPU matched it, which was
			// a claim about a texture nothing would ever sample. Now the whole
			// overlay is one question answered once.
			//
			// Safe to skip only because the screen pass no longer borrows this
			// texture when the shadow map is missing; see `FallbackTexture`.
			ENGINE_PROFILE_CAT("ensure overlay", core::ProfileCategory::Render);
			haveOverlay = graphEnabled(core::Name("overlay")) && !State->Headless() && overlay.HasContent() &&
						  !overlay.IsEmpty() && State->EnsureOverlay(overlay.GetWidth(), overlay.GetHeight());
		}

		instanceCount = static_cast<uint32_t>(visibleCount);
		result.Culled = totalCount - instanceCount;

		// **One buffer, two ranges.** The scene range first so its offset is
		// zero and the camera range starts where it ends - which is what makes
		// each pass one `first_instance` rather than a second buffer and a
		// second bind.
		uploadCount = sceneCount + instanceCount;

		// Whether this view's pipeline authored `culling = "occlusion"` on its
		// entity filter, and the backend can serve it this frame. The CPU
		// frustum cull already ran - occlusion composes behind it rather than
		// replacing it.
		occlusionCulling = false;
		if (const Impl::InstalledPipeline *active = State->PipelineFor(State->ActiveGraph);
			active != nullptr && State->Occlusion.Seed != nullptr && State->Occlusion.Reduce != nullptr &&
			State->Occlusion.Cull != nullptr && State->Occlusion.Args != nullptr) {
			for (uint32_t value = 1; value <= active->Graph.Count() && !occlusionCulling; value++) {
				const graph::Node *node = active->Graph.Find(graph::NodeId{value});
				if (node == nullptr || !node->Enabled || node->Kind != core::Name("cull-frustum")) {
					continue;
				}
				const std::string *culling = node->Parameter(core::Name("culling"));
				occlusionCulling = culling != nullptr && *culling == "occlusion";
			}
		}

		PackInstances();

		// The particles, packed and grouped before any render pass opens.
		//
		// **Here rather than inside the draw**, because what follows is a copy
		// pass and a copy pass cannot be started while a render pass is open -
		// the same constraint `FrameOverlayHook`'s `Prepare`/`Record` split
		// exists for, stated in that header in the same words.
		// The local lights, packed once for the frame.
		//
		// **Every pass gets the same set**, including a mirror's: a lamp lights
		// what a reflection shows exactly as it lights the world, and giving the
		// surface pass a different set would make a mirror disagree with the room
		// it is in.
		lightUniforms = ToGpu(lights);
		SceneLightIds.fill({});
		SceneLightShadows.fill(false);
		SceneLightShadowNear.fill(0.05f);
		for (size_t index = 0; index < std::min(lights.size(), MAX_SCENE_LIGHTS); ++index) {
			SceneLightIds[index] = lights[index].DataFactoryId;
			SceneLightShadows[index] = lights[index].Shadows;
			SceneLightShadowNear[index] = lights[index].ShadowNear;
		}

		// Begin the device timeline before particle preparation because its copy,
		// scatter and simulation now belong to this frame command buffer. The old
		// standalone particle submission sat outside the frame's timestamp pool
		// and made its device cost invisible.
		if (State->BatchFirst || !State->BatchActive) {
			State->CollectTimings();
			State->WallTimings.clear();
			State->DroppedProfileMarks = 0;
		}
		// Split owner commands use the controller's retained per-recorder queries;
		// the ordinary pool cannot recycle after an unproven prefix failure.
		const bool sampleGpu = !State->GpuQueues.Active() &&
							   ((State->ProfileTier == ProfilingTier::Full && State->ProfileSampleRate > 0 &&
								 State->FrameCounter % State->ProfileSampleRate == 0) ||
								State->BatchCaptureTimingRequested);
		timingSlot = !sampleGpu ? VulkanTimestamps::NO_SLOT
					 : State->BatchActive
						 ? (State->BatchFirst ? State->Timestamps.Begin(command) : State->BatchTimingSlot)
						 : State->Timestamps.Begin(command);
		if (State->BatchActive && State->BatchFirst) {
			State->BatchTimingSlot = timingSlot;
		}
		if ((State->BatchFirst || !State->BatchActive) && timingSlot < VulkanTimestamps::SLOTS) {
			State->PendingMarks[timingSlot].clear();
			State->PendingCaptureTimings[timingSlot].clear();
			State->FrameOpenedMark =
				State->FrameMarkWanted() ? State->Timestamps.Mark(command) : VulkanTimestamps::MARKS;
		}
		openedMark = VulkanTimestamps::MARKS;
		timedCommand = command;
		openedWall = std::chrono::steady_clock::now();
		mainGpuWorkRecorded = State->BatchActive && !State->BatchFirst;
		dedicatedComputeSubmitted = false;

		particleCount = 0;
		ribbonCount = 0;
		{
			ENGINE_PROFILE_CAT("prepare particles", core::ProfileCategory::Render);
			const bool effectsVisible =
				graphEnabled(core::Name("transparent")) || graphEnabled(core::Name("transparent-layer"));
			const Impl::ParticlePreparation prepared =
				effectsVisible ? State->PrepareParticles(source, command, timingSlot)
							   : Impl::ParticlePreparation{};
			const Impl::GpuParticleFieldPreparation fieldPrepared =
				effectsVisible ? State->PrepareGpuParticleFields(source, command, timingSlot)
							   : Impl::GpuParticleFieldPreparation{};
			particleCount = prepared.Count + fieldPrepared.Count;
			result.ComputeDispatches += prepared.Dispatches + fieldPrepared.Dispatches;
			result.Particles = particleCount;

			ribbonCount = effectsVisible ? State->PrepareRibbons(ribbonVertices) : 0;
			result.RibbonVertices = ribbonCount;
		}

		// Fog and particles read small depth maps of every shadow-casting local
		// light. They wait for this frame's instance uploads, so the first node
		// that reads them records them (`EnsureLocalShadowAtlas`).
		State->LocalShadows = LocalShadowUniforms{};
		LocalShadowAtlasRecorded = false;

		// Only when something is actually waiting to go across. A panel redrawn
		// ten times a second and presented a thousand times has nothing to
		// upload on nine hundred and ninety of those frames.
		uploadOverlay = haveOverlay && (State->OverlayUninitialised || overlay.UploadRegion().Width > 0);

		// --- shadow pass ----------------------------------------------------
		//
		// **The scene range, not the camera's**, and no colour target at all.
		// Every caster casts, whether or not the eye can see it.
		//
		// A scene whose opaque geometry all opted out of casting skips the pass
		// rather than clearing a depth target nothing writes to - and the
		// colour pass then samples a shadow map that was never rendered, which
		// is what `FrameResult::Ran` exists to make visible.
		haveShadow = graphEnabled(core::Name("shadow")) && haveInstances && sceneCount > 0 &&
					 (reflectedCasters > 0 || surfaceCasters > 0) && State->EnsureShadow();

		// Builds the per-draw block from world lighting and the camera used by
		// this pass. Fog is eye-relative, so a reflected or portal sub-view must
		// not reuse the screen eye even though every other authored term is shared.
		currentLighting = Owner.CurrentLighting();

		State->Beams = BeamUniforms{};

		// The interface upload must precede every scene pass that can draw a
		// spatial collector. `Prepare` opens a copy pass and therefore cannot run
		// once a mirror, surface or portal render pass is open. Headless frames
		// still draw into capture targets; a hook that has no backend declines in
		// `Prepare` itself.
		const bool prepareInterface =
			(Request.Damage.GameInterface || Request.Damage.Scene) &&
			(graphEnabled(core::Name("interface")) || graphEnabled(core::Name("transparent-layer")) ||
			 graphEnabled(core::Name("spatial-overlay"))) &&
			gameInterfaceHook != nullptr;
		if (prepareInterface) {
			drawInterface = gameInterfaceHook->Prepare(command);
			SnapshotPreparationStatus = gameInterfaceHook->PreparationStatus();
			if (!drawInterface && Request.Source->SpatialSnapshotSequence != 0 &&
				SnapshotPreparationStatus == OverlayRecordStatus::Complete &&
				gameInterfaceHook->PreparedEmpty())
				drawInterface = true;
		}
		if (Request.Source->SpatialSnapshotSequence != 0 && Request.Source->SnapshotLayersKnown) {
			SnapshotLayerStatus = OverlayRecordStatus::Complete;
			const auto requireLayer = [&](OverlayLayer layer) {
				const auto availability = gameInterfaceHook ? gameInterfaceHook->LayerAvailability(layer)
															: OverlayRecordStatus::Failed;
				if (availability == OverlayRecordStatus::Failed ||
					(availability == OverlayRecordStatus::Unknown &&
					 SnapshotLayerStatus == OverlayRecordStatus::Complete))
					SnapshotLayerStatus = availability;
			};
			if (Request.Source->SnapshotScreenCommands) requireLayer(OverlayLayer::Screen);
			if (Request.Source->SnapshotSpatialCommands) requireLayer(OverlayLayer::Spatial);
			const auto matchContent = [&](OverlayLayer layer, bool expected) {
				const auto content =
					gameInterfaceHook ? gameInterfaceHook->LayerContent(layer) : OverlayLayerContent::Empty;
				if (content == OverlayLayerContent::Invalid ||
					(content == OverlayLayerContent::Present && !expected) ||
					(content == OverlayLayerContent::Empty && expected))
					SnapshotLayerStatus = OverlayRecordStatus::Failed;
				else if (content == OverlayLayerContent::Unknown &&
						 SnapshotLayerStatus == OverlayRecordStatus::Complete)
					SnapshotLayerStatus = OverlayRecordStatus::Unknown;
			};
			matchContent(OverlayLayer::Screen, Request.Source->SnapshotScreenCommands);
			matchContent(OverlayLayer::Spatial, Request.Source->SnapshotSpatialCommands);
		}
		drawHostOverlay =
			swapchain != nullptr && hostOverlayHook != nullptr && hostOverlayHook->Prepare(command);

		State->ReleaseStaleSpares(bank);

		// --- view targets ---------------------------------------------------

		// **The world's target, which is the offscreen texture or the window.**
		// Graph passes continue through this target. Host chrome is recorded only
		// after `output-image`, so it cannot leak into graph previews or captures.
		colourTarget.texture = offscreen ? State->SlotAt(targetSlot).Texture : swapchain;
		colourTarget.clear_color = SDL_FColor{
			State->FogColour.r,
			State->FogColour.g,
			State->FogColour.b,
			1.0f,
		};
		colourTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		colourTarget.store_op = SDL_GPU_STOREOP_STORE;

		// What the overlay and the interface draw onto. When the world went
		// offscreen the window has never been touched this frame, so the first
		// pass to reach it clears - otherwise it is whatever the driver handed
		// back, which is last frame's image or uninitialised memory.
		windowTarget.texture = swapchain;
		windowTarget.clear_color = colourTarget.clear_color;
		windowTarget.load_op = offscreen ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
		windowTarget.store_op = SDL_GPU_STOREOP_STORE;

		// The one `EnsureDepth` above filled: this slot's when the world is going
		// into a texture, the shared window one when it is going to the
		// swapchain. See `SceneSlot::Depth`.
		depthTarget.texture = offscreen ? State->SlotAt(targetSlot).Depth : State->DepthTexture;
		depthTarget.clear_depth = 1.0f;
		depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		// Graph consumers sample the completed opaque depth after the gbuffer pass.
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		depthTarget.cycle = true;

		// --- default PBR graph ---------------------------------------------
		//
		// The material-producing head and its explicit consumers. Projected
		// surfaces and blended geometry are submitted by the graph's transparent
		// node over the finished image.
		const auto outputDimensions = [&](core::Name kind,
										  size_t output,
										  uint32_t &outWidth,
										  uint32_t &outHeight,
										  core::Name port = {}) {
			ENGINE_PROFILE_CAT("resolve pipeline output extent", core::ProfileCategory::Render);
			outWidth = sceneWidth;
			outHeight = sceneHeight;
			const graph::Node *node = selectedPipeline->NodeLookup.First(selectedPipeline->Graph, kind);
			if (node == nullptr) return;
			if (port.IsValid()) {
				const auto found = std::find(node->WritePorts.begin(), node->WritePorts.end(), port);
				if (found == node->WritePorts.end()) return;
				output = static_cast<size_t>(found - node->WritePorts.begin());
			}
			if (output >= node->Writes.size()) return;
			const graph::ResourceDesc *resource =
				selectedPipeline->Graph.FindResourceDesc(node->Writes[output]);
			if (resource != nullptr) {
				resource->Resolve(sceneWidth, sceneHeight, outWidth, outHeight);
			}
		};
		pbrDimensions.TargetWidth = targetWidth;
		pbrDimensions.TargetHeight = targetHeight;
		pbrDimensions.ViewWidth = sceneWidth;
		pbrDimensions.ViewHeight = sceneHeight;
		pbrDimensions.LinearWidth = sceneWidth;
		pbrDimensions.LinearHeight = sceneHeight;
		pbrDimensions.OcclusionWidth = sceneWidth;
		pbrDimensions.OcclusionHeight = sceneHeight;
		pbrDimensions.LitWidth = sceneWidth;
		pbrDimensions.LitHeight = sceneHeight;
		pbrDimensions.FirstSurfaceValidity = graphEnabled(core::Name("depth-validity"));
		pbrDimensions.SecondSurface = graphEnabled(core::Name("depth-peel"));
		pbrDimensions.CameraMotion = graphEnabled(core::Name("camera-motion"));
		pbrDimensions.HalfOcclusion =
			currentLighting.HalfResolutionAmbientOcclusion && graphEnabled(core::Name("ssao"));
		outputDimensions(
			core::Name("depth-linearise"), 0, pbrDimensions.LinearWidth, pbrDimensions.LinearHeight
		);
		outputDimensions(core::Name("ssao"), 0, pbrDimensions.OcclusionWidth, pbrDimensions.OcclusionHeight);
		// Optional lighting outputs do not choose the primary colour extent.
		outputDimensions(
			core::Name("deferred-lighting"),
			0,
			pbrDimensions.LitWidth,
			pbrDimensions.LitHeight,
			core::Name("colour")
		);
		const bool needsPbrTargets =
			graphEnabled(core::Name("gbuffer")) || graphEnabled(core::Name("depth-peel")) ||
			graphEnabled(core::Name("depth-linearise")) || graphEnabled(core::Name("depth-validity")) ||
			graphEnabled(core::Name("ssao")) || graphEnabled(core::Name("deferred-lighting")) ||
			graphEnabled(core::Name("camera-motion")) || graphEnabled(core::Name("fog")) ||
			graphEnabled(core::Name("tonemap")) || graphEnabled(core::Name("transparent"));
		bool graphTargetsReady = true;
		if (needsPbrTargets) {
			ENGINE_PROFILE_CAT("ensure pbr targets", core::ProfileCategory::Render);
			graphTargetsReady = State->EnsurePbr(targetSlot, pbrDimensions);
		}
		if (!graphTargetsReady) {
			closePass();
			State->Timestamps.Abandon(timingSlot);
			if (timingSlot < VulkanTimestamps::SLOTS) {
				State->PendingMarks[timingSlot].clear();
				State->AbandonCaptureTimings(timingSlot);
			}
			endIncompleteView();
			return ViewStart::Abandoned;
		}
		Pbr = &State->PbrAt(targetSlot);
		Impl::PbrSlot &pbr = *Pbr;
		viewTarget = colourTarget.texture;

		// Named here because the transparent node reads it and that lambda has
		// a `source` of its own - a texture, not this view.
		frameUniforms = FrameUniforms{
			matrices.ViewProjection,
			lightViewProjection,
			glm::mat4{1.0f},
		};
		lighting = LightingAt(behaviourFrame.Position, 0.0f, 0.0f);

		uniforms.InverseViewProjection = glm::inverse(matrices.ViewProjection);
		uniforms.LightViewProjection = lightViewProjection;
		uniforms.Planes = glm::vec4{
			drawCamera.NearPlane,
			drawCamera.FarPlane,
			drawCamera.NearPlane > 0.0f ? 1.0f / drawCamera.NearPlane : 0.0f,
			drawCamera.FarPlane > 0.0f ? 1.0f / drawCamera.FarPlane : 0.0f,
		};
		uniforms.Target = glm::vec4{
			static_cast<float>(sceneWidth),
			static_cast<float>(sceneHeight),
			static_cast<float>(sceneWidth) / static_cast<float>(targetWidth),
			static_cast<float>(sceneHeight) / static_cast<float>(targetHeight),
		};
		uniforms.Direction = glm::vec4{State->Sun, 0.0f};
		uniforms.Ambient = State->Ambient;
		uniforms.OutdoorAmbient = State->OutdoorAmbient;
		uniforms.Direct = State->Direct;
		uniforms.Eye =
			glm::vec4{behaviourFrame.Position.X, behaviourFrame.Position.Y, behaviourFrame.Position.Z, 1.0f};
		const core::Vector3 forward = behaviourFrame.LookVector();
		uniforms.CameraDepth =
			glm::vec4{forward.X, forward.Y, forward.Z, -forward.Dot(behaviourFrame.Position)};
		uniforms.FogColour = glm::vec4{
			WorkingFromDisplay(State->FogColour.r),
			WorkingFromDisplay(State->FogColour.g),
			WorkingFromDisplay(State->FogColour.b),
			1.0f,
		};
		uniforms.Fog = glm::vec4{State->FogStart, State->FogEnd, 0.0f, 0.0f};
		uniforms.Shadow = glm::vec4{
			haveShadow ? 1.0f : 0.0f,
			1.0f / static_cast<float>(SHADOW_RESOLUTION),
			0.0f,
			0.0f,
		};
		uniforms.VolumeCount = glm::vec4{static_cast<float>(currentLighting.VolumeCount), 0.0f, 0.0f, 0.0f};
		if (const auto &cloud = source.CloudDensity; cloud && cloud->IsValid()) {
			uniforms.CloudMinimumNodeCount = glm::vec4{
				cloud->Config.RootMinimum.X,
				cloud->Config.RootMinimum.Y,
				cloud->Config.RootMinimum.Z,
				static_cast<float>(cloud->Nodes.size())
			};
			uniforms.CloudSizeDepth = glm::vec4{
				cloud->Config.RootSize.X,
				cloud->Config.RootSize.Y,
				cloud->Config.RootSize.Z,
				static_cast<float>(cloud->Config.MaximumDepth)
			};
			uniforms.CloudCentreEnabled = glm::vec4{cloud->Centre.X, cloud->Centre.Y, cloud->Centre.Z, 1.0f};
		}
		for (size_t index = 0; index < currentLighting.VolumeCount; index++) {
			const scene::VolumeState &volume = currentLighting.Volumes[index];
			PbrUniforms::VolumeUniform &out = uniforms.Volumes[index];
			const core::Vector3 x = volume.Frame.RightVector();
			const core::Vector3 y = volume.Frame.UpVector();
			const core::Vector3 z = volume.Frame.ZVector();
			out.Origin = glm::vec4{
				volume.Frame.Position.X,
				volume.Frame.Position.Y,
				volume.Frame.Position.Z,
				volume.Falloff,
			};
			out.AxisX = glm::vec4{
				x.X,
				x.Y,
				x.Z,
				volume.Shape == scene::VolumeShape::Ellipsoid ? 1.0f : 0.0f,
			};
			out.AxisY = glm::vec4{y.X, y.Y, y.Z, 0.0f};
			out.AxisZ = glm::vec4{z.X, z.Y, z.Z, volume.HalfExtent.Z};
			out.ColourDensity = glm::vec4{volume.Colour.R, volume.Colour.G, volume.Colour.B, volume.Density};
			out.ExtinctionNoise = glm::vec4{
				volume.Extinction,
				volume.NoiseScale,
				volume.NoiseStrength,
				static_cast<float>(volume.Seed),
			};
			out.Steps = glm::vec4{
				static_cast<float>(volume.Steps),
				static_cast<float>(volume.ShadowSteps),
				volume.HalfExtent.X,
				volume.HalfExtent.Y,
			};
		}

		LensGroupCount = 0;
		size_t lensCount = 0;
		LensPassData = {};
		LensPassData.ViewProjection = matrices.ViewProjection;
		LensPassData.InverseViewProjection = uniforms.InverseViewProjection;
		LensPassData.Target = uniforms.Target;
		LensPassData.Eye = uniforms.Eye;
		LensPassData.CameraDepth = uniforms.CameraDepth;
		LensPassData.TimeCount.x = Request.Source->LensTimeSeconds.value_or(static_cast<float>(frameSeconds));
		const graph::Frustum lensFrustum = graph::Frustum::FromViewProjection(matrices.ViewProjection);
		for (size_t index = 0; index < currentLighting.ShaderLensCount; index++) {
			const scene::ShaderLensState &lens = currentLighting.ShaderLenses[index];
			if (!lensFrustum.Intersects(lens.Frame.Position, lens.Radius)) {
				continue;
			}

			const bool startsRun =
				LensGroupCount == 0 || LensGroups[LensGroupCount - 1].Shader != lens.Shader;
			LensGroup *group = nullptr;
			if (startsRun) {
				group = &LensGroups[LensGroupCount++];
				*group = LensGroup{.Shader = lens.Shader, .First = lensCount};
			} else {
				group = &LensGroups[LensGroupCount - 1];
			}

			LensPassUniforms::LensUniform &out = LensEntries[lensCount++];
			group->Count++;
			const core::Vector3 x = lens.Frame.RightVector();
			const core::Vector3 y = lens.Frame.UpVector();
			const core::Vector3 z = lens.Frame.ZVector();
			out.CentreRadius =
				glm::vec4{lens.Frame.Position.X, lens.Frame.Position.Y, lens.Frame.Position.Z, lens.Radius};
			out.AxisXInner = glm::vec4{x.X, x.Y, x.Z, lens.InnerRadius};
			out.AxisYFalloff = glm::vec4{y.X, y.Y, y.Z, lens.Falloff};
			out.AxisZStrength = glm::vec4{z.X, z.Y, z.Z, lens.Strength};
			out.SpinPriority =
				glm::vec4{lens.Spin, static_cast<float>(lens.Priority), PackLensColour(lens.Colour), 0.0f};
		}
		sceneViewport = SDL_GPUViewport{
			0.0f,
			0.0f,
			static_cast<float>(sceneWidth),
			static_cast<float>(sceneHeight),
			0.0f,
			1.0f,
		};
		sceneScissor = SDL_Rect{0, 0, static_cast<int>(sceneWidth), static_cast<int>(sceneHeight)};

		sampler = State->SurfaceSampler;
		depthBindings = {SDL_GPUTextureSamplerBinding{depthTarget.texture, sampler}};

		lightingBindings = {
			SDL_GPUTextureSamplerBinding{pbr.Albedo, sampler},
			SDL_GPUTextureSamplerBinding{pbr.Normal, sampler},
			SDL_GPUTextureSamplerBinding{pbr.Material, sampler},
			SDL_GPUTextureSamplerBinding{pbr.Emissive, sampler},
			SDL_GPUTextureSamplerBinding{pbr.LinearDepth, sampler},
			SDL_GPUTextureSamplerBinding{pbr.Occlusion, sampler},
			SDL_GPUTextureSamplerBinding{
				State->ShadowTexture != nullptr ? State->ShadowTexture : State->FallbackTexture,
				State->ShadowSampler != nullptr ? State->ShadowSampler : sampler,
			},
		};

		return ViewStart::Recording;
	}
}

// What one view works out before any pass records: where the world goes, what
// survives culling, which mirrors are worth drawing, and how big every image
// is. `ViewRecordingPack.cpp` packs its instances and `ViewRecordingFinish.cpp`
// holds what happens once every pass has recorded.
//
// Each phase writes straight into `PreparedView`, so there is no second copy of
// a value to forget to publish.

#include "DisplayColour.hpp"
#include "FogRange.hpp"
#include "SceneDepth.hpp"
#include "bodies/BodyField.hpp"
#include "capture/ViewPreparation.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "foliage/FoliageDevice.hpp"
#include "groups/InstanceGroups.hpp"
#include "nodes/SunCasters.hpp"
#include "pipeline/RefusedFeatures.hpp"
#include "portal/WormholeLens.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "raytrace/RayScene.hpp"
#include "raytrace/RayWater.hpp"
#include "terrain/TerrainDevice.hpp"
#include "upscale/TemporalViews.hpp"
#include "water/WaterGpu.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Cull.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/Media.hpp>
#include <engine/render/presentation/QualityScales.hpp>
#include <engine/render/presentation/UpscaledFrame.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <optional>
#include <sstream>
#include <utility>
#include <vector>

namespace engine::render {

	namespace {
		// Shared capture tree depth for a view without an explicit budget.
		constexpr uint32_t DEFAULT_CAPTURE_DEPTH = 2;

		// The first place from `at` on whose row is not before `row`, in an ascending list. It
		// looks twice as far each time, so a near one costs little and a far one no more than a
		// search of the whole list, which had asked for memory all over it.
		size_t FirstFrom(std::span<const uint32_t> rows, size_t at, uint32_t row) {
			size_t low = at, step = 1;
			while (at < rows.size() && rows[at] < row) {
				low = at + 1;
				at += step;
				step *= 2;
			}
			const auto end = rows.begin() + static_cast<ptrdiff_t>(std::min(at, rows.size()));
			return static_cast<size_t>(
				std::lower_bound(rows.begin() + static_cast<ptrdiff_t>(low), end, row) - rows.begin()
			);
		}

		// Answers whether a row's mesh is held, asking the mesh table once for the rows of a
		// view that draw the same one. Good for as long as the table does not change.
		template <class Asks> class HeldMeshes {
		  public:
			explicit HeldMeshes(Asks ask) : Ask(std::move(ask)) {}

			bool operator()(const scene::DrawInstance &row) {
				Answer &answer = Answers[(row.Mesh.Id() ^ row.SourceWorld.Id() * 31u) % Answers.size()];
				if (!answer.Known || answer.Mesh != row.Mesh || answer.World != row.SourceWorld)
					answer = {row.Mesh, row.SourceWorld, true, Ask(row)};
				return answer.Held;
			}

		  private:
			struct Answer {
				core::Name Mesh;
				core::Name World;
				bool Known = false;
				bool Held = false;
			};
			Asks Ask;
			std::array<Answer, 64> Answers{};
		};

		// What `InspectDrawable` finds: a row whose mesh is not held, and a row that is drawn
		// only from near by.
		constexpr uint8_t ROWS_MISS_MESH = 1;
		constexpr uint8_t ROWS_HIDE_AFAR = 2;

		// Looks through a draw list for either. `held` answers for one row and may be asked
		// by several workers at once.
		template <class Asks>
		uint8_t InspectDrawable(std::span<const scene::DrawInstance> rows, const Asks &held) {
			constexpr size_t GRAIN = 4096;
			std::atomic<uint8_t> found = 0;
			parallel::Jobs::For(
				(rows.size() + GRAIN - 1) / GRAIN,
				1,
				[&](size_t first, size_t end) {
					HeldMeshes answers(held);
					uint8_t mine = 0;
					for (const scene::DrawInstance &row :
						 rows.subspan(first * GRAIN, std::min(end * GRAIN, rows.size()) - first * GRAIN)) {
						if (row.Mesh.IsValid() && !answers(row)) mine |= ROWS_MISS_MESH;
						if (row.LodHideDistance > 0.0f) mine |= ROWS_HIDE_AFAR;
					}
					found.fetch_or(mine, std::memory_order_relaxed);
				},
				4
			);
			return found.load(std::memory_order_relaxed);
		}

		// What decides which rows of a promised list are drawn, besides the rows: the meshes
		// held and whose they are. Zero without a promise.
		uint64_t RowFilterKey(const View &source, uint64_t revision, uint64_t meshes) {
			if (revision == 0) return 0;
			uint64_t key = scene::MixSignature(revision, meshes);
			key = scene::MixSignature(key, source.ContentOwner.Id());
			key = scene::MixSignature(key, source.WorldName.Id());
			for (const WorldContentOwner &binding : source.ForeignContentOwners) {
				key = scene::MixSignature(key, binding.World.Id());
				key = scene::MixSignature(key, binding.Owner.Id());
			}
			return scene::NonzeroSignature(key);
		}

		// Set beside the `PreparedView::SCENE_ROWS_*` flags when a row names a skin
		// range past the palette, or an empty range that still has a start, so
		// the rows must be copied and cleared before anything reads them.
		constexpr uint8_t SCENE_ROWS_NEED_CLEARING = 0x80;

		// Says whether any row draws authored LOD or a skin, and whether a skin
		// range `available` joint frames cannot hold must be cleared.
		uint8_t InspectSceneRows(std::span<const scene::DrawInstance> rows, size_t available) {
			uint8_t flags = 0;
			for (const scene::DrawInstance &instance : rows) {
				const uint64_t end = static_cast<uint64_t>(instance.SkinFirst) + instance.SkinCount;
				if (instance.SkinCount == 0 || end > available) {
					if (instance.SkinFirst != 0 || instance.SkinCount != 0) flags |= SCENE_ROWS_NEED_CLEARING;
				} else {
					flags |= PreparedView::SCENE_ROWS_SKINNED;
				}
				if (instance.LodStrategyMode != scene::LodStrategy::None && instance.LodLevels >= 2)
					flags |= PreparedView::SCENE_ROWS_AUTHORED_LOD;
			}
			return flags;
		}

		// Clears each skin range `available` joint frames cannot hold.
		void ClearSceneRows(std::span<scene::DrawInstance> rows, size_t available) {
			for (scene::DrawInstance &instance : rows) {
				const uint64_t end = static_cast<uint64_t>(instance.SkinFirst) + instance.SkinCount;
				if (instance.SkinCount == 0 || end > available) {
					instance.SkinFirst = 0;
					instance.SkinCount = 0;
				}
			}
		}

		// Whether a row belongs to the body the eye sits in, which its own view
		// neither draws nor lets cast.
		bool IsEyeBody(const View &source, const scene::DrawInstance &row) {
			const bool ownWorld = !row.SourceWorld.IsValid() || row.SourceWorld == source.WorldName;
			return source.EyeRig != 0 && ownWorld && row.Variant == 0 &&
				   (row.Rig == source.EyeRig || row.Source == source.EyeRig);
		}
	}

	bool ViewRecording::UploadCloudDensity() {
		const auto &cloud = Input.Source->CloudDensity;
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
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Live.Command);
		if (!copy) return false;
		const SDL_GPUTransferBufferLocation source{State->CloudDensityTransfer, 0};
		const SDL_GPUBufferRegion destination{State->CloudDensityBuffer, 0, static_cast<uint32_t>(bytes)};
		gpu::UploadBuffer(copy, &source, &destination, true, "cloud density");
		SDL_EndGPUCopyPass(copy);
		State->CloudDensityUploadedNodes.assign(nodes.begin(), nodes.end());
		Result.UploadedBytes += bytes;
		return true;
	}

	ViewStart ViewPreparation::Begin() {
		ENGINE_PROFILE_CAT("ViewPreparation::Begin", core::ProfileCategory::Render);

		if (Input.Source->SpatialSnapshotSequence != 0)
			Result.SpatialSnapshot = SpatialSnapshotStatus::Unavailable;
		Prepared.Damage = Input.Damage;
		Prepared.Instances = Input.Instances;
		State->Wind = scene::FeltWind(
			State->EnvironmentState.Wind,
			Input.Source->Wind.value_or(scene::BreezeOf(State->EnvironmentState.CloudLayer))
		);
		// Things lean along the ground; an updraft does not lift them.
		State->Wind.Y = 0.0f;
		Prepared.RefusedFeatures =
			RefusedRenderFeatures(Owner.CurrentLighting().RenderFeatures, Input.Camera.RenderFeatures);
		if (Input.Source->Projection) {
			const glm::mat4 &projection = *Input.Source->Projection;
			bool finite = true;
			for (int column = 0; column < 4; column++) {
				for (int row = 0; row < 4; row++) {
					finite = finite && std::isfinite(projection[column][row]);
				}
			}
			const float determinant = glm::determinant(projection);
			if (!finite || !std::isfinite(determinant) || determinant == 0.0f) {
				ENGINE_WARN("view {} has an invalid fitted projection", Input.TargetSlot);
				return ViewStart::Abandoned;
			}
		}

		SignContent();
		if (!OpenTarget()) return ViewStart::Abandoned;
		// Before the history opens: a camera that only moved inside a pixel has not moved.
		SnapCamera();
		OpenTemporalView();
		// Raised here, so the caller did not ask for its interface too, and the image that
		// one is kept in may hold another view's by now.
		if (Prepared.Damage.Scene && !Input.Damage.Scene) Prepared.Damage.GameInterface = true;
		TrimViewRows();
		SelectRows();
		if (!AcceptSurfaces()) return ViewStart::Abandoned;
		const core::AABB worldBounds = RunEntityNodes();
		FitSunShadow(worldBounds);
		PartitionCameraRows();
		ScheduleSurfaces();
		OrderWorldRows();
		ChooseOverlayAndOcclusion();
		PackInstances();
		State->Recorder.EndScenePlan(Prepared.InstanceCount, Result.Culled);
		PackLights();
		OpenTimings();
		PrepareEffects();
		PrepareShadowsAndInterface();
		NoteSunFall();
		ChooseSurfaces();
		if (!OpenPassTargets()) return ViewStart::Abandoned;
		FillUniforms();
		GroupLenses();
		BindSamplers();
		return ViewStart::Recording;
	}

	void ViewPreparation::SignContent() {
		ENGINE_PROFILE_CAT("sign view content", core::ProfileCategory::Render);
		const View &source = *Input.Source;
		State->ActiveContentOwner = source.ContentOwner;
		State->ActiveShaderOwner = State->ShaderOwnerOf(source, {});
		State->ActiveImageGraphWorld = source.WorldName;
		State->ActiveLocalImageGraphWorld =
			source.ImageGraphWorldName.IsValid() ? source.ImageGraphWorldName : source.WorldName;
		uint64_t signature = scene::MixSignature(State->ResourceEpoch, source.ContentOwner.Id());
		signature =
			scene::MixSignature(signature, source.LensContentOwner.value_or(source.ContentOwner).Id());
		signature = scene::MixSignature(signature, source.LensPrograms);
		signature = scene::MixSignature(signature, source.LensTimeSeconds.has_value());
		if (source.LensTimeSeconds)
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(*source.LensTimeSeconds));
		signature = scene::MixSignature(signature, source.World);
		signature = scene::MixSignature(signature, source.WorldName.Id());
		signature = scene::MixSignature(signature, source.ImageGraphWorldName.Id());
		// Replacing a graph releases its targets even when world inputs stay unchanged.
		if (const auto *installed = State->PipelineFor(Input.Pipeline))
			signature = scene::MixSignature(signature, installed->Revision);
		// So does another size to build the picture up to.
		if (source.UpscaledLines != 0) signature = scene::MixSignature(signature, source.UpscaledLines);
		for (const WorldContentOwner &binding : source.ForeignContentOwners) {
			signature = scene::MixSignature(signature, binding.World.Id());
			signature = scene::MixSignature(signature, binding.Owner.Id());
		}
		Prepared.ContentSignature = signature;
		if (State->SlotAt(Input.TargetSlot).ContentSignature != Prepared.ContentSignature) {
			Prepared.Damage.Scene = true;
			Prepared.Damage.Objects = true;
			Prepared.Damage.Environment = true;
			Prepared.Damage.Particles = true;
			Prepared.Damage.Portals = true;
		}
		// Moving water changes the picture with nothing else in it changing.
		const WaterSet *water = Recording.WaterOf();
		const uint64_t revision = water != nullptr ? water->Revision : 0;
		if (std::exchange(State->SlotAt(Input.TargetSlot).WaterRevision, revision) != revision) {
			Prepared.Damage.Scene = true;
			Prepared.Damage.Environment = true;
		}
		// And so does a map of the sun that has yet to follow the eye.
		if (State->SunPicks != nullptr && State->SunPicks->TakeOwed(Input.TargetSlot))
			Prepared.Damage.Scene = true;
	}

	glm::mat4 ViewPreparation::Lens() const {
		return Input.Source->Projection
				   ? *Input.Source->Projection
				   : scene::ResolveCamera(Input.CameraFrame, Prepared.DrawCamera, CameraAspect()).Projection;
	}

	void ViewPreparation::OpenTemporalView() {
		ENGINE_PROFILE_CAT("open temporal view", core::ProfileCategory::Render);
		// The one place that judges a lens, so that a client's view, a Studio panel and a capture
		// go by the same rule.
		const std::optional<glm::mat4> &before = State->SlotAt(Input.TargetSlot).Lens;
		Prepared.CameraCut = Input.Source->CameraCut || (before && IsLensCut(*before, Lens()));
		const UpscalePlan &plan = Prepared.Pipeline->Upscale;
		if (!plan.History) {
			if (State->Temporal) {
				State->Temporal->Release(Input.TargetSlot);
				State->Temporal->ReleaseIdle();
			}
			return;
		}
		if (!State->Temporal) State->Temporal = std::make_shared<TemporalResources>(*State);
		State->Temporal->ReleaseIdle();
		// Another graph may keep other images, so none of the last one's stay.
		if (const TemporalIdentity &last = State->Temporal->At(Input.TargetSlot).Identity;
			last.Pipeline != Prepared.Pipeline->Name || last.PipelineRevision != Prepared.Pipeline->Revision)
			State->Temporal->Release(Input.TargetSlot);
		TemporalView &view = State->Temporal->At(Input.TargetSlot);
		const TemporalIdentity identity{
			.World = Input.World,
			.WorldName = Input.Source->WorldName,
			.Pipeline = Prepared.Pipeline->Name,
			.PipelineRevision = Prepared.Pipeline->Revision,
			.Camera = Input.Source->CameraTemporalId,
			.Projection = Input.Camera.Projection,
			.SceneWidth = Prepared.SceneWidth,
			.SceneHeight = Prepared.SceneHeight,
			.OutputWidth = Prepared.UpscaledWidth,
			.OutputHeight = Prepared.UpscaledHeight,
		};
		// A frame that was recorded and never submitted left nothing to go on from.
		if (view.Recording || view.Identity != identity || Prepared.CameraCut ||
			IsCameraCut(view.Camera, Input.CameraFrame))
			view.Ready = false;
		if (view.Identity != identity) view.SunTraced = false;
		Prepared.SunTraced = plan.SunTraced && view.SunTraced;
		view.Recording = false;
		view.Identity = identity;
		view.LastFrame = State->FrameCounter;
		Prepared.Temporal = &view;

		// Twice round the jitter after the last change, and then the picture rests.
		const uint32_t settle = std::max(plan.Temporal ? 2 * JitterPhases(plan.Scale) : 1, plan.Settle);
		if (Prepared.Damage.Scene || !view.Ready) {
			Prepared.Damage.Scene = true;
			view.Settle = settle;
		} else if (view.Settle > 0) {
			Prepared.Damage.Scene = true;
			view.Settle--;
		}
	}

	void ViewPreparation::JitterCamera() {
		Prepared.OutputMatrices = Prepared.Matrices;
		if (Prepared.Damage.Scene) State->SlotAt(Input.TargetSlot).Lens = Lens();
		TemporalView *const view = Prepared.Temporal;
		if (view == nullptr || !Prepared.Damage.Scene) return;
		if (!view->Ready) view->Phase = 0;
		view->Recording = true;
		view->Command = GpuCommandIdentity(Live.Command);
		view->Phase++;
		view->PreviousViewProjection = view->Ready ? view->ViewProjection : Prepared.Matrices.ViewProjection;
		view->PreviousProjection = view->Ready ? view->Projection : Prepared.Matrices.Projection;
		view->PreviousCamera = view->Ready ? view->Camera : Input.CameraFrame;
		view->PreviousJitter = view->Jitter;
		view->SinceLast = std::clamp(static_cast<float>(State->AnimationSeconds - view->Seconds), 0.0f, 1.0f);
		view->Seconds = State->AnimationSeconds;
		view->ViewProjection = Prepared.Matrices.ViewProjection;
		view->Projection = Prepared.Matrices.Projection;
		view->Camera = Input.CameraFrame;
		view->Jitter = glm::vec2{0.0f};
		const UpscalePlan &plan = Prepared.Pipeline->Upscale;
		if (!plan.Temporal) return;
		view->Jitter = JitterOf(view->Phase % JitterPhases(plan.Scale));
		Prepared.Matrices.Projection = JitterProjection(
			Prepared.Matrices.Projection, view->Jitter, Prepared.SceneWidth, Prepared.SceneHeight
		);
		Prepared.Matrices.ViewProjection = Prepared.Matrices.Projection * Prepared.Matrices.View;
		// The step works on whatever gives a clip position, a projection or more.
		Prepared.SkyViewProjection = JitterProjection(
			Prepared.SkyViewProjection, view->Jitter, Prepared.SceneWidth, Prepared.SceneHeight
		);
	}

	bool ViewPreparation::OpenTarget() {
		const View &source = *Input.Source;
		// **Which target this frame draws into, read by `EnsureScene`.** Passed
		// through a member rather than an argument because `EnsureScene` is
		// called from two places and threading a slot through both would put
		// the same value in two signatures that must agree.
		State->ActiveSlot = Input.TargetSlot;

		if (!State->Device) {
			return false;
		}

		State->ActiveGraph = Input.Pipeline;
		Prepared.Pipeline = State->PipelineFor(Input.Pipeline);
		if (Prepared.Pipeline == nullptr) {
			ENGINE_ERROR("render graph '{}' is not installed", Input.Pipeline.Text());
			State->BatchFailed = State->BatchActive;
			return false;
		}

		// The combined color must use the same screen layer as the captured GUI.
		// An idle view keeps its previously published snapshot without repainting.
		if (source.SpatialSnapshotSequence != 0 && Prepared.Damage.SceneImage()) {
			Prepared.Damage.GameInterface = true;
			// A new snapshot must pair its color with the scene depth from the same
			// render. Reuse is safe only while both remain unchanged.
			if (source.SnapshotLayersKnown && source.CaptureSpatialDepth) Prepared.Damage.Scene = true;
		}

		Prepared.DrawCamera = Input.Camera;

		// **Claimed here only if the caller did not claim it first.** `WaitForFrame`
		// is what a latency-sensitive loop calls before it reads its input; a
		// caller that does not is no worse off than before, because this is the
		// same acquisition at the same point in the frame. See `Impl::BeginFrame`.
		if (State->BatchActive) {
			Live.Command = State->BatchSubmit.Command;
			State->GpuQueues.BindView(&Live.Command);
			if (State->BatchFinal) {
				Live.Swapchain = State->BatchSwapchain;
				Prepared.Width = State->BatchWidth;
				Prepared.Height = State->BatchHeight;
			}
		} else if (Input.Present) {
			ENGINE_PROFILE_CAT("begin frame", core::ProfileCategory::Render);
			if (!State->BeginFrame()) {
				return false;
			}
			State->TakeFrame(Live.Command, Live.Swapchain, Prepared.Width, Prepared.Height);
		} else {
			gpu::AgeTargets(State->Device);
			Live.Command = SDL_AcquireGPUCommandBuffer(State->Device);
			if (Live.Command == nullptr) {
				ENGINE_ERROR("SDL_AcquireGPUCommandBuffer (texture-only): {}", SDL_GetError());
				return false;
			}
		}
		if (State->BatchFirst || !State->BatchActive) {
			State->FrameCounter++;
			RestRays(*State);
			State->PreviewSubmitted = false;
			State->PollPreview();
		}

		// **Headless has no swapchain, so its size comes from the target** -
		// nothing else has an opinion about it.
		if (Live.Swapchain == nullptr) {
			if (Input.Target == nullptr || !Input.Target->IsValid()) {
				// A headless renderer with nowhere to draw is a caller mistake
				// rather than a state to tolerate: every pass would run and its
				// result would be discarded.
				Recording.EndIncompleteView();
				return false;
			}

			Prepared.Width = Input.Target->Width;
			Prepared.Height = Input.Target->Height;
		}

		// --- where the world goes -------------------------------------------
		//
		// Resolved once, here, and everything downstream reads `SceneWidth` and
		// `SceneHeight` rather than the swapchain's. That is the whole reason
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
			Prepared.Offscreen = Input.Target != nullptr && Input.Target->IsValid() &&
								 State->EnsureScene(Input.Target->Width, Input.Target->Height);
		}
		// The acquired swapchain belongs to P, so W must never take that fallback.
		if (State->BatchPresentationCommand && !Prepared.Offscreen) {
			Recording.EndIncompleteView();
			return false;
		}

		if (State->Headless() && !Prepared.Offscreen) {
			// The target could not be allocated. Headless has no window to fall
			// back to, so the frame ends here rather than drawing into nothing.
			Recording.EndIncompleteView();
			return false;
		}

		if (!Prepared.Offscreen && State->SlotAt(Input.TargetSlot).Texture != nullptr) {
			// Nothing asked for a texture this frame, so last frame's is
			// released rather than kept against a caller who might come back. A
			// viewport panel that was closed should not go on costing its
			// pixels.
			State->EnsureScene(0, 0);
		}

		Prepared.OutputWidth = Prepared.Offscreen ? Input.Target->Width : Prepared.Width;
		Prepared.OutputHeight = Prepared.Offscreen ? Input.Target->Height : Prepared.Height;
		const UpscalePlan &upscale = Prepared.Pipeline->Upscale;
		UpscaledSize upscaled = UpscaledSizeOf(
			Prepared.OutputWidth,
			Prepared.OutputHeight,
			upscale.Node.IsValid() ? Input.Source->UpscaledLines : 0
		);
		if (upscale.Method == UpscaleMethod::Neural) {
			// Its picture is twice the drawn one, to the pixel. One of odd sides is fitted.
			upscaled.Width += upscaled.Width % 2;
			upscaled.Height += upscaled.Height % 2;
		}
		Prepared.UpscaledWidth = upscaled.Width;
		Prepared.UpscaledHeight = upscaled.Height;
		const float viewScale = upscale.Scale;
		Prepared.SceneWidth = graph::ScaledExtent(Prepared.UpscaledWidth, viewScale);
		Prepared.SceneHeight = graph::ScaledExtent(Prepared.UpscaledHeight, viewScale);
		State->FocalPixels = 0.5f * static_cast<float>(Prepared.SceneHeight) * Input.VisibilityViewer.Zoom;

		// **What the pass is drawing *onto*, which is not what it draws.** An
		// offscreen target is allocated in blocks, so the attachment is at least
		// as big as the world's rectangle and usually bigger; the world fills
		// the corner and the viewport below is what confines it there. See
		// `SCENE_TARGET_BLOCK`.
		Prepared.TargetWidth = Prepared.Offscreen ? State->SlotAt(Input.TargetSlot).Width : Prepared.Width;
		Prepared.TargetHeight = Prepared.Offscreen ? State->SlotAt(Input.TargetSlot).Height : Prepared.Height;
		if (upscaled != UpscaledSize{Prepared.OutputWidth, Prepared.OutputHeight}) {
			Prepared.TargetWidth = BlockUp(Prepared.UpscaledWidth, State->TargetBlock);
			Prepared.TargetHeight = BlockUp(Prepared.UpscaledHeight, State->TargetBlock);
		}
		// A smaller scene has attachments of its own, block-rounded in proportion.
		Prepared.TargetWidth =
			std::max(Prepared.SceneWidth, graph::ScaledExtent(Prepared.TargetWidth, viewScale));
		Prepared.TargetHeight =
			std::max(Prepared.SceneHeight, graph::ScaledExtent(Prepared.TargetHeight, viewScale));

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
			if (Prepared.Offscreen) {
				depthReady = State->EnsureDepth(
					State->SlotAt(Input.TargetSlot).Depth,
					Prepared.TargetWidth,
					Prepared.TargetHeight,
					Prepared.Pipeline->Formats.Depth
				);
			} else {
				depthReady = State->EnsureDepth(
					State->WindowDepth,
					Prepared.TargetWidth,
					Prepared.TargetHeight,
					Prepared.Pipeline->Formats.Depth
				);
			}

			if (!depthReady) {
				Recording.EndIncompleteView();
				return false;
			}
		}
		return true;
	}

	void ViewPreparation::SnapCamera() {
		if (!Prepared.Pipeline->SnapsToPixels || Input.Source->Projection) return;
		const core::CFrame snapped =
			scene::SnapToPixels(Input.CameraFrame, Input.Camera, Prepared.SceneHeight);
		const core::Vector3 moved = snapped.Position - Input.CameraFrame.Position;
		Given.CameraFrame = snapped;
		for (core::Vector3 *position :
			 {&Given.VisibilityCameraFrame.Position,
			  &Given.Viewer.Position,
			  &Given.VisibilityViewer.Position})
			*position = *position + moved;
	}

	void ViewPreparation::TrimViewRows() {
		const auto offer = [this](ScratchTrim &trim, auto &...scratch) {
			trim.Begin(State->FrameCounter);
			(trim.Offer(scratch), ...);
		};
		offer(
			State->ViewRowTrim,
			State->Drawable,
			State->DrawableHidden,
			State->DrawableNearHidden,
			State->DoorwayTwins,
			State->DrawableTwinned,
			State->SceneInstanceRows,
			State->SceneJointFrames,
			State->SceneOrder,
			State->BlendedOrder,
			State->SceneSlotOfSource,
			State->DrawOrder,
			State->SlotMesh.Kept(),
			State->SlotTexture.Kept(),
			State->SlotContentOwner.Kept(),
			State->SlotShaderOwner.Kept(),
			State->SlotImageGraphWorld.Kept(),
			State->SlotImageGraphFallbackWorld.Kept(),
			State->SlotNormalMap.Kept(),
			State->SlotRoughnessMap.Kept(),
			State->SlotOcclusionMap.Kept(),
			State->SlotHeightMap.Kept(),
			State->SlotMetalnessMap.Kept(),
			State->SlotEmissiveMap.Kept(),
			State->SlotPackedPbrMap.Kept(),
			State->SlotSpecularFactor.Kept(),
			State->SlotTransmissionFactor.Kept(),
			State->SlotIndexOfRefraction.Kept(),
			State->SlotThickness.Kept(),
			State->SlotScatterMap.Kept(),
			State->SlotScatter.Kept(),
			State->SlotMaterialTexture0.Kept(),
			State->SlotMaterialValues.Kept(),
			State->SlotMaterialTexture1.Kept(),
			State->SlotPackedPbrChannels.Kept(),
			State->SlotResample.Kept(),
			State->SlotShadowDetail.Kept(),
			State->SlotBox,
			State->SlotTwoSided.Kept(),
			State->SlotCarries.Kept(),
			State->SlotShader.Kept(),
			State->SlotWetness,
			State->SlotTags.Kept(),
			State->SlotInstanceKey,
			State->SlotInstanceCurrent,
			State->SlotLod,
			State->PackedCameraOrder,
			State->CameraSlots,
			State->SlotJoins,
			State->SlotRuns,
			State->SlotStamps,
			State->MovedSlots,
			State->SlotsLeft
		);
		Impl::SceneSlot &slot = State->SlotAt(Input.TargetSlot);
		offer(
			slot.RowTrim,
			slot.InstanceIndices,
			slot.InstanceSources,
			slot.InstanceSourceOrder,
			slot.SourceOrdering.Blended,
			slot.SkinOffsets,
			slot.JointWords
		);
	}

	void ViewPreparation::SelectRows() {
		const View &source = *Input.Source;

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
		// A span that loses no row is borrowed instead of copied into a per-view
		// buffer, which is every frame but those while something is still loading.
		{
			ENGINE_PROFILE_CAT("classify/filter mesh rows", core::ProfileCategory::Render);
			Impl::RowFilter &filter = State->FilteredRows;
			const std::span<const scene::DrawInstance> all = Prepared.Instances;
			const auto meshHeld = [this, &source](const scene::DrawInstance &row) {
				return State->Meshes.Has(
					row.Mesh,
					State->ViewMeshOwner(
						row.Mesh,
						source.ContentOwnerOf(row.SourceWorld),
						row.SourceWorld.IsValid() ? row.SourceWorld : source.WorldName
					)
				);
			};
			const uint64_t key = RowFilterKey(source, source.InstanceRevision, State->Meshes.Edition());
			const bool kept = key != 0 && key == filter.Key && filter.Rows == all.data() &&
							  filter.Count == all.size() &&
							  (filter.Complete || std::ranges::equal(filter.HiddenOf, source.EyeHiddenRows));
			Prepared.Written = {};
			if (source.Written != nullptr && source.Written->TellsPlaces(source.InstanceRevision)) {
				Prepared.Written = *source.Written;
				Prepared.Written.From = RowFilterKey(source, source.Written->From, State->Meshes.Edition());
				Prepared.Written.To = key;
			}
			if (!kept) {
				// Where all rows stayed, only a written one can be a row that does not.
				const bool told = Prepared.Written.TellsPlaces(key) && Prepared.Written.From == filter.Key &&
								  filter.Count == Prepared.Written.RowsBefore(all.size()) && filter.Complete;
				filter.Rows = all.data();
				filter.Count = all.size();
				filter.Key = key;
				ENGINE_DELTA_ROWS(
					"render.view.rows.filter",
					told ? Prepared.Written.Listed().size() : all.size(),
					Prepared.Written.Listed().size()
				);
				uint8_t found = 0;
				if (told) {
					for (const uint32_t row : Prepared.Written.Listed())
						if (row < all.size()) found |= InspectDrawable(all.subspan(row, 1), meshHeld);
				} else
					found = InspectDrawable(all, meshHeld);
				filter.Complete = (found & ROWS_MISS_MESH) == 0;
				// Of rows that nobody looked at again, one may still have a distance.
				filter.Hiders = (told && filter.Hiders) || (found & ROWS_HIDE_AFAR) != 0;
				filter.HiddenOf.assign(source.EyeHiddenRows.begin(), source.EyeHiddenRows.end());
				filter.Hidden.clear();
				if (filter.Complete) {
					State->Drawable.clear();
				} else {
					scene::KeepLoaded(
						all,
						HeldMeshes(meshHeld),
						State->Drawable,
						source.EyeHiddenRows,
						source.EyeHiddenRows.empty() ? nullptr : &filter.Hidden
					);
				}
			}
			Prepared.InstanceRevision = key;
			if (filter.Complete) {
				// No row was removed, so source indices remain the drawable indices.
				State->DrawableHidden.assign(source.EyeHiddenRows.begin(), source.EyeHiddenRows.end());
			} else {
				// A list that rows were left out of is not the one a writer speaks of.
				if (key != 0) Prepared.InstanceRevision = scene::MixSignature(key, 0x4C656674);
				Prepared.Instances = State->Drawable;
				// The written rows are named by their places in the whole list.
				Prepared.Written = {};
				State->DrawableHidden.assign(filter.Hidden.begin(), filter.Hidden.end());
			}

			// Hide distances are per view: each view measures from its own eye.
			if (filter.Hiders) {
				ENGINE_PROFILE_CAT("hide by distance", core::ProfileCategory::Render);
				const scene::Viewer afar = Input.VisibilityViewer.Afar();
				scene::NearRows &near = State->DrawableNear;
				const bool told = Prepared.Written.Names(key);
				Prepared.InstanceRevision = near.Read(
					Prepared.Instances,
					Prepared.InstanceRevision,
					afar.Position,
					afar.DistanceScale(),
					told ? Prepared.Written.From : 0,
					told ? Prepared.Written.Listed() : std::span<const uint32_t>{}
				);
				near.Carry(State->DrawableHidden, State->DrawableNearHidden);
				State->DrawableHidden.swap(State->DrawableNearHidden);
				Prepared.Instances = near.Rows();
				// The written ones by the places they have now.
				Prepared.Written = {};
				Prepared.Written.From = near.From();
				Prepared.Written.To = Prepared.InstanceRevision;
				Prepared.Written.Replaced = near.Replaced();
				Prepared.Written.Had = static_cast<uint32_t>(near.Had());
				for (const uint32_t row : near.Written())
					Prepared.Written.Add(row);
			} else
				State->DrawableNear.Clear();
		}

		State->DrawableTwinned.clear();
		// Before `AddBodies`, whose rows must stay last.
		if (State->WormholeCount != 0) {
			ENGINE_PROFILE_CAT("doorway twins", core::ProfileCategory::Portals);
			State->DoorwayTwins.clear();
			AppendDoorwayTwins(
				Prepared.Instances,
				std::span(State->Wormholes).first(std::min(State->WormholeCount, State->Wormholes.size())),
				std::span(State->WormholeRiders)
					.first(std::min(State->WormholeRiderCount, State->WormholeRiders.size())),
				State->DoorwayTwins
			);
			if (!State->DoorwayTwins.empty()) {
				State->DrawableTwinned.assign(Prepared.Instances.begin(), Prepared.Instances.end());
				State->DrawableTwinned.insert(
					State->DrawableTwinned.end(), State->DoorwayTwins.begin(), State->DoorwayTwins.end()
				);
				Prepared.Instances = State->DrawableTwinned;
				Prepared.InstanceRevision = 0;
			}
		}

		bool groupsChanged = false, bodiesChanged = false;
		Prepared.Instances = AddGroups(
			*State,
			source,
			Prepared.Instances,
			Input.TargetSlot,
			groupsChanged,
			Prepared.InstanceRevision,
			Prepared.Written
		);
		Prepared.Instances = AddBodies(
			*State,
			source,
			Prepared.Instances,
			Input.TargetSlot,
			bodiesChanged,
			Prepared.InstanceRevision,
			Prepared.Written
		);
		Prepared.Damage.Objects = Prepared.Damage.Objects || groupsChanged || bodiesChanged;
	}

	bool ViewPreparation::AcceptSurfaces() {
		ENGINE_PROFILE_CAT("accept surfaces", core::ProfileCategory::Portals);
		const core::CFrame &behaviourFrame = Input.VisibilityCameraFrame;
		const View &source = *Input.Source;

		// **Every surface camera's view, resolved before any pass runs.** The
		// accepted views are gathered here rather than filtered at each use, so
		// the passes that draw mirrors iterate the same list and cannot disagree
		// about which indices are live. A duplicate index is the one case worth
		// refusing outright: two views writing one texture would race for it and
		// neither would be the frame the screen then samples.
		Prepared.AcceptedCount = 0;

		// **This viewport's surfaces, and not the renderer's.** A reflection is
		// of the viewer, so a world drawn from two panels wants two images per
		// pane. Resolved once here and read everywhere below, so no pass can
		// reach the wrong bank. See `Impl::SurfaceBanks`.
		Prepared.Bank = &State->SurfacesAt(Input.TargetSlot, Prepared.Pipeline->Formats.Surface);
		Impl::SurfaceBank &bank = *Prepared.Bank;

		// The default recursion depth of the shared capture tree; an explicit
		// view budget replaces it.
		Prepared.CaptureLevels = Input.Source != nullptr && Input.Source->SurfaceBudget
									 ? std::min(Input.Source->SurfaceBudget->Depth, MAX_PORTAL_DEPTH)
									 : DEFAULT_CAPTURE_DEPTH;

		// A pipeline with no capture node draws no mirror pictures, so its panes
		// show as plain glass and no surface is accepted.
		// The same for a view that refuses reflections, whose capture node still brings in
		// what portals show.
		CaptureSurfaces = Recording.GraphEnabled(core::Name("surface-capture"));
		const std::span<const SurfaceView> mirrors = Prepared.Refuses(scene::RenderFeature::Reflections)
														 ? std::span<const SurfaceView>{}
														 : Input.Surfaces;
		for (const SurfaceView &view : mirrors) {
			if (view.Index < 0 || static_cast<size_t>(view.Index) >= scene::MAX_SURFACES) {
				ENGINE_WARN(
					"surface camera index {} is outside 0..{}, so it renders nothing",
					view.Index,
					scene::MAX_SURFACES - 1
				);
				continue;
			}

			const auto index = static_cast<size_t>(view.Index);
			if (Prepared.Claimed[index]) {
				ENGINE_WARN("two surface cameras claim index {}; the second is ignored", view.Index);
				continue;
			}

			Prepared.Claimed[index] = true;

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

			Prepared.Accepted[Prepared.AcceptedCount++] = entry;
		}

		const float cameraAspect = CameraAspect();
		Prepared.Matrices = source.Projection
								? scene::ResolveSurfaceCamera(Input.CameraFrame, *source.Projection)
								: scene::ResolveCamera(Input.CameraFrame, Prepared.DrawCamera, cameraAspect);
		Prepared.BehaviourMatrices = behaviourFrame.FuzzyEq(Input.CameraFrame, 0.0f) ? Prepared.Matrices
									 : source.Projection
										 ? scene::ResolveSurfaceCamera(behaviourFrame, *source.Projection)
										 : scene::ResolveCamera(behaviourFrame, Input.Camera, cameraAspect);
		Prepared.CameraEye = {
			behaviourFrame.Position.X, behaviourFrame.Position.Y, behaviourFrame.Position.Z, 1
		};
		Prepared.SkyViewProjection = Prepared.Matrices.ViewProjection;
		if (Input.Viewer.Back > 0.0f) {
			scene::Camera lens = Prepared.DrawCamera;
			lens.Projection = scene::CameraProjection::Perspective;
			Prepared.SkyViewProjection =
				scene::ResolveCamera(Input.CameraFrame, lens, cameraAspect).ViewProjection;
		}
		State->ActiveDataCaptureSource.ProjectionAvailable = true;
		State->ActiveDataCaptureSource.Width = Prepared.OutputWidth;
		State->ActiveDataCaptureSource.Height = Prepared.OutputHeight;
		for (glm::length_t column = 0; column < 4; ++column)
			for (glm::length_t row = 0; row < 4; ++row)
				State->ActiveDataCaptureSource.Projection[column * 4 + row] =
					Prepared.Matrices.Projection[column][row];
		if (State->DataCaptureSources.size() <= Input.TargetSlot) {
			State->DataCaptureSources.resize(Input.TargetSlot + 1);
		}
		State->DataCaptureSources[Input.TargetSlot] = State->ActiveDataCaptureSource;
		JitterCamera();
		if (CaptureSurfaces) {
			// What the frame's document says of the pictures this view needs: a view
			// with a capture budget is drawn for a portal.
			const graph::RecursionSettings &stated = Prepared.Pipeline->Recursion[static_cast<size_t>(
				source.SurfaceBudget ? graph::RecursionSource::Portal : graph::RecursionSource::Mirror
			)];
			const uint32_t bounces = stated.Depth != 0 ? stated.Depth : State->SurfaceBounces;
			const auto budget = source.SurfaceBudget.value_or(
				View::SurfaceCaptureBudget{
					std::max(Prepared.CaptureLevels, std::max(1u, bounces)), UINT64_MAX
				}
			);
			Prepared.CaptureLevels = budget.Depth;
			// An explicit capture budget owns the whole path unless the document
			// stops it sooner. Otherwise the authored mirror count must not inherit
			// the default capture depth.
			const uint32_t levels = source.SurfaceBudget ? stated.Depth : bounces;
			MirrorDepth = levels == 0 ? MAX_CAPTURE_DEPTH : levels;
			CaptureScale = stated.Scale;
			CapturePixels = stated.Pixels;
			const uint64_t capturePixels = budget.Pixels;
			// What each root slot holds now, so a mirror's screen-sized capture
			// keeps its size inside the hysteresis band instead of reallocating.
			// Only as far as the last slot a mirror here names: the plan asks for no other.
			std::array<uint32_t, scene::MAX_SURFACES> heldExtents;
			size_t heldCount = 0;
			for (size_t index = 0; index < Prepared.AcceptedCount; ++index)
				heldCount = std::max(heldCount, Prepared.Accepted[index].Index + 1);
			for (size_t slot = 0; slot < heldCount; ++slot) {
				heldExtents[slot] = std::max(bank.Surfaces[slot].Width, bank.Surfaces[slot].Height);
			}
			const SurfaceCaptureRequest keyedCaptureRequest{
				.Mirrors = mirrors,
				.Frame = behaviourFrame,
				.Projection = Prepared.BehaviourMatrices.Projection,
				.PixelBudget = capturePixels,
				.Width = Prepared.OutputWidth,
				.Height = Prepared.OutputHeight,
				.Depth = budget.Depth,
				.MirrorDepth = MirrorDepth,
				.RootLimit = State->SurfaceLimit,
				.Held = std::span<const uint32_t>(heldExtents).first(heldCount),
				.Scale = CaptureScale,
				.PixelGoal = CapturePixels,
			};
			const uint64_t captureSignature = SurfaceCaptureSignature(keyedCaptureRequest);
			if (bank.CaptureCache.NeedsRefresh(captureSignature)) {
				Result.SurfaceCapturePlanWrite = true;
				SurfaceCaptureStatus captureStatus;
				{
					ENGINE_PROFILE_CAT("plan surface captures", core::ProfileCategory::Portals);
					captureStatus = PlanSurfaceCaptures(keyedCaptureRequest, bank.CapturePlan);
				}
				if (captureStatus == SurfaceCaptureStatus::Invalid) {
					Recording.EndIncompleteView();
					return false;
				}
				Result.SurfaceBudgetExceeded = captureStatus == SurfaceCaptureStatus::BudgetExceeded;
				bank.CaptureCache.Commit(captureSignature, Result.SurfaceBudgetExceeded);
			} else {
				Result.SurfaceBudgetExceeded = bank.CaptureCache.BudgetExceeded;
			}
		}
		return true;
	}

	std::span<const uint32_t> ViewPreparation::RowsObserved() {
		Impl::ObservedRowList &kept = State->ObservedRows;
		const std::span<const scene::DrawInstance> rows = Prepared.Instances;
		const core::Name world = Input.Source->WorldName;
		if (Prepared.InstanceRevision != 0 && kept.Revision == Prepared.InstanceRevision &&
			kept.Rows == rows.data() && kept.Count == rows.size() && kept.World == world)
			return kept.Observed;
		kept.Rows = rows.data();
		kept.Count = rows.size();
		kept.Revision = Prepared.InstanceRevision;
		kept.World = world;
		constexpr size_t GRAIN = 4096;
		const size_t ranges = (rows.size() + GRAIN - 1) / GRAIN;
		if (kept.Ranges.size() < ranges) kept.Ranges.resize(ranges);
		static_assert(MAX_VISIBILITY_OBSERVATIONS <= std::numeric_limits<int16_t>::max());
		kept.Places.resize(rows.size());
		parallel::Jobs::For(
			ranges, 1, [&, &seen = std::as_const(State->VisibilityWorking)](size_t first, size_t last) {
				for (size_t range = first; range < last; range++) {
					std::vector<uint32_t> &found = kept.Ranges[range];
					found.clear();
					const size_t end = std::min(rows.size(), (range + 1) * GRAIN);
					for (size_t row = range * GRAIN; row < end; row++) {
						const int32_t place = seen.PlaceOf(rows[row]);
						kept.Places[row] = static_cast<int16_t>(place);
						if (place >= 0) found.push_back(static_cast<uint32_t>(row));
					}
				}
			}
		);
		kept.Observed.clear();
		for (const std::vector<uint32_t> &found : std::span(kept.Ranges).first(ranges))
			kept.Observed.insert(kept.Observed.end(), found.begin(), found.end());
		return kept.Observed;
	}

	core::AABB ViewPreparation::RunEntityNodes() {
		const core::CFrame &behaviourFrame = Input.VisibilityCameraFrame;
		const View &source = *Input.Source;
		core::AABB worldBounds;
		bool worldBoundsReady = false;

		graph::EntityFlow &entityFlow = State->GraphEntities;
		graph::Viewpoints &viewpoints = State->GraphViewpoints;
		entityFlow.Clear();
		viewpoints.Clear();
		graph::Viewpoint fallbackViewpoint;
		fallbackViewpoint.Frame = behaviourFrame;
		fallbackViewpoint.Lens = Input.Camera;
		fallbackViewpoint.Projection = Prepared.BehaviourMatrices.ViewProjection;
		fallbackViewpoint.Fitted = true;
		// The picture as it is shown. A label picture keeps every thing it names, however small.
		if (source.ObjectLabels.empty())
			fallbackViewpoint.Height = static_cast<float>(Prepared.UpscaledHeight);

		Prepared.OpaqueCount = 0;
		core::Name orderedEntities;
		bool drawnInOrder = false;
		const bool profileCpuNodes = State->Recorder.Recording();
		{
			ENGINE_PROFILE_CAT("observe scene visibility", core::ProfileCategory::Render);
			// The tables hold a few thousand entities; past that an observation
			// finds or drops a row without changing the record.
			if (!State->VisibilityWorking.Begin(
					State->FrameCounter,
					Input.TargetSlot,
					Input.Source->WorldName,
					Prepared.Instances,
					Prepared.InstanceRevision
				))
				for (const scene::DrawInstance &instance : Prepared.Instances) {
					if (State->VisibilityWorking.Saturated()) break;
					State->VisibilityWorking.Observe(instance);
				}
		}
		(void)RowsObserved();
		graph::RowsWritten written;
		if (Prepared.Written.Names(Prepared.InstanceRevision))
			written = {
				Prepared.Written.From,
				Prepared.Written.Listed(),
				Prepared.Written.RowsBefore(Prepared.Instances.size())
			};
		const bool looks = Prepared.Written.TellsPlaces(Prepared.InstanceRevision);
		Facts = State->SlotAt(Input.TargetSlot)
					.Facts.Read(
						Prepared.Instances,
						Prepared.InstanceRevision,
						looks ? Prepared.Written.From : 0,
						Prepared.Written.Listed(),
						Prepared.Written.Moved
					);
		scene::RowRanks &ranks = State->SlotAt(Input.TargetSlot).Ranks;
		ranks.Read(
			Prepared.Instances,
			Prepared.InstanceRevision,
			looks ? Prepared.Written.From : 0,
			Prepared.Written.Listed(),
			Facts
		);

		// **The whole CPU half of the pipeline.** Frustum culling, distance
		// culling, tag filtering and the draw-order sort all run here, before a
		// single GPU call, and every one of them walks the draw list.
		{
			ENGINE_PROFILE_CAT("entity nodes", core::ProfileCategory::Render);
			Impl::SceneSlot &slot = State->SlotAt(Input.TargetSlot);
			const uint64_t calls = slot.Bounds.Calls();
			for (const graph::NodeId id : Prepared.Pipeline->EntityNodes) {
				const graph::Node *node = Prepared.Pipeline->Graph.Find(id);
				if (node == nullptr) {
					continue;
				}
				std::span<const uint32_t> frustumInput;
				bool frustumWhole = false;
				if (node->Kind == core::Name("cull-frustum")) {
					for (const graph::ResourceId resource : node->Reads) {
						const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
						if (desc != nullptr && desc->Kind == graph::ResourceKind::Entities) {
							frustumInput = entityFlow.Get(desc->Name);
							frustumWhole = entityFlow.IsWholeDrawList(desc->Name);
							break;
						}
					}
				}
				const auto started = profileCpuNodes ? std::chrono::steady_clock::now()
													 : std::chrono::steady_clock::time_point{};
				const graph::EntityNodeRun run = graph::RunEntityNode(
					Prepared.Pipeline->Graph,
					*node,
					Prepared.Instances,
					fallbackViewpoint,
					CameraAspect(),
					entityFlow,
					viewpoints,
					&State->SlotAt(Input.TargetSlot).Bounds,
					Prepared.InstanceRevision,
					Facts,
					&written,
					&ranks
				);
				if (!run.Handled) {
					continue;
				}
				if (frustumWhole && run.Output.IsValid()) {
					const std::span<const uint32_t> survivors = entityFlow.Get(run.Output);
					// Both ascend, and the next one asked after is seldom far.
					size_t survivor = 0;
					for (const uint32_t row : RowsObserved()) {
						survivor = FirstFrom(survivors, survivor, row);
						if (survivor == survivors.size() || survivors[survivor] != row)
							State->VisibilityWorking.FrustumCulled(State->ObservedRows.Places[row]);
					}
				} else if (!frustumInput.empty() && run.Output.IsValid()) {
					const std::span<const uint32_t> survivors = entityFlow.Get(run.Output);
					size_t survivor = 0;
					for (const uint32_t candidate : frustumInput) {
						if (survivor < survivors.size() && survivors[survivor] == candidate) {
							survivor++;
							continue;
						}
						State->VisibilityWorking.FrustumCulled(State->ObservedRows.PlaceOf(candidate));
					}
				}
				if (run.BoundedAll) {
					worldBounds = run.Bounds;
					worldBoundsReady = true;
					RowBoxes = State->SlotAt(Input.TargetSlot).Bounds.Boxes();
				}
				if (run.Ordered) {
					Prepared.OpaqueCount = run.Opaque;
					orderedEntities = run.Output;
					drawnInOrder = true;
				}
				if (profileCpuNodes) {
					Live.CpuNodeWall[node->Name.Id()] +=
						std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started)
							.count();
				}
			}
			if (slot.Bounds.Calls() != calls) {
				slot.BoundsOf = Prepared.Instances;
				slot.BoundsFrame = State->FrameCounter;
			}
		}
		if (!worldBoundsReady) {
			worldBounds = graph::BoundsOfAll(Prepared.Instances);
		}

		const std::span<const uint32_t> ordered = entityFlow.Get(orderedEntities);
		{
			// The caller or Drawable retains the source; copy only its camera order.
			ENGINE_PROFILE_CAT("copy draw lists", core::ProfileCategory::Render);
			State->VisibleInstances = Prepared.Instances;
			State->DrawOrder.assign(ordered.begin(), ordered.end());
			// A graph without an ordering draws what its last filter leaves.
			if (!drawnInOrder) ranks.Sort(State->DrawOrder);
		}
		if (!source.ObjectLabels.empty()) {
			ENGINE_PROFILE_CAT("order by label", core::ProfileCategory::Render);
			ENGINE_DELTA("render.view.order.label");
			const size_t opaque = std::min<size_t>(Prepared.OpaqueCount, State->DrawOrder.size());
			scene::OrderByLabel(
				State->VisibleInstances, std::span<uint32_t>(State->DrawOrder.data(), opaque)
			);
		}
		if (source.EyeRig != 0 || !source.EyeHiddenRows.empty()) {
			ENGINE_PROFILE_CAT("eye body selection", core::ProfileCategory::Portals);
			ENGINE_DELTA("render.view.eyebody.drop");
			size_t kept = 0, opaqueKept = 0;
			for (size_t index = 0; index < State->DrawOrder.size(); ++index) {
				const uint32_t rowIndex = State->DrawOrder[index];
				if (rowIndex >= Prepared.Instances.size()) continue;
				const auto &row = Prepared.Instances[rowIndex];
				if (std::binary_search(State->DrawableHidden.begin(), State->DrawableHidden.end(), rowIndex))
					continue;
				if (IsEyeBody(source, row)) continue;
				State->DrawOrder[kept++] = rowIndex;
				opaqueKept += index < Prepared.OpaqueCount;
			}
			State->DrawOrder.resize(kept);
			Prepared.OpaqueCount = opaqueKept;
		}
		{
			ENGINE_PROFILE_CAT("choose part impostors", core::ProfileCategory::Render);
			ChoosePartImpostors();
		}
		Prepared.InstanceCount = static_cast<uint32_t>(State->DrawOrder.size());
		return worldBounds;
	}

	float ViewPreparation::AimFocus() {
		Prepared.Focus = Input.CameraFrame.Position;
		const std::optional<core::Vector3> ground = AimAtGround();
		if (!(Input.Viewer.Back > 0.0f)) return 0.0f;
		// A camera with parallel rays may stand any distance from what it shows, so
		// follow the middle ray to where it crosses the world.
		const glm::mat4 inverse = glm::inverse(Prepared.Matrices.ViewProjection);
		const core::Vector3 along = core::Vector3{inverse[2].x, inverse[2].y, inverse[2].z}.Unit();
		const core::Vector3 from = Input.Viewer.Position + along * Input.Viewer.Back;
		const core::AABB &world = Prepared.DirectionalShadowBounds;
		float enter = 0.0f, leave = std::numeric_limits<float>::max();
		const auto clip = [&](float at, float step, float low, float high) {
			if (std::abs(step) < 1e-6f) {
				if (at < low || at > high) leave = -1.0f;
				return;
			}
			const float first = (low - at) / step, second = (high - at) / step;
			enter = std::max(enter, std::min(first, second));
			leave = std::min(leave, std::max(first, second));
		};
		clip(from.X, along.X, world.Minimum.X, world.Maximum.X);
		clip(from.Y, along.Y, world.Minimum.Y, world.Maximum.Y);
		clip(from.Z, along.Z, world.Minimum.Z, world.Maximum.Z);
		const glm::mat4 &lens = Prepared.Matrices.Projection;
		const float corner = glm::length(1.0f / glm::vec2(lens[0][0], lens[1][1]));
		if (ground) {
			Prepared.Focus = *ground;
			// The land goes on to the picture's edges, further off the lower one looks.
			return corner / std::max(std::abs(along.Y), 0.1f);
		}
		if (!(leave > enter)) return corner;
		Prepared.Focus = from + along * ((enter + leave) * 0.5f);
		return corner + (leave - enter) * 0.5f;
	}

	void ViewPreparation::FitSunShadow(const core::AABB &worldBounds) {
		ENGINE_PROFILE_CAT("fit sun shadow", core::ProfileCategory::Render);
		const View &source = *Input.Source;

		Prepared.DirectionalShadowBounds = worldBounds;
		Prepared.RowsBounds = worldBounds;
		const bool shadowed = Recording.GraphEnabled(core::Name("shadow"));
		if (shadowed && (source.EyeRig != 0 || !source.EyeHiddenRows.empty())) {
			// The first-person body does not draw or cast in its own view. Keeping
			// it in the fitted domain still moves the shadow raster with the eye,
			// which is visible as fast crawling in an otherwise static world.
			ENGINE_PROFILE_CAT("bound casters without the eye's body", core::ProfileCategory::Render);
			bool haveCaster = false;
			const bool boxed = RowBoxes.size() == Prepared.Instances.size();
			auto hidden = State->DrawableHidden.begin();
			for (size_t index = 0; index < Prepared.Instances.size(); ++index) {
				// The hidden rows are listed in order.
				while (hidden != State->DrawableHidden.end() && *hidden < index)
					++hidden;
				if ((hidden != State->DrawableHidden.end() && *hidden == index) ||
					IsEyeBody(source, Prepared.Instances[index]))
					continue;
				const core::AABB bounds =
					boxed ? RowBoxes[index] : graph::BoundsOf(Prepared.Instances[index]);
				Prepared.DirectionalShadowBounds =
					haveCaster ? Prepared.DirectionalShadowBounds.Union(bounds) : bounds;
				haveCaster = true;
			}
		}
		const float seen = AimFocus();
		// Further off rays shade what they light.
		scene::SunShadowSettings shade = State->SunShade;
		shade.Distance *= QualityScalesOf(State->Quality).Shadows;
		shade.FineDistance *= QualityScalesOf(State->Quality).FineShadows;
		shade = scene::ClampedSunShadows(shade);
		const float cast = shade.Distance;
		Prepared.PlantsCast =
			Prepared.Pipeline->Upscale.SunTraced ? std::min(cast, FOLIAGE_SHADOW_REACH) : cast;
		const core::AABB parts = Prepared.DirectionalShadowBounds;
		const SunPlace here{Prepared.Focus, Input.VisibilityViewer.Position, Prepared.GroundEye};
		Prepared.FarPlace = here;
		if (shadowed) {
			FitFoliageShadow(Prepared.DirectionalShadowBounds, here);
			FitTerrainShadow(Prepared.DirectionalShadowBounds, here);
		}
		// **Fitted to the whole draw list, not to what survived culling.** A
		// caster outside the camera's frustum still shadows into it, so the
		// light has to see everything - and fitting to the culled set is the
		// classic version of this bug: shadows that vanish as their casters
		// leave the screen. That is why `worldBounds` is the union over
		// every row and not over those in the draw order.
		//
		// The graph cull only changes what the view draws. Shadows still fit the
		// whole world so an off-screen caster cannot disappear from the map.
		const core::Vector3 sun{State->Sun.x, State->Sun.y, State->Sun.z};
		Prepared.LightViewProjection = graph::FitDirectionalLight(
			Prepared.DirectionalShadowBounds, sun, SHADOW_RESOLUTION, graph::DIRECTIONAL_SHADOW_SIZES
		);
		Prepared.FarLightViewProjection = Prepared.LightViewProjection;
		Prepared.SunCascade = false;
		Prepared.SunMiddle = false;
		Prepared.SunOuter = false;
		static_assert(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION == SHADOW_RESOLUTION);

		// Focuses the fit on the eye in a large world: a near cascade around the
		// eye, with the whole-world fit as the far one.
		const core::AABB focus = graph::DirectionalShadowDomain(
			Prepared.DirectionalShadowBounds, Prepared.Focus, std::max(graph::DIRECTIONAL_SHADOW_REACH, seen)
		);
		if (focus.Minimum != Prepared.DirectionalShadowBounds.Minimum ||
			focus.Maximum != Prepared.DirectionalShadowBounds.Maximum) {
			Prepared.LightViewProjection = graph::FitDirectionalLight(focus, sun, SHADOW_RESOLUTION);
			Prepared.SunCascade = true;
			const core::AABB &world = Prepared.DirectionalShadowBounds;
			const core::AABB about =
				graph::DirectionalShadowDomain(world, SunWideStand(Prepared.Focus), SUN_MIDDLE_REACH);
			Prepared.SunMiddle = seen < SUN_MIDDLE_REACH * 0.5f &&
								 (about.Minimum != world.Minimum || about.Maximum != world.Maximum);
			if (Prepared.SunMiddle)
				Prepared.MiddleLightViewProjection =
					graph::FitDirectionalLight(about, sun, SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION);
			// In a wide world a texel of the far map is wider than a crown, so woods past the
			// middle map have one of their own.
			const float woods = Prepared.PlantsCast + SunPlantStep(Prepared.PlantsCast);
			Prepared.SunOuter = Prepared.SunMiddle && !source.Foliage.empty() &&
								Recording.GraphEnabled(core::Name("foliage")) &&
								Prepared.PlantsCast > SUN_MIDDLE_REACH &&
								world.Size().Magnitude() * 0.5f > SUN_OUTER_GAIN * woods;
			if (Prepared.SunOuter) {
				const float half = woods / std::sqrt(3.0f);
				const core::Vector3 stand = SunPlantStand(Prepared.Focus, Prepared.PlantsCast);
				Prepared.OuterLightViewProjection = graph::FitDirectionalLight(
					core::AABB::FromCentre(stand, {half, half, half}),
					sun,
					SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION
				);
				Prepared.MiddleOfOuterViewProjection = graph::FitDirectionalLight(
					graph::DirectionalShadowDomain(world, stand, SUN_MIDDLE_REACH),
					sun,
					SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION
				);
			}
		}

		// Close round the eye with small texels, unless rays shade what is seen there or the near
		// map of a small world is as fine by itself.
		const float fine = shade.FineDistance;
		Prepared.SunFine = false;
		if (shadowed && fine > 0.0f && !Prepared.SunTraced) {
			const float half = fine / std::sqrt(3.0f);
			Prepared.FineLightViewProjection = graph::FitDirectionalLight(
				core::AABB::FromCentre(Prepared.Focus, {half, half, half}), sun, SHADOW_RESOLUTION
			);
			Prepared.SunFine = SunTexel(Prepared.FineLightViewProjection, SHADOW_RESOLUTION) <
							   SunTexel(Prepared.LightViewProjection, SHADOW_RESOLUTION);
		}

		// One wide map at a time follows the eye.
		if (!shadowed || !Prepared.Damage.Scene || State->SunPicks == nullptr) return;
		const SunCasters::Scene scene{Input.World, Prepared.Pipeline, sun};
		const bool whole = !Prepared.SunMiddle || Prepared.CameraCut || IsCaptured();
		Prepared.FarPlace = State->SunPicks->PlaceFar(Input.TargetSlot, scene, here, whole);
		if (!Prepared.FarPlace.StepsFrom(here)) return;
		core::AABB far = parts;
		FitFoliageShadow(far, Prepared.FarPlace);
		FitTerrainShadow(far, Prepared.FarPlace);
		Prepared.FarLightViewProjection =
			graph::FitDirectionalLight(far, sun, SHADOW_RESOLUTION, graph::DIRECTIONAL_SHADOW_SIZES);
	}

	bool ViewPreparation::IsCaptured() const {
		return !State->CapturePath.empty() || !State->WindowCapturePath.empty() ||
			   std::ranges::any_of(State->SceneCaptures, [&](const auto &capture) {
				   return capture.Result.Token != 0 && !capture.Complete &&
						  (capture.Request.ViewSlot == Renderer::ANY_VIEWPORT ||
						   capture.Request.ViewSlot == Input.TargetSlot);
			   });
	}

	void ViewPreparation::PartitionCameraRows() {
		Prepared.TransparentCount = Prepared.InstanceCount - static_cast<uint32_t>(Prepared.OpaqueCount);
		// **Surface instances moved to the back of the opaque head**, so the
		// camera range is three contiguous runs - plain opaque, then mirrors,
		// then transparent - and each is one draw with one `first_instance`.
		// Whether an instance samples the surface is per instance and the
		// uniform that says so is per draw, so the alternative is a branch on
		// data the fragment shader does not have.
		//
		// Stable, for the reason the ordering itself is: an opaque scene with no
		// mirrors must come out of this exactly as it went in.
		Prepared.SurfaceInCamera = 0;
		if (Prepared.OpaqueCount > 0) {
			ENGINE_PROFILE_CAT("partition surfaces", core::ProfileCategory::Portals);

			// **`scene::PartitionSurfaces`, not a fourth copy of it.** The
			// comment forty lines down insists the mirror partition lives in
			// `scene` "where a headless suite can get at them" - and this file
			// had two hand-rolled copies of it, which is what that sentence
			// exists to prevent. They are one function now, and it is the tested
			// one.
			Prepared.SurfaceInCamera = static_cast<uint32_t>(scene::PartitionSurfaces(
				State->VisibleInstances,
				std::span<uint32_t>(State->DrawOrder.data(), Prepared.OpaqueCount),
				Facts
			));
		}
		Prepared.PlainOpaque = static_cast<uint32_t>(Prepared.OpaqueCount) - Prepared.SurfaceInCamera;
		{
			ENGINE_PROFILE_CAT("group looks", core::ProfileCategory::Render);
			const std::span<uint32_t> plain(State->DrawOrder.data(), Prepared.PlainOpaque);
			static thread_local std::vector<uint32_t> came;
			if (core::DeltaProfile::IsEnabled()) came.assign(plain.begin(), plain.end());
			scene::GroupByLook(State->VisibleInstances, plain, State->Looks, Facts);
			if (core::DeltaProfile::IsEnabled() && came.size() == plain.size()) {
				size_t regrouped = 0;
				for (size_t at = 0; at < plain.size(); ++at)
					regrouped += plain[at] != came[at] ? 1 : 0;
				ENGINE_DELTA_ROWS("render.view.looks.group", plain.size(), regrouped);
			}
		}

		// **Grouped by index within that run, because each index owns a
		// texture.** The screen pass binds a sampler and pushes a projection per
		// surface, so what used to be one draw over "the mirrors" is one draw
		// per surface - and each has to be contiguous for that to be an offset
		// and a count rather than a per-instance branch.
		//
		// `scene::GroupSurfaces`, not a second copy of it: the scene range is
		// grouped by `OrderScene` using the same function, and two groupings
		// that disagreed would put a pane's reflection on another pane's pass.
		if (Prepared.SurfaceInCamera > 0) {
			ENGINE_PROFILE_CAT("group surfaces", core::ProfileCategory::Portals);
			scene::GroupSurfaces(
				State->VisibleInstances,
				std::span<uint32_t>(State->DrawOrder.data() + Prepared.PlainOpaque, Prepared.SurfaceInCamera),
				Prepared.PlainOpaque,
				true,
				Prepared.CameraRuns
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
		Prepared.TransparentSurfaces = 0;
		if (Prepared.TransparentCount > 0) {
			ENGINE_PROFILE_CAT("partition blended surfaces", core::ProfileCategory::Portals);

			Prepared.TransparentSurfaces = static_cast<uint32_t>(scene::PartitionSurfaces(
				State->VisibleInstances,
				std::span<uint32_t>(
					State->DrawOrder.data() + Prepared.OpaqueCount, Prepared.TransparentCount
				),
				Facts
			));
		}
		Prepared.PlainTransparent = Prepared.TransparentCount - Prepared.TransparentSurfaces;

		if (Prepared.TransparentSurfaces > 0) {
			ENGINE_PROFILE_CAT("group blended surfaces", core::ProfileCategory::Portals);
			scene::GroupSurfaces(
				State->VisibleInstances,
				std::span<uint32_t>(
					State->DrawOrder.data() + Prepared.OpaqueCount + Prepared.PlainTransparent,
					Prepared.TransparentSurfaces
				),
				static_cast<uint32_t>(Prepared.OpaqueCount) + Prepared.PlainTransparent,
				false,
				Prepared.CameraRuns
			);
		}
	}

	void ViewPreparation::ScheduleSurfaces() {
		const View &source = *Input.Source;
		Impl::SurfaceBank &bank = *Prepared.Bank;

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
		Prepared.AtlasCaptures =
			CaptureSurfaces && !ViewRecording::CaptureWeatherVisible(Owner.CurrentLighting()) &&
			!Recording.CaptureSkyFallback(Owner.CurrentLighting()) && State->EnsureCaptureClearPipeline();
		{
			ENGINE_PROFILE_CAT("ensure surfaces", core::ProfileCategory::Portals);

			for (size_t index = 0; CaptureSurfaces && index < Prepared.AcceptedCount; index++) {
				const AcceptedView &view = Prepared.Accepted[index];
				const uint16_t root = bank.CapturePlan.Roots[view.Index];
				if (root == NO_SURFACE_CAPTURE) continue;
				const auto &capture = bank.CapturePlan.Entries[root];
				// Slot 0 is the graph's `surface` image, which is read as a whole
				// texture, so it keeps one.
				const bool atlas = Prepared.AtlasCaptures && view.Index != 0 &&
								   std::max(capture.Width, capture.Height) <= CAPTURE_ATLAS_MAX_ROOT;
				if (State->EnsureSurface(
						Input.TargetSlot, view.Index, capture.Width, capture.Height, atlas
					)) {
					Prepared.Accepted[liveCount++] = view;
				}
			}
		}
		Prepared.AcceptedCount = liveCount;
		Result.SurfaceAllocations += State->SurfaceAllocationsThisFrame() - allocationsBefore;

		// **Ordered from the first surface camera when there is one.** The
		// blended sort is per view and there is only one scene range, so several
		// surfaces cannot each have the tail sorted for them - the first is the
		// one that gets it, and every other surface draws that order. Blended
		// geometry inside a reflection of a reflection is therefore sorted for
		// the wrong eye, which is a compositing error confined to the second
		// bounce and cheaper than an ordering pass per surface.
		const bool wantSurface = Prepared.AcceptedCount > 0;
		Prepared.SceneEye =
			wantSurface ? Prepared.Accepted[0].View->Frame.Position : Input.VisibilityViewer.Position;

		// **One signature shared by every surface, and that is not a shortcut.**
		// Each camera's matrix is in it because a surface pass draws the *other*
		// mirrors, projecting each one's texture with the camera that rendered
		// it - so a camera that moves changes how it appears inside every other
		// one. Every input to any surface is therefore an input to all of them,
		// and computing several separately would only be several chances for
		// them to disagree. What only some of them see is not in here: `ChooseSurfaces`
		// asks for that.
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
		Prepared.FrameSeconds = State->AnimationSeconds;

		Prepared.SurfaceSignature = 0;
		if (wantSurface) {
			ENGINE_PROFILE_CAT("surface signature", core::ProfileCategory::Portals);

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
			// `ChooseSurfaces` asks each mirror which of these it sees, and which of the rows.
			mirrorInputs.BesideRows = true;
			surfaceSource.Particles = {};
			surfaceSource.RibbonVertices = {};
			surfaceSource.RibbonRuns = {};
			surfaceSource.RibbonFaces = nullptr;
			surfaceSource.GpuParticles.reset();
			surfaceSource.WeatherParticles = {};
			Prepared.SurfaceSignature = ScenePresentationSignature(surfaceSource, mirrorInputs);
			Prepared.SurfaceSignature =
				scene::MixSignature(Prepared.SurfaceSignature, Prepared.ContentSignature);

			// **And how deep the mirrors are being drawn, which is an input to
			// every one of them.** A capture draws the *other* panes, so a level
			// added or taken away changes what is inside each picture as surely as
			// moving something does.
			Prepared.SurfaceSignature =
				scene::MixSignature(Prepared.SurfaceSignature, Prepared.CaptureLevels);
			Prepared.SurfaceSignature = scene::MixSignature(Prepared.SurfaceSignature, MirrorDepth);
			// A mirror is drawn under the policy of the view that looks into it.
			Prepared.SurfaceSignature =
				scene::MixSignature(Prepared.SurfaceSignature, Prepared.RefusedFeatures);
			Prepared.SurfaceSignature = MixFloat(Prepared.SurfaceSignature, CaptureScale);
			Prepared.SurfaceSignature = scene::MixSignature(Prepared.SurfaceSignature, CapturePixels);

			// Water moves with nothing else changing, so it counts where a capture sees it.
			const WaterSet *water =
				Recording.GraphEnabled(core::Name("water-surface")) ? Recording.WaterOf() : nullptr;
			if (water != nullptr &&
				std::ranges::any_of(bank.CapturePlan.Entries, [&](const SurfaceCaptureEntry &capture) {
					const WaterSight sight(
						capture.Matrices.ViewProjection,
						capture.Frame.Position,
						!HasEye(Prepared.Matrices.ViewProjection)
					);
					return std::ranges::any_of(water->Bodies, [&](const WaterDraw &draw) {
						return sight.Sees(draw.Bounds);
					});
				}))
				Prepared.SurfaceSignature = scene::MixSignature(Prepared.SurfaceSignature, water->Revision);

			for (size_t index = 0; index < Prepared.AcceptedCount; index++) {
				Prepared.SurfaceSignature =
					scene::MixSignature(Prepared.SurfaceSignature, Prepared.Accepted[index].Index);
				Prepared.SurfaceSignature =
					MixMatrix(Prepared.SurfaceSignature, Prepared.Accepted[index].ViewProjection);
				Prepared.SurfaceSignature =
					MixFloat(Prepared.SurfaceSignature, Prepared.Accepted[index].ImageOpacity);
			}
		}
	}

	namespace {
		// The particles, ribbons, world-space signs and changed parts of a view, as its mirrors
		// see them.
		class SurfaceStreams {
		  public:
			SurfaceStreams(
				const RendererAccess::Impl &state,
				const PreparedView &prepared,
				const ViewInput &input,
				const SurfaceCapturePlan &plan
			)
				: State(state), Source(*input.Source), Plan(plan) {
				// A field on the device has no bounds here, and what casts a shadow shows it in
				// pictures that it is not in itself.
				Everywhere =
					prepared.ParticleCount > 0 &&
					(Source.GpuParticles || !Source.WeatherParticles.empty() || state.HasMeshParticles(true));
				Particles = prepared.ParticleCount > 0;
				Ribbons = prepared.RibbonCount > 0;
				if (prepared.DrawInterface && input.GameInterfaceHook != nullptr)
					Interface = input.GameInterfaceHook;
			}

			// Whether there is anything that could be in a picture.
			bool Any() const {
				return Particles || Ribbons || Interface != nullptr;
			}

			// `AcceptedView::Streams` of the mirror in `slot`.
			uint64_t In(int16_t slot) {
				if (Everywhere) return AcceptedView::MOVING;
				if (!Any()) return 0;
				if (Interface != nullptr && !std::exchange(Asked, true))
					Signs = Interface->WorldContent(nullptr);
				if (!Signs) return AcceptedView::MOVING;
				if (!Particles && !Ribbons) return *Signs;
				Sights.clear();
				for (const uint16_t entry : CapturesOf(slot))
					Sights.push_back(
						graph::Frustum::FromViewProjection(Plan.Entries[entry].Matrices.ViewProjection)
					);
				if (Particles && State.ParticlesInSight(Sights)) return AcceptedView::MOVING;
				if (!Ribbons) return *Signs;
				const std::optional<uint64_t> ribbons = SeenRibbonsSignature(Source, Sights);
				if (!ribbons) return AcceptedView::MOVING;
				return *ribbons == 0 ? *Signs : scene::MixSignature(*Signs, *ribbons);
			}

			// Whether one of `changes` may show in the mirror in `slot`, or in a mirror in there.
			bool ShowsAny(int16_t slot, const RowChangeSight &changes) {
				if (changes.Empty()) return false;
				return std::ranges::any_of(CapturesOf(slot), [&](uint16_t entry) {
					const SurfaceCaptureEntry &capture = Plan.Entries[entry];
					return changes.ShowsIn(
						CaptureSight::Of(capture.Matrices.ViewProjection, capture.Width, capture.Height)
					);
				});
			}

		  private:
			// The captures of the mirror in `slot`, as places in the plan.
			std::span<const uint16_t> CapturesOf(int16_t slot) {
				const auto root = [&](uint16_t entry) { return Plan.Entries[entry].RootSlot; };
				if (ByRoot.size() != Plan.Entries.size()) {
					ByRoot.resize(Plan.Entries.size());
					std::iota(ByRoot.begin(), ByRoot.end(), uint16_t{0});
					std::ranges::stable_sort(ByRoot, {}, root);
				}
				return std::ranges::equal_range(ByRoot, slot, {}, root);
			}

			const RendererAccess::Impl &State;
			const View &Source;
			const SurfaceCapturePlan &Plan;
			FrameOverlayHook *Interface = nullptr;
			bool Everywhere = false;
			bool Particles = false;
			bool Ribbons = false;
			bool Asked = false;
			std::optional<uint64_t> Signs = 0;
			// The captures of the plan, those of one mirror together.
			std::vector<uint16_t> ByRoot;
			std::vector<graph::Frustum> Sights;
		};
	}

	std::array<std::pair<bool, const glm::mat4 *>, 4> ViewPreparation::FinerAndWiderSuns() const {
		return {{
			{Prepared.SunFine, &Prepared.FineLightViewProjection},
			{Prepared.SunMiddle, &Prepared.MiddleLightViewProjection},
			{Prepared.SunOuter, &Prepared.OuterLightViewProjection},
			{Prepared.SunCascade, &Prepared.FarLightViewProjection},
		}};
	}

	void ViewPreparation::NoteSunFall() {
		Impl::SceneSlot &slot = State->SlotAt(Input.TargetSlot);
		slot.SunShadows = Recording.GraphEnabled(core::Name("shadow"));
		slot.SunFall.reset();
		if (!Prepared.HaveShadow) return;
		float texel = SunTexel(Prepared.LightViewProjection, SHADOW_RESOLUTION);
		float reach = texel * float(SHADOW_RESOLUTION);
		for (const auto &[live, light] : FinerAndWiderSuns()) {
			if (!live) continue;
			const float wide = SunTexel(*light, SUN_CASCADE_RESOLUTION);
			texel = std::max(texel, wide);
			reach = std::max(reach, wide * float(SUN_CASCADE_RESOLUTION));
		}
		// What `SunTexelsBlended` and `SunReceiver` look aside at most, and a texel of the caster.
		constexpr float SHADOW_TEXELS_ASIDE = 5.0f;
		const View &source = *Input.Source;
		// The maps are as deep as they are wide, and nothing below them lies in shadow.
		slot.SunFall = RowChangeSight::SunFall{
			core::Vector3{State->Sun.x, State->Sun.y, State->Sun.z}.Unit(),
			SHADOW_TEXELS_ASIDE * texel,
			reach,
			std::nullopt
		};
		if (source.Terrain == nullptr && source.Foliage.empty() && source.Groups.empty() &&
			source.Bodies.empty() && Prepared.RibbonCount == 0 && Recording.WaterOf() == nullptr)
			slot.SunFall->Ground = Prepared.RowsBounds;
	}

	void ViewPreparation::FollowSurfaceRows() {
		uint64_t &signature = Prepared.SurfaceSignature;
		signature = scene::MixSignature(signature, Prepared.HaveShadow);
		if (Prepared.HaveShadow) {
			// Every row that casts moves the shadows a little when the maps are fitted anew.
			signature = MixMatrix(signature, Prepared.LightViewProjection);
			for (const auto &[live, light] : FinerAndWiderSuns()) {
				signature = scene::MixSignature(signature, live);
				if (live) signature = MixMatrix(signature, *light);
			}
		}
		// Clouds over a capture are lit by lamps whose shadows no box here holds, and a hole in
		// space shows what is elsewhere.
		const bool lampClouds =
			ViewRecording::CaptureWeatherVisible(Prepared.CurrentLighting) &&
			std::ranges::find(Prepared.SceneLightShadows, true) != Prepared.SceneLightShadows.end();
		Impl::SceneSlot &slot = State->SlotAt(Input.TargetSlot);
		slot.RowChanges.Follow(
			{State->SceneInstances,
			 State->SceneJointFrames,
			 Prepared.SceneRowChanges,
			 State->SceneInstances.data() == Prepared.Instances.data() && Prepared.InstanceRevision != 0,
			 slot.SunFall,
			 lampClouds || Prepared.CurrentLighting.WormholeCount > 0}
		);
	}

	void ViewPreparation::ChooseSurfaces() {
		if (Prepared.AcceptedCount == 0) return;
		ENGINE_PROFILE_CAT("choose surfaces", core::ProfileCategory::Portals);
		auto &bank = *Prepared.Bank;
		FollowSurfaceRows();
		const RowChangeSight &rows = State->SlotAt(Input.TargetSlot).RowChanges;
		const uint64_t sequence = Prepared.SceneRowChanges.Sequence;
		const core::CFrame &behaviourFrame = Input.VisibilityCameraFrame;
		SurfaceStreams streams(*State, Prepared, Input, bank.CapturePlan);

		// The sky is made after this, so a changed one is seen a frame later.
		const uint64_t sky = State->EnvironmentSignature(Live.Command, bank.Sky);
		for (size_t index = 0; index < Prepared.AcceptedCount; index++) {
			Impl::SurfaceSlotState &state = bank.Surfaces[Prepared.Accepted[index].Index];

			// **Written whether or not the surface renders.** The opacity is
			// what the *screen* pass composites the pane with and it changes
			// no texel of the texture, so a mirror faded by a script fades
			// this frame rather than on whichever later frame something else
			// happens to move.
			state.ImageOpacity = Prepared.Accepted[index].ImageOpacity;
			state.Effect = Prepared.Accepted[index].Effect;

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
			bool changed = !state.Ready || state.Signature != Prepared.SurfaceSignature || state.Sky != sky;
			// Asked in every frame, also of a mirror that is not due or not seen, so that a part
			// which has left again by then is not forgotten.
			if (changed || std::exchange(state.RowsSeen, sequence) + 1 != sequence)
				state.RowsStale = true;
			else if (!state.RowsStale)
				state.RowsStale = streams.ShowsAny(int16_t(Prepared.Accepted[index].Index), rows);
			state.RowsSeen = sequence;
			changed = changed || state.RowsStale;
			const bool due =
				DueToDraw(state.Drawn, Prepared.Accepted[index].View->FPS, Prepared.FrameSeconds);

			// **And the pane covered no pixels when last measured.**
			// A root capture is sampled by its own pane in this view and by
			// nothing else, so a pane the GPU saw hidden behind other
			// geometry may keep its old picture. `SkipOccludedCapture` holds
			// the wake-up rules that keep a pane from appearing late.
			const SurfaceView &shown = *Prepared.Accepted[index].View;
			const SurfaceSighting *sighting = State->SurfaceVisibility.Sighting(
				uint32_t(Input.TargetSlot), int16_t(Prepared.Accepted[index].Index)
			);
			const bool occluded = state.Ready && sighting != nullptr &&
								  SkipOccludedCapture(
									  *sighting,
									  State->FrameCounter,
									  Prepared.FrameSeconds - state.Drawn,
									  behaviourFrame,
									  shown.PaneCentre,
									  shown.PaneNormal
								  );

			// What moves by itself is asked last: a picture that is drawn anyway need not know
			// what is in it.
			AcceptedView &accepted = Prepared.Accepted[index];
			accepted.Streams = streams.Any() ? AcceptedView::MOVING : 0;
			if (!changed && due && !occluded) {
				accepted.Streams = streams.In(int16_t(accepted.Index));
				changed = accepted.Streams == AcceptedView::MOVING || accepted.Streams != state.Streams;
			}
			accepted.Refresh = changed && due && !occluded;
		}
	}

	// Lists the blended rows of an order by their ranks, as `OrderSubset` keeps rows that are
	// equally far away in the order it is given.
	static void KeepBlended(
		RendererAccess::Impl::SceneSlot::SourcePlan &kept,
		std::span<const uint32_t> order,
		const scene::RowRanks &ranks
	) {
		const auto blended = order.subspan(kept.Plan.Opaque);
		kept.Blended.assign(blended.begin(), blended.end());
		ranks.Sort(kept.Blended);
	}

	bool ViewPreparation::KeepWorldOrder() {
		Impl::SceneSlot &slot = State->SlotAt(Input.TargetSlot);
		Impl::SceneSlot::SourcePlan &kept = slot.SourceOrdering;
		const SceneRowWatch::Changes &changes = Prepared.SceneRowChanges;
		const size_t rows = State->SceneInstances.size();
		const size_t had = changes.Known ? changes.Had : rows;
		if (!kept.Ready || (!changes.Known && !changes.OnlyMoved) || changes.OrderOld ||
			slot.InstanceSourceOrder.size() != had)
			return false;
		// Only a capture and a doorway draw colours by this order, and the camera has a range of its
		// own. Of two solid faces in one plane they show the one that comes first, so for them each
		// row stands where its rank says and a change has all put in order. The shadow maps take
		// any order within a run.
		const bool drawn = Prepared.AcceptedCount > 0 || Prepared.CurrentLighting.WormholeCount > 0;
		if (drawn && (kept.Taken > 0 || !changes.OrderStands)) return false;
		// Rows that were taken to another run lie with no other of their look, which costs draws.
		if (kept.Taken > 0 && ++kept.Age >= SceneRowWatch::ORDER_FRAMES) return false;
		ENGINE_PROFILE_CAT("keep scene order", core::ProfileCategory::Render);
		if (State->SceneOrderTarget != Input.TargetSlot)
			State->SceneOrder.assign(slot.InstanceSourceOrder.begin(), slot.InstanceSourceOrder.end());
		State->SceneOrderTarget = Input.TargetSlot;
		// A row that moved, or gave its shader other values, stays where it is; anything else may
		// change its run or its look.
		if (!changes.OrderStands) {
			// Past so many it is no more work to put all in order.
			constexpr size_t MOST_KEPT = 256, SHARE = 16;
			kept.Taken += changes.Rows.size() + (had - std::min(had, rows));
			State->SceneOrderTarget = std::numeric_limits<size_t>::max();
			if (kept.Taken > std::max(MOST_KEPT, rows / SHARE) ||
				State->PackedMetadataTarget != Input.TargetSlot ||
				!scene::KeepSceneOrder(
					State->SceneInstances,
					changes.Rows,
					kept.Plan,
					State->SceneOrder,
					State->SceneSlotOfSource
				))
				return false;
			// arch-waiver delta-name: the list holds only rows that changed
			ENGINE_DELTA_ROWS("render.scene.order.keep", changes.Rows.size(), changes.Rows.size());
			kept.BlendedOld = true;
		}
		// While nobody draws the blended rows they stay where they are, and with them all that is
		// kept for each slot: a flight sorts and writes thousands of them again otherwise.
		if (drawn && kept.Plan.Transparent > 0 &&
			(kept.BlendedOld || kept.Eye != Prepared.SceneEye || changes.OnlyMoved ||
			 !changes.Rows.empty())) {
			ENGINE_DELTA("render.scene.blended.order");
			if (std::exchange(kept.BlendedOld, false)) KeepBlended(kept, State->SceneOrder, slot.Ranks);
			scene::OrderSubset(
				State->SceneInstances, kept.Blended, Prepared.SceneEye, State->BlendedOrder, State->SceneLooks
			);
			std::copy(
				State->BlendedOrder.begin(),
				State->BlendedOrder.end(),
				State->SceneOrder.begin() + static_cast<ptrdiff_t>(kept.Plan.Opaque)
			);
			State->SceneOrderTarget = std::numeric_limits<size_t>::max();
			kept.Eye = Prepared.SceneEye;
		}
		Prepared.Plan = kept.Plan;
		return true;
	}

	void ViewPreparation::OrderWorldRows() {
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
		{
			// One read-only pass notes whether any row draws authored LOD or a
			// skin, so packing can skip those walks for a scene with neither, and
			// whether a row must change first. The scene then borrows the view's
			// rows; only a change copies them. Split across the pool: at 100,000
			// rows the serial copy and check cost 3 to 4 ms of memory traffic.
			ENGINE_PROFILE_CAT("inspect scene instances", core::ProfileCategory::Render);
			constexpr size_t COPY_GRAIN = 4096;
			constexpr size_t COPY_PARALLEL_MINIMUM = 16'384;
			const std::span<const scene::DrawInstance> source = Prepared.Instances;
			const size_t rows = source.size();
			const size_t ranges = (rows + COPY_GRAIN - 1) / COPY_GRAIN;
			const size_t serial = rows < COPY_PARALLEL_MINIMUM ? std::numeric_limits<size_t>::max() : 2;
			const size_t joints = Input.JointFrames.size();
			Impl::RowInspection &inspected = State->InspectedRows;
			const bool known =
				Prepared.InstanceRevision != 0 && inspected.Revision == Prepared.InstanceRevision &&
				inspected.Rows == source.data() && inspected.Count == rows && inspected.Joints == joints;
			// A flag of a row that lost it since stays until all rows are read, which costs a
			// walk that finds nothing. Not that one for which the rows are copied.
			const bool told = !known && Prepared.Written.TellsPlaces(Prepared.InstanceRevision) &&
							  inspected.Revision == Prepared.Written.From &&
							  inspected.Count == Prepared.Written.RowsBefore(rows) &&
							  inspected.Joints == joints && (inspected.Flags & SCENE_ROWS_NEED_CLEARING) == 0;
			const std::span<const uint32_t> listed =
				told ? Prepared.Written.Listed() : std::span<const uint32_t>{};
			if (!known)
				ENGINE_DELTA_ROWS("render.scene.rows.inspect", told ? listed.size() : rows, listed.size());
			State->SceneRangeFlags.assign(known || told ? 0 : ranges, 0);
			parallel::Jobs::For(
				State->SceneRangeFlags.size(),
				1,
				[&](size_t firstRange, size_t endRange) {
					for (size_t range = firstRange; range < endRange; range++) {
						const size_t begin = range * COPY_GRAIN;
						State->SceneRangeFlags[range] = InspectSceneRows(
							source.subspan(begin, std::min(rows, begin + COPY_GRAIN) - begin), joints
						);
					}
				},
				serial
			);
			uint8_t flags = known || told ? inspected.Flags : 0;
			for (const uint32_t row : listed)
				if (row < rows) flags |= InspectSceneRows(source.subspan(row, 1), joints);
			for (const uint8_t range : State->SceneRangeFlags) {
				flags |= range;
			}
			inspected = {source.data(), rows, joints, Prepared.InstanceRevision, flags};
			Prepared.SceneRowFlags = flags & ~SCENE_ROWS_NEED_CLEARING;
			State->SceneJointFrames.assign(Input.JointFrames.begin(), Input.JointFrames.end());
			const auto riders = std::span(State->WormholeRiders)
									.first(std::min(State->WormholeRiderCount, State->WormholeRiders.size()));
			State->SceneInstances = source;
			State->WormholeRiderSphereCount = 0;
			if ((flags & SCENE_ROWS_NEED_CLEARING) != 0 || !riders.empty()) {
				ENGINE_PROFILE_CAT("copy scene instances", core::ProfileCategory::Render);
				ENGINE_DELTA("render.scene.rows.copy");
				State->SceneInstanceRows.resize(rows);
				parallel::Jobs::For(
					ranges,
					1,
					[&](size_t firstRange, size_t endRange) {
						for (size_t range = firstRange; range < endRange; range++) {
							const size_t begin = range * COPY_GRAIN;
							const size_t end = std::min(rows, begin + COPY_GRAIN);
							std::copy(
								source.begin() + static_cast<ptrdiff_t>(begin),
								source.begin() + static_cast<ptrdiff_t>(end),
								State->SceneInstanceRows.begin() + static_cast<ptrdiff_t>(begin)
							);
							if ((flags & SCENE_ROWS_NEED_CLEARING) != 0)
								ClearSceneRows(
									std::span(State->SceneInstanceRows).subspan(begin, end - begin), joints
								);
						}
					},
					serial
				);
				// Throat riders are drawn once, at their apparent place in the lens.
				State->WormholeRiderSphereCount = PlaceWormholeRiders(
					State->SceneInstanceRows,
					std::span(State->Wormholes)
						.first(std::min(State->WormholeCount, State->Wormholes.size())),
					riders,
					State->WormholeRiderSpheres
				);
				State->SceneInstances = State->SceneInstanceRows;
			} else
				State->SceneInstanceRows.clear();
		}

		// **Every range the three scene passes submit, from one call.** The
		// ordering, the mirror partition and the caster partition are arithmetic
		// over a `shared` type and they live in `scene::OrderScene` - where a
		// headless suite can get at them. A renderer is the one module a test
		// cannot exercise, so the counts it hands to a draw call are the last
		// place they should be computed. See `scene::ScenePlan` for the runs.
		const bool profileCpuNodes = State->Recorder.Recording();
		{
			ENGINE_PROFILE_CAT("order scene", core::ProfileCategory::Render);
			const auto started =
				profileCpuNodes ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
			// A copy with rows changed for this view carries no promise.
			const std::span<const scene::DrawInstance> rows = State->SceneInstances;
			const bool own = rows.data() == Prepared.Instances.data();
			Prepared.SceneRowChanges = State->SlotAt(Input.TargetSlot)
										   .Rows.Observe(
											   rows,
											   own ? Prepared.InstanceRevision : 0,
											   Prepared.AcceptedCount > 0,
											   &Prepared.Written
										   );
			State->SceneLooks = own ? Facts : nullptr;
			if (!KeepWorldOrder()) {
				ENGINE_DELTA_ROWS("render.scene.order", rows.size(), Prepared.SceneRowChanges.Rows.size());
				State->SceneOrderTarget = std::numeric_limits<size_t>::max();
				const scene::RowRanks &ranks = State->SlotAt(Input.TargetSlot).Ranks;
				Prepared.Plan = scene::OrderScene(
					rows, Prepared.SceneEye, State->SceneOrder, &State->Looks, &ranks, State->SceneLooks
				);
				Impl::SceneSlot::SourcePlan &kept = State->SlotAt(Input.TargetSlot).SourceOrdering;
				kept.Ready = Prepared.Plan.TransparentSurfaces == 0;
				kept.Eye = Prepared.SceneEye;
				kept.Taken = kept.Age = 0;
				kept.BlendedOld = false;
				if (kept.Ready) {
					kept.Plan = Prepared.Plan;
					KeepBlended(kept, State->SceneOrder, ranks);
				}
			}
			if (profileCpuNodes) {
				if (const graph::Node *worldNode = Recording.GraphNode(core::Name("world"));
					worldNode != nullptr) {
					Live.CpuNodeWall[worldNode->Name.Id()] +=
						std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started)
							.count();
				}
			}
		}

		Prepared.SceneCount = static_cast<uint32_t>(State->SceneInstances.size());
		Prepared.SceneOpaque = static_cast<size_t>(Prepared.Plan.Opaque);
		Prepared.SceneTransparent = Prepared.Plan.Transparent;
		Prepared.SceneReflected = Prepared.Plan.Reflected;
		Prepared.ReflectedCasters = Prepared.Plan.ReflectedCasters;
		Prepared.SurfaceCasters = Prepared.Plan.SurfaceCasters;
	}

	void ViewPreparation::ChooseOverlayAndOcclusion() {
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
			Prepared.HaveOverlay =
				Recording.GraphEnabled(core::Name("overlay")) && !State->Headless() &&
				Input.Overlay->HasContent() && !Input.Overlay->IsEmpty() &&
				State->EnsureOverlay(Input.Overlay->GetWidth(), Input.Overlay->GetHeight());
		}

		Result.Culled = static_cast<uint32_t>(Prepared.Instances.size()) - Prepared.InstanceCount;

		// **One buffer, two ranges.** The scene range first so its offset is
		// zero and the camera range starts where it ends - which is what makes
		// each pass one `first_instance` rather than a second buffer and a
		// second bind.
		Prepared.UploadCount = Prepared.SceneCount + Prepared.InstanceCount;

		// Whether this view's pipeline authored `culling = "occlusion"` on its
		// entity filter, and the backend can serve it this frame. The CPU
		// frustum cull already ran - occlusion composes behind it rather than
		// replacing it.
		Prepared.OcclusionCulling = false;
		if (const Impl::InstalledPipeline *active = State->PipelineFor(State->ActiveGraph);
			active != nullptr && State->Occlusion.Seed != nullptr && State->Occlusion.Reduce != nullptr &&
			State->Occlusion.Cull != nullptr && State->Occlusion.Args != nullptr) {
			for (uint32_t value = 1; value <= active->Graph.Count() && !Prepared.OcclusionCulling; value++) {
				const graph::Node *node = active->Graph.Find(graph::NodeId{value});
				if (node == nullptr || !node->Enabled || node->Kind != core::Name("cull-frustum")) {
					continue;
				}
				const std::string *culling = node->Parameter(core::Name("culling"));
				Prepared.OcclusionCulling = culling != nullptr && *culling == "occlusion";
			}
		}
	}

	void ViewPreparation::PackLights() {
		ENGINE_PROFILE_CAT("pack lights", core::ProfileCategory::Render);
		// **Every pass gets the same set**, including a mirror's: a lamp lights
		// what a reflection shows exactly as it lights the world, and giving the
		// surface pass a different set would make a mirror disagree with the room
		// it is in.
		Prepared.SceneLights = ToGpu(Input.Lights);
		Prepared.SceneLightIds.fill({});
		Prepared.SceneLightShadows.fill(false);
		Prepared.SceneLightShadowNear.fill(0.05f);
		for (size_t index = 0; index < std::min(Input.Lights.size(), MAX_SCENE_LIGHTS); ++index) {
			Prepared.SceneLightIds[index] = Input.Lights[index].DataFactoryId;
			Prepared.SceneLightShadows[index] =
				Input.Lights[index].Shadows && !Prepared.Refuses(scene::RenderFeature::Shadows);
			// The shine of a lamp with a shadow is left to the pass that draws the shadow.
			if (Prepared.SceneLightShadows[index]) Prepared.SceneLights.Colour[index].w *= -1.0f;
			const SceneLight &light = Input.Lights[index];
			// Depth resolves in proportion to the near plane, so a far-reaching lamp
			// starts further out. Casters before it still land in the map.
			Prepared.SceneLightShadowNear[index] = std::max(0.05f, light.Range * 0.01f);
			Prepared.SceneLightHousing[index] = {
				light.Housing.X, light.Housing.Y, light.Housing.Z, light.HousingReach
			};
		}
	}

	void ViewPreparation::OpenTimings() {
		ENGINE_PROFILE_CAT("collect gpu timings", core::ProfileCategory::Render);
		// Begin the device timeline before particle preparation because its copy,
		// scatter and simulation now belong to this frame command buffer. The old
		// standalone particle submission sat outside the frame's timestamp pool
		// and made its device cost invisible.
		if (State->BatchFirst || !State->BatchActive) {
			State->CollectTimings();
			State->DroppedProfileMarks = 0;
		}
		// Split owner commands use the controller's retained per-recorder queries;
		// the ordinary pool cannot recycle after an unproven prefix failure.
		if (State->BatchFirst || !State->BatchActive) {
			// A frame that draws no world takes no turn. An editor paints its panels many times
			// for each picture of a still or slow world, and those would push it out of every
			// reading of the last few frames.
			const bool drawsWorld = Prepared.Damage.Scene || (State->BatchActive && State->BatchDrawsWorld);
			State->FrameTimed = drawsWorld && !State->GpuQueues.Active() &&
								State->ProfileTier == ProfilingTier::Full &&
								State->ProfileTurns.Due(Input.TargetSlot, State->ProfileSampleRate);
		}
		const bool sampleGpu =
			!State->GpuQueues.Active() && (State->FrameTimed || State->BatchCaptureTimingRequested);
		Live.TimingSlot = !sampleGpu		   ? VulkanTimestamps::NO_SLOT
						  : State->BatchActive ? (State->BatchFirst ? State->Timestamps.Begin(Live.Command)
																	: State->BatchTimingSlot)
											   : State->Timestamps.Begin(Live.Command);
		if (State->BatchActive && State->BatchFirst) {
			State->BatchTimingSlot = Live.TimingSlot;
		}
		if ((State->BatchFirst || !State->BatchActive) && Live.TimingSlot < VulkanTimestamps::SLOTS) {
			State->ProfileTurns.Taken(Input.TargetSlot);
			State->PendingMarks[Live.TimingSlot].clear();
			State->PendingCaptureTimings[Live.TimingSlot].clear();
			State->FrameOpenedMark =
				State->FrameMarkWanted() ? State->Timestamps.Mark(Live.Command) : VulkanTimestamps::MARKS;
		}
		Live.OpenedMark = VulkanTimestamps::MARKS;
		Live.TimedCommand = Live.Command;
		Live.MainGpuWorkRecorded = State->BatchActive && !State->BatchFirst;
		Live.DedicatedComputeSubmitted = false;
	}

	void ViewPreparation::PrepareEffects() {
		const View &source = *Input.Source;

		// The particles, packed and grouped before any render pass opens.
		//
		// **Here rather than inside the draw**, because what follows is a copy
		// pass and a copy pass cannot be started while a render pass is open -
		// the same constraint `FrameOverlayHook`'s `Prepare`/`Record` split
		// exists for, stated in that header in the same words.
		Prepared.ParticleCount = 0;
		Prepared.RibbonCount = 0;
		if (State->Bodies != nullptr) {
			ENGINE_PROFILE_CAT("cull bodies", core::ProfileCategory::Render);
			State->TimeDeviceWork("body-cull", Live.Command, Live.TimingSlot, [&] {
				CullBodies(
					*State, Live.Command, Prepared.BehaviourMatrices.ViewProjection, Input.VisibilityViewer
				);
			});
		}
		if (State->Groups != nullptr && !State->Groups->Shown.empty()) {
			ENGINE_PROFILE_CAT("cull instance groups", core::ProfileCategory::Render);
			State->TimeDeviceWork("group-cull", Live.Command, Live.TimingSlot, [&] {
				CullGroupsForCamera(
					*State, Live.Command, Prepared.BehaviourMatrices.ViewProjection, Input.VisibilityViewer
				);
			});
		}
		{
			ENGINE_PROFILE_CAT("prepare foliage", core::ProfileCategory::Render);
			PrepareFoliage();
		}
		{
			ENGINE_PROFILE_CAT("prepare terrain", core::ProfileCategory::Render);
			PrepareTerrain();
		}
		{
			ENGINE_PROFILE_CAT("prepare particles", core::ProfileCategory::Particles);
			State->Recorder.BeginStage();
			const bool effectsVisible = Recording.GraphEnabled(core::Name("particle-meshes")) ||
										Recording.GraphEnabled(core::Name("transparent")) ||
										Recording.GraphEnabled(core::Name("transparent-layer"));
			const Impl::ParticlePreparation prepared =
				effectsVisible ? State->PrepareParticles(source, Live.Command, Live.TimingSlot)
							   : Impl::ParticlePreparation{};
			const Impl::GpuParticleFieldPreparation fieldPrepared =
				effectsVisible ? State->PrepareGpuParticleFields(
									 source, Owner.CurrentLighting(), Live.Command, Live.TimingSlot
								 )
							   : Impl::GpuParticleFieldPreparation{};
			Prepared.ParticleCount = prepared.Count + fieldPrepared.Count;
			Result.ComputeDispatches += prepared.Dispatches + fieldPrepared.Dispatches;
			Result.Particles = Prepared.ParticleCount;

			Prepared.RibbonCount =
				effectsVisible ? State->PrepareRibbons(Input.RibbonVertices, source.RibbonFaces) : 0;
			Result.RibbonVertices = Prepared.RibbonCount;
			if (effectsVisible) State->Recorder.EndStage(RenderBoundary::Particles);
		}
	}

	void ViewPreparation::PrepareShadowsAndInterface() {
		ENGINE_PROFILE_CAT("prepare shadow map and interface", core::ProfileCategory::Render);
		// No local light has a shadow until this view's `local-shadows` node draws it.
		State->LocalShadows = LocalShadowUniforms{};
		State->LocalShadowReads = LocalShadowUniforms{};
		Live.PassImagesCleared = false;
		Live.LatePasses.clear();

		// Only when something is actually waiting to go across. A panel redrawn
		// ten times a second and presented a thousand times has nothing to
		// upload on nine hundred and ninety of those frames.
		Prepared.UploadOverlay =
			Prepared.HaveOverlay && (State->OverlayUninitialised || Input.Overlay->UploadRegion().Width > 0);

		// --- shadow pass ----------------------------------------------------
		//
		// **The scene range, not the camera's**, and no colour target at all.
		// Every caster casts, whether or not the eye can see it.
		//
		// A scene whose opaque geometry all opted out of casting skips the pass
		// rather than clearing a depth target nothing writes to - and the
		// colour pass then samples a shadow map that was never rendered, which
		// is what `FrameResult::Ran` exists to make visible.
		const bool partsCast = Prepared.HaveInstances && Prepared.SceneCount > 0 &&
							   (Prepared.ReflectedCasters > 0 || Prepared.SurfaceCasters > 0);
		const bool plantsCast = State->Foliage != nullptr && State->Foliage->Casts();
		const bool groundCasts = State->Terrain != nullptr && (State->Terrain->Draws(TerrainEye::SunNear) ||
															   State->Terrain->Draws(TerrainEye::SunFar));
		const bool particlesCast = Prepared.ParticleCount > 0 && State->HasMeshParticles(true);
		Prepared.HaveShadow = Recording.GraphEnabled(core::Name("shadow")) &&
							  (partsCast || plantsCast || groundCasts || particlesCast) &&
							  State->EnsureShadow(Prepared.Pipeline->Formats.Shadow);

		Prepared.CurrentLighting = Owner.CurrentLighting();
		if (Prepared.Refuses(scene::RenderFeature::Shadows))
			Prepared.CurrentLighting.EnvironmentState.Weather.ShadowsEnabled = false;

		State->Beams = BeamUniforms{};
		const TerrainView *const drawnGround = Input.Source->Terrain;
		Prepared.Place = PlaceRowsOf(
			Prepared.CurrentLighting,
			{Prepared.CameraEye.x, Prepared.CameraEye.y, Prepared.CameraEye.z},
			drawnGround != nullptr ? drawnGround->Ground.Round.get() : nullptr
		);
		State->UsePlace(Prepared.Place);

		// The interface upload must precede every scene pass that can draw a
		// spatial collector. `Prepare` opens a copy pass and therefore cannot run
		// once a mirror, surface or portal render pass is open. Headless frames
		// still draw into capture targets; a hook that has no backend declines in
		// `Prepare` itself.
		const bool prepareInterface = (Prepared.Damage.GameInterface || Prepared.Damage.Scene) &&
									  (Recording.GraphEnabled(core::Name("interface")) ||
									   Recording.GraphEnabled(core::Name("transparent-layer")) ||
									   Recording.GraphEnabled(core::Name("spatial-overlay"))) &&
									  Input.GameInterfaceHook != nullptr;
		if (prepareInterface) {
			ENGINE_PROFILE_CAT("upload interface", core::ProfileCategory::Interface);
			State->TimeDeviceWork("interface-upload", Live.Command, Live.TimingSlot, [&] {
				Prepared.DrawInterface = Input.GameInterfaceHook->Prepare(Live.Command);
			});
			Prepared.SnapshotPreparationStatus = Input.GameInterfaceHook->PreparationStatus();
			if (!Prepared.DrawInterface && Input.Source->SpatialSnapshotSequence != 0 &&
				Prepared.SnapshotPreparationStatus == OverlayRecordStatus::Complete &&
				Input.GameInterfaceHook->PreparedEmpty())
				Prepared.DrawInterface = true;
		}
		if (Input.Source->SpatialSnapshotSequence != 0 && Input.Source->SnapshotLayersKnown) {
			Prepared.SnapshotLayerStatus = OverlayRecordStatus::Complete;
			const auto requireLayer = [&](OverlayLayer layer) {
				const auto availability = Input.GameInterfaceHook
											  ? Input.GameInterfaceHook->LayerAvailability(layer)
											  : OverlayRecordStatus::Failed;
				if (availability == OverlayRecordStatus::Failed ||
					(availability == OverlayRecordStatus::Unknown &&
					 Prepared.SnapshotLayerStatus == OverlayRecordStatus::Complete))
					Prepared.SnapshotLayerStatus = availability;
			};
			if (Input.Source->SnapshotScreenCommands) requireLayer(OverlayLayer::Screen);
			if (Input.Source->SnapshotSpatialCommands) requireLayer(OverlayLayer::Spatial);
			const auto matchContent = [&](OverlayLayer layer, bool expected) {
				const auto content = Input.GameInterfaceHook ? Input.GameInterfaceHook->LayerContent(layer)
															 : OverlayLayerContent::Empty;
				if (content == OverlayLayerContent::Invalid ||
					(content == OverlayLayerContent::Present && !expected) ||
					(content == OverlayLayerContent::Empty && expected))
					Prepared.SnapshotLayerStatus = OverlayRecordStatus::Failed;
				else if (content == OverlayLayerContent::Unknown &&
						 Prepared.SnapshotLayerStatus == OverlayRecordStatus::Complete)
					Prepared.SnapshotLayerStatus = OverlayRecordStatus::Unknown;
			};
			matchContent(OverlayLayer::Screen, Input.Source->SnapshotScreenCommands);
			matchContent(OverlayLayer::Spatial, Input.Source->SnapshotSpatialCommands);
		}
		Prepared.DrawHostOverlay = false;
		if (Live.Swapchain != nullptr && Input.HostOverlayHook != nullptr) {
			ENGINE_PROFILE_CAT("upload host overlay", core::ProfileCategory::Interface);
			State->TimeDeviceWork("host-overlay-upload", Live.Command, Live.TimingSlot, [&] {
				Prepared.DrawHostOverlay = Input.HostOverlayHook->Prepare(Live.Command);
			});
		}
	}

	bool ViewPreparation::OpenPassTargets() {
		ENGINE_PROFILE_CAT("open pass targets", core::ProfileCategory::Render);
		State->ReleaseStaleSpares(*Prepared.Bank);

		// **The world's target, which is the offscreen texture or the window.**
		// Graph passes continue through this target. Host chrome is recorded only
		// after `output-image`, so it cannot leak into graph previews or captures.
		Live.ColourTarget.texture =
			Prepared.Offscreen ? State->SlotAt(Input.TargetSlot).Texture : Live.Swapchain;
		Live.ColourTarget.clear_color = SDL_FColor{
			State->FogColour.r,
			State->FogColour.g,
			State->FogColour.b,
			1.0f,
		};
		Live.ColourTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		Live.ColourTarget.store_op = SDL_GPU_STOREOP_STORE;

		// What the overlay and the interface draw onto. When the world went
		// offscreen the window has never been touched this frame, so the first
		// pass to reach it clears - otherwise it is whatever the driver handed
		// back, which is last frame's image or uninitialised memory.
		Live.WindowTarget.texture = Live.Swapchain;
		Live.WindowTarget.clear_color = Live.ColourTarget.clear_color;
		Live.WindowTarget.load_op = Prepared.Offscreen ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
		Live.WindowTarget.store_op = SDL_GPU_STOREOP_STORE;

		// The one `EnsureDepth` above filled: this slot's when the world is going
		// into a texture, the shared window one when it is going to the
		// swapchain. See `SceneSlot::Depth`.
		const Impl::NamedTexture &depth =
			Prepared.Offscreen ? State->SlotAt(Input.TargetSlot).Depth : State->WindowDepth;
		Live.DepthTarget.texture = depth.Texture;
		Live.DepthFormat = depth.Format;
		Live.DepthTarget.clear_depth = SceneDepth::EMPTY;
		Live.DepthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		// Graph consumers sample the completed opaque depth after the gbuffer pass.
		Live.DepthTarget.store_op = SDL_GPU_STOREOP_STORE;
		Live.DepthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		Live.DepthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		Live.DepthTarget.cycle = State->CyclesTargets();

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
			outWidth = Prepared.SceneWidth;
			outHeight = Prepared.SceneHeight;
			const graph::Node *node = Prepared.Pipeline->NodeLookup.First(Prepared.Pipeline->Graph, kind);
			if (node == nullptr) return;
			if (port.IsValid()) {
				const auto found = std::find(node->WritePorts.begin(), node->WritePorts.end(), port);
				if (found == node->WritePorts.end()) return;
				output = static_cast<size_t>(found - node->WritePorts.begin());
			}
			if (output >= node->Writes.size()) return;
			const graph::ResourceDesc *resource =
				Prepared.Pipeline->Graph.FindResourceDesc(node->Writes[output]);
			if (resource != nullptr) {
				const glm::uvec2 whole = Prepared.ExtentFor(*resource);
				resource->Resolve(whole.x, whole.y, outWidth, outHeight);
			}
		};
		Impl::PbrDimensions &sizes = Prepared.PbrDimensions;
		sizes.TargetWidth = Prepared.TargetWidth;
		sizes.TargetHeight = Prepared.TargetHeight;
		sizes.ViewWidth = Prepared.SceneWidth;
		sizes.ViewHeight = Prepared.SceneHeight;
		sizes.LinearWidth = Prepared.SceneWidth;
		sizes.LinearHeight = Prepared.SceneHeight;
		sizes.OcclusionWidth = Prepared.SceneWidth;
		sizes.OcclusionHeight = Prepared.SceneHeight;
		sizes.LitWidth = Prepared.SceneWidth;
		sizes.LitHeight = Prepared.SceneHeight;
		sizes.Formats = Prepared.Pipeline->Formats;
		sizes.FirstSurfaceValidity = Recording.GraphEnabled(core::Name("depth-validity"));
		sizes.SecondSurface = Recording.GraphEnabled(core::Name("depth-peel"));
		sizes.CameraMotion = Recording.GraphEnabled(core::Name("camera-motion"));
		sizes.HalfOcclusion = Prepared.CurrentLighting.HalfResolutionAmbientOcclusion &&
							  Recording.GraphEnabled(core::Name("ssao")) &&
							  Recording.GraphEnabled(core::Name("ssao-upsample"));
		outputDimensions(core::Name("depth-linearise"), 0, sizes.LinearWidth, sizes.LinearHeight);
		outputDimensions(core::Name("ssao"), 0, sizes.OcclusionWidth, sizes.OcclusionHeight);
		outputDimensions(core::Name("ssao-upsample"), 0, sizes.OcclusionWidth, sizes.OcclusionHeight);
		// Optional lighting outputs do not choose the primary colour extent.
		outputDimensions(
			core::Name("deferred-lighting"), 0, sizes.LitWidth, sizes.LitHeight, core::Name("colour")
		);
		const bool needsPbrTargets = Recording.GraphEnabled(core::Name("gbuffer")) ||
									 Recording.GraphEnabled(core::Name("depth-peel")) ||
									 Recording.GraphEnabled(core::Name("depth-linearise")) ||
									 Recording.GraphEnabled(core::Name("depth-validity")) ||
									 Recording.GraphEnabled(core::Name("ssao")) ||
									 Recording.GraphEnabled(core::Name("deferred-lighting")) ||
									 Recording.GraphEnabled(core::Name("camera-motion")) ||
									 Recording.GraphEnabled(core::Name("fog")) ||
									 Recording.GraphEnabled(core::Name("tonemap")) ||
									 Recording.GraphEnabled(core::Name("transparent"));
		bool graphTargetsReady = true;
		if (needsPbrTargets) {
			ENGINE_PROFILE_CAT("ensure pbr targets", core::ProfileCategory::Render);
			graphTargetsReady = State->EnsurePbr(Input.TargetSlot, Prepared.PbrDimensions);
		}
		if (!graphTargetsReady) {
			Recording.ClosePass();
			State->Timestamps.Abandon(Live.TimingSlot);
			if (Live.TimingSlot < VulkanTimestamps::SLOTS) {
				State->PendingMarks[Live.TimingSlot].clear();
				State->AbandonCaptureTimings(Live.TimingSlot);
			}
			Recording.EndIncompleteView();
			return false;
		}
		Prepared.Pbr = &State->PbrAt(Input.TargetSlot);
		Prepared.ViewTarget = Live.ColourTarget.texture;
		return true;
	}

	void ViewPreparation::FillUniforms() {
		ENGINE_PROFILE_CAT("fill uniforms", core::ProfileCategory::Render);
		const core::CFrame &behaviourFrame = Input.VisibilityCameraFrame;
		const View &source = *Input.Source;

		Prepared.Frame =
			FrameUniforms::OfScene(Prepared.Matrices.ViewProjection, Prepared.LightViewProjection);
		Prepared.Lighting = Recording.LightingAt(Input.VisibilityViewer, 0.0f, 0.0f);

		Prepared.Uniforms.InverseViewProjection = PassUnclip::OfScene(Prepared.Matrices.ViewProjection);
		Prepared.Uniforms.LightViewProjection = Prepared.LightViewProjection;
		Prepared.Uniforms.Planes = glm::vec4{
			Prepared.DrawCamera.NearPlane,
			Prepared.DrawCamera.FarPlane,
			Prepared.DrawCamera.NearPlane > 0.0f ? 1.0f / Prepared.DrawCamera.NearPlane : 0.0f,
			Prepared.DrawCamera.FarPlane > 0.0f ? 1.0f / Prepared.DrawCamera.FarPlane : 0.0f,
		};
		Prepared.Uniforms.Target = glm::vec4{
			static_cast<float>(Prepared.SceneWidth),
			static_cast<float>(Prepared.SceneHeight),
			static_cast<float>(Prepared.SceneWidth) / static_cast<float>(Prepared.TargetWidth),
			static_cast<float>(Prepared.SceneHeight) / static_cast<float>(Prepared.TargetHeight),
		};
		Prepared.Uniforms.Direction = glm::vec4{State->Sun, 0.0f};
		Prepared.Uniforms.Ambient = State->Ambient;
		Prepared.Uniforms.OutdoorAmbient =
			glm::vec4(glm::vec3(State->OutdoorAmbient), SeaHeight(Recording.WaterOf()));
		if (State->Foliage != nullptr) Prepared.Uniforms.Crowns = State->Foliage->Crowned().Frame;
		Prepared.Uniforms.Direct = State->Direct;
		const bool shades = !Prepared.Refuses(scene::RenderFeature::Shadows);
		Prepared.Uniforms.Ambient.w = shades ? State->SunShade.MicroShadows : 0.0f;
		Prepared.Uniforms.Direct.w = shades ? State->SunShade.ContactLength : 0.0f;
		const scene::Viewer &viewer = Input.VisibilityViewer;
		Prepared.Uniforms.Eye = glm::vec4{viewer.Position.X, viewer.Position.Y, viewer.Position.Z, 1.0f};
		Prepared.Uniforms.Quiet = QuietWaterOf(Recording.WaterOf(), glm::vec3(Prepared.Uniforms.Eye));
		const core::Vector3 forward = behaviourFrame.LookVector();
		Prepared.Uniforms.CameraDepth =
			glm::vec4{forward.X, forward.Y, forward.Z, -forward.Dot(behaviourFrame.Position)};
		Prepared.Uniforms.FogColour = glm::vec4{
			WorkingFromDisplay(State->FogColour.r),
			WorkingFromDisplay(State->FogColour.g),
			WorkingFromDisplay(State->FogColour.b),
			1.0f,
		};
		const glm::vec2 middle = LensMiddle(Prepared.Matrices.ViewProjection);
		Prepared.Uniforms.Fog = glm::vec4{
			FogRangeOf(State->FogStart, State->FogEnd, State->HazeDistance, viewer.Back), middle.x, middle.y
		};
		const bool plantsCast = State->Foliage != nullptr && State->Foliage->Casts();
		// The maps have the plants around the eye, or around what a camera with parallel
		// rays looks at. One that shows more than they hold gets none of them.
		float plantsReach = plantsCast ? Prepared.PlantsCast : 0.0f, plantsAt = 0.0f;
		if (viewer.Back > 0.0f) {
			const glm::mat4 &lens = Prepared.OutputMatrices.Projection;
			if (glm::length(1.0f / glm::vec2(lens[0][0], lens[1][1])) > 0.6f * Prepared.PlantsCast)
				plantsReach = 0.0f;
			plantsAt = forward.Dot(Prepared.Focus - behaviourFrame.Position);
		}
		Prepared.Uniforms.Shadow = glm::vec4{
			Prepared.HaveShadow ? 1.0f : 0.0f,
			1.0f / static_cast<float>(SHADOW_RESOLUTION),
			plantsAt,
			plantsReach,
		};
		Prepared.Uniforms.VolumeCount =
			glm::vec4{static_cast<float>(Prepared.CurrentLighting.VolumeCount), 0.0f, 0.0f, 0.0f};
		if (const auto &cloud = source.CloudDensity; cloud && cloud->IsValid()) {
			Prepared.Uniforms.CloudMinimumNodeCount = glm::vec4{
				cloud->Config.RootMinimum.X,
				cloud->Config.RootMinimum.Y,
				cloud->Config.RootMinimum.Z,
				static_cast<float>(cloud->Nodes.size())
			};
			Prepared.Uniforms.CloudSizeDepth = glm::vec4{
				cloud->Config.RootSize.X,
				cloud->Config.RootSize.Y,
				cloud->Config.RootSize.Z,
				static_cast<float>(cloud->Config.MaximumDepth)
			};
			Prepared.Uniforms.CloudCentreEnabled =
				glm::vec4{cloud->Centre.X, cloud->Centre.Y, cloud->Centre.Z, 1.0f};
		}
		if (const LampGlow *glow = source.Glow.get(); glow != nullptr) {
			Prepared.Uniforms.GlowMinimum =
				glm::vec4{glow->Minimum.X, glow->Minimum.Y, glow->Minimum.Z, LampGlow::CELL_METRES};
			Prepared.Uniforms.GlowCells =
				glm::vec4{LampGlow::CELLS[0], LampGlow::CELLS[1], LampGlow::CELLS[2], 0.0f};
		}
		for (size_t index = 0; index < Prepared.CurrentLighting.VolumeCount; index++) {
			const scene::VolumeState &volume = Prepared.CurrentLighting.Volumes[index];
			PbrUniforms::VolumeUniform &out = Prepared.Uniforms.Volumes[index];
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
			out.AxisY = glm::vec4{y.X, y.Y, y.Z, !volume.Vortex ? 0.0f : volume.VortexDebris ? 2.0f : 1.0f};
			if (volume.Vortex) Prepared.VolumeVortices[index] = VortexUniformOf(*volume.Vortex);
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
			out.Scatter = glm::vec4{volume.Scattering, 0.0f, 0.0f, 0.0f};
		}
	}

	void ViewPreparation::GroupLenses() {
		Prepared.LensGroupCount = 0;
		if (Prepared.Refuses(scene::RenderFeature::PostProcessing)) return;
		size_t lensCount = 0;
		Prepared.LensPassData = {};
		// Lenses bend the finished scene, after any upscale.
		Prepared.LensPassData.ViewProjection = PassClip::OfScene(Prepared.OutputMatrices.ViewProjection);
		Prepared.LensPassData.InverseViewProjection =
			PassUnclip::OfScene(Prepared.OutputMatrices.ViewProjection);
		Prepared.LensPassData.Target = Prepared.Uniforms.Target;
		Prepared.LensPassData.Eye = Prepared.CameraEye;
		Prepared.LensPassData.CameraDepth = Prepared.Uniforms.CameraDepth;
		Prepared.LensPassData.TimeCount.x =
			Input.Source->LensTimeSeconds.value_or(static_cast<float>(Prepared.FrameSeconds));
		const graph::Frustum lensFrustum =
			graph::Frustum::FromViewProjection(Prepared.Matrices.ViewProjection);
		// Each run of lenses is a pass over the whole picture, so none is made for one that
		// bends less than a pixel of it.
		const auto tiny = graph::SmallestSeen::Of(
			Prepared.Matrices.ViewProjection, static_cast<float>(Prepared.SceneHeight), graph::SMALLEST_PIXELS
		);
		for (size_t index = 0; index < Prepared.CurrentLighting.ShaderLensCount; index++) {
			const scene::ShaderLensState &lens = Prepared.CurrentLighting.ShaderLenses[index];
			const core::Vector3 reach{lens.Radius, lens.Radius, lens.Radius};
			if (!lensFrustum.Intersects(lens.Frame.Position, lens.Radius) ||
				tiny.LeavesOut({lens.Frame.Position - reach, lens.Frame.Position + reach})) {
				continue;
			}

			const bool startsRun = Prepared.LensGroupCount == 0 ||
								   Prepared.LensGroups[Prepared.LensGroupCount - 1].Shader != lens.Shader;
			PreparedView::LensGroup *group = nullptr;
			if (startsRun) {
				group = &Prepared.LensGroups[Prepared.LensGroupCount++];
				*group = PreparedView::LensGroup{.Shader = lens.Shader, .First = lensCount};
			} else {
				group = &Prepared.LensGroups[Prepared.LensGroupCount - 1];
			}

			LensPassUniforms::LensUniform &out = Prepared.LensEntries[lensCount++];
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
	}

	void ViewPreparation::BindSamplers() {
		Prepared.SceneViewport = SDL_GPUViewport{
			0.0f,
			0.0f,
			static_cast<float>(Prepared.SceneWidth),
			static_cast<float>(Prepared.SceneHeight),
			0.0f,
			1.0f,
		};
		Prepared.SceneScissor =
			SDL_Rect{0, 0, static_cast<int>(Prepared.SceneWidth), static_cast<int>(Prepared.SceneHeight)};

		// Half a level past the drawn size, because the frames that are added up
		// hold more detail than the view's own size does.
		const UpscalePlan &upscale = Prepared.Pipeline->Upscale;
		State->MaterialMipBias = upscale.Temporal ? std::log2(upscale.Scale) - 0.5f : 0.0f;

		Live.Sampler = State->SurfaceSampler;
		Prepared.DepthBindings = {SDL_GPUTextureSamplerBinding{Live.DepthTarget.texture, Live.Sampler}};

		const Impl::PbrSlot &pbr = *Prepared.Pbr;
		Prepared.LightingBindings = {
			SDL_GPUTextureSamplerBinding{pbr.Albedo.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{pbr.Normal.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{pbr.Material.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{pbr.Emissive.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{pbr.LinearDepth.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{pbr.Occlusion.Texture, Live.Sampler},
			SDL_GPUTextureSamplerBinding{
				State->ShadowTexture != nullptr ? State->ShadowTexture : State->FallbackTexture,
				State->ShadowSampler != nullptr ? State->ShadowSampler : Live.Sampler,
			},
		};
	}
}

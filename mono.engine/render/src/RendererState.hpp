#pragma once
#include "capture/SpatialDepthFrames.hpp"
#include "compute/MeshDeformStage.hpp"
#include "compute/ScriptComputeBridge.hpp"
#include "pipeline/AheadPipelines.hpp"
#include "pipeline/GraphHistory.hpp"
#include "presentation/FramePreparation.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "weather/WeatherCapture.hpp"

// `Renderer::Impl` - every device object the renderer owns, and the operations
// over them.
//
// **A header rather than a definition inside `Renderer.cpp`, because a frame is
// recorded by more than one file now.** The node families in `src/nodes/` each
// record a pass against this state, so the state has to be nameable from more
// than one translation unit. It stays private: nothing here is reachable from
// `include/`, and `render/AGENTS.md`'s rule that no SDL header appears in a
// public header is what confines it to `src/`.

#include "ContentHash.hpp"
#include "RenderTypes.hpp"
#include "capture/RowChangeSight.hpp"
#include "capture/SceneRowWatch.hpp"
#include "capture/ScratchTrim.hpp"
#include "capture/SlotTable.hpp"
#include "capture/SurfaceOcclusion.hpp"
#include "compute/ImageGraphGpu.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/RenderStageProbe.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "pipeline/PipelineCompiler.hpp"
#include "pipeline/PipelineRecorder.hpp"
#include "pipeline/ShaderBuild.hpp"
#include "pipeline/TargetPipelines.hpp"
#include "portal/CaptureAtlas.hpp"
#include "portal/PortalCaptureTreeImport.hpp"
#include "portal/SurfaceCaptureCache.hpp"
#include "portal/SurfaceCapturePlan.hpp"
#include "presentation/FramePace.hpp"
#include "presentation/GpuQueueBatch.hpp"
#include "presentation/LampGlowGpu.hpp"
#include "presentation/ParticleWork.hpp"
#include "resources/FacePictures.hpp"
#include "resources/GpuHeap.hpp"
#include "resources/IndexResidency.hpp"
#include "resources/InstanceResidency.hpp"
#include "resources/LodSelection.hpp"
#include "resources/ResourcePreview.hpp"
#include "resources/RibbonUploads.hpp"
#include "resources/RowStream.hpp"
#include "resources/ShaderAdmission.hpp"
#include "resources/ShaderBinary.hpp"
#include "resources/Tessellation.hpp"
#include "resources/TextureDraw.hpp"
#include "scatter/CoatDraws.hpp"
#include "scatter/ScatterPoints.hpp"
#include "scatter/ScatterShapes.hpp"
#include "sky/AirModel.hpp"
#include "sky/PlanetClouds.hpp"
#include "weather/GpuParticleFieldUniforms.hpp"
#include "weather/WeatherGpu.hpp"
#include "weather/WeatherTemporal.hpp"

#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/ExecutionPlan.hpp>
#include <engine/graph/PipelineProfile.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/RowBounds.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/imagegraph/Reference.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>
#include <engine/render/capture/VisibilityObservation.hpp>
#include <engine/render/portal/PortalImageImport.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/TextureTable.hpp>
#include <engine/scene/RowFacts.hpp>
#include <engine/scene/RowRanks.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/lod/NearRows.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/scene/materials/StrandStyle.hpp>

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_video.h>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {
	struct BodyDevice;
	struct GroupDevice;
	class FoliageDevice;
	class InterfaceKit;
	class TerrainDevice;
	// `TerrainDevice::Settle`, for a renderer that may have none.
	void SettleTerrain(TerrainDevice *terrain, bool submitted);
	class ImpostorLibrary;
	class PartImpostors;
	struct ShaderModule;
	struct RayTraceState;
	class StartupCompilation;
	struct WormholeResources;
	struct RainResources;
	struct WaterBuild;
	struct WaterResources;
	struct WaterSet;
	struct RainWorld;
	struct ReflectionResources;
	struct BounceResources;
	struct HighlightResources;
	struct InstanceMask;
	class SunCasters;
	class SunTint;
	class EyeTint;
	// Some of the draw slots, as a closed-up stream of their resident rows.
	struct SlotPicks {
		SDL_GPUBuffer *Indices = nullptr;
		// The slots in their order, each with one row, and where the row of the first is.
		std::span<const uint32_t> Slots;
		uint32_t First = 0;
		// How many slots they were picked from. Of those behind them nothing is known.
		uint32_t End = 0;
		// The `GroupEye` whose lists the points of instance groups are drawn by.
		uint8_t Eye = 0;
	};
	struct DecalResources;
	struct TemporalResources;
	struct ParticleMeshResources;
	struct AdornmentResources;
	// Which half of the two-pass transparent-layer capture a draw records.
	enum class TransparentLayerPhase : uint8_t { None, Nearest, Colour };
	// Which picture mesh particles are drawn into: the surface images, the sun's
	// map, or one the forward shaders light.
	enum class ParticleMeshLook : uint8_t { Surface, Shadow, Picture };

	struct DataCaptureSource {
		std::string SnapshotId;
		core::Name WorldName;
		core::CFrame CameraFrame;
		scene::Camera Camera;
		bool ProjectionAvailable = false;
		std::array<float, 16> Projection{};
		uint32_t Width = 0;
		uint32_t Height = 0;
	};

	struct Renderer::Impl {
		SDL_Window *Window = nullptr;
		SDL_GPUDevice *Device = nullptr;
		GpuQueueBatch GpuQueues;
		GpuDrawPacket *DrawPacketCapture = nullptr;
		RenderStageProbe StageProbe;
		DeviceCaps Caps;
		ImageGraphGpuState ImageGraphs;
		bool EnsureImageGraphPipelines();
		// The compute pipeline that writes one intermediate format, created on first use.
		SDL_GPUComputePipeline *ImageGraphPipeline(SDL_GPUTextureFormat);
		// Creates the publication pipeline for one target slot on first use.
		bool EnsureImageGraphPublication(size_t slot);
		ImageGraphEvaluation AdvanceImageGraphJob(
			const ImageGraphJobRequest &,
			const imagegraph::ExecutionPlan &,
			std::span<SDL_GPUTexture *const> sourceTextures,
			std::span<const assets::TextureFormat> sourceFormats,
			const ImageGraphGpuImage &published,
			imagegraph::Diagnostic &
		);

		using InstalledPipeline = engine::render::InstalledPipeline;
		using PipelineCompilation = engine::render::PipelineCompilation;

		uint64_t PipelineRevision = 0;
		uint64_t RenderGeneration = 0;
		uint64_t SpatialRendererIdentity = 0;
		uint64_t NextSpatialFrame = 1;
		SpatialDepthBudget SpatialDepthMemory;
		SpatialDepthReadback SpatialDepthReads;
		std::optional<InstalledPipeline> EngineDefault;
		std::vector<InstalledPipeline> InstalledPipelines;
		core::Name ActiveGraph;
		VisibilityObservations VisibilityWorking;
		VisibilitySnapshot VisibilityCompleted;

		const InstalledPipeline *PipelineFor(core::Name name) const {
			if (!name.IsValid()) {
				return EngineDefault ? &*EngineDefault : nullptr;
			}
			for (const InstalledPipeline &pipeline : InstalledPipelines) {
				if (pipeline.Name == name) {
					return &pipeline;
				}
			}
			return EngineDefault ? &*EngineDefault : nullptr;
		}

		const InstalledPipeline *Installed(core::Name name) const {
			for (const InstalledPipeline &pipeline : InstalledPipelines)
				if (pipeline.Name == name) return &pipeline;
			if (EngineDefault && EngineDefault->Name == name) return &*EngineDefault;
			return nullptr;
		}

		// @param pipeline Compiled, and settled by `BuildRoles`.
		void InstallNamed(InstalledPipeline pipeline) {
			for (InstalledPipeline &installed : InstalledPipelines) {
				if (installed.Name != pipeline.Name) continue;
				installed = std::move(pipeline);
				installed.Revision = ++PipelineRevision;
				return;
			}
			pipeline.Revision = ++PipelineRevision;
			InstalledPipelines.push_back(std::move(pipeline));
		}

		// @param pipeline As for `InstallNamed`.
		void InstallDefault(InstalledPipeline pipeline) {
			pipeline.Revision = ++PipelineRevision;
			EngineDefault = std::move(pipeline);
		}

		bool RetireNamed(core::Name name) {
			for (size_t index = 0; index < InstalledPipelines.size(); ++index) {
				if (InstalledPipelines[index].Name != name) continue;
				ReleaseGraphState(name);
				InstalledPipelines.erase(InstalledPipelines.begin() + static_cast<std::ptrdiff_t>(index));
				return true;
			}
			return false;
		}

		void RetireAllNamed() {
			for (const InstalledPipeline &pipeline : InstalledPipelines)
				ReleaseGraphState(pipeline.Name);
			InstalledPipelines.clear();
		}

		std::optional<Renderer::RenderGraphSnapshot>
		Snapshot(const InstalledPipeline &pipeline, uint32_t viewWidth, uint32_t viewHeight) const {
			return Renderer::RenderGraphSnapshot{
				.Pipeline = pipeline.Name,
				.Revision = pipeline.Revision,
				.Graph = pipeline.Graph,
				.Compiled = pipeline.Compiled,
				.Schedule = pipeline.Schedule,
				.Aliases = pipeline.Aliases,
				.Profile = graph::ProfilePipeline(
					pipeline.Graph, pipeline.Compiled, viewWidth, viewHeight, pipeline.IdentitySources
				),
			};
		}

		enum class ResourceRole : uint8_t {
			Unknown,
			Scene,
			PreviousFrame,
			Depth,
			Shadow,
			LocalShadows,
			Surface,
			Albedo,
			Normal,
			Material,
			Emissive,
			ObjectIds,
			SemanticIds,
			PartIds,
			MeshUv,
			CameraMotionVectors,
			LinearDepth,
			FirstSurfaceValidity,
			SecondSurfaceZ,
			SecondSurfaceDepth,
			SecondSurfaceValidity,
			OcclusionTrace,
			Occlusion,
			Lit,
			SkyLit,
			VolumeLit,
		};

		// The role one node output plays, or nothing when the node's kind fixes
		// no role and a later writer of the same resource may still decide.
		static std::optional<ResourceRole> RoleOfWrite(const graph::Node *node, size_t output) {
			if (node->Kind == core::Name("shadow")) {
				return ResourceRole::Shadow;
			}
			if (node->Kind == core::Name("local-shadows")) {
				return ResourceRole::LocalShadows;
			}
			if (node->Kind == core::Name("last-frame")) {
				return ResourceRole::PreviousFrame;
			}
			if (node->Kind == core::Name("surface-capture")) {
				return output == 0 ? ResourceRole::Surface : ResourceRole::Unknown;
			}
			if (node->Kind == core::Name("gbuffer")) {
				constexpr std::array roles{
					ResourceRole::Albedo,
					ResourceRole::Normal,
					ResourceRole::Material,
					ResourceRole::Emissive,
					ResourceRole::MeshUv,
					ResourceRole::ObjectIds,
					ResourceRole::SemanticIds,
					ResourceRole::PartIds,
					ResourceRole::Depth,
				};
				return output < roles.size() ? roles[output] : ResourceRole::Unknown;
			}
			if (node->Kind == core::Name("forward")) {
				return output == 1 ? ResourceRole::Depth : ResourceRole::Unknown;
			}
			if (node->Kind == core::Name("camera-motion")) {
				return ResourceRole::CameraMotionVectors;
			}
			if (node->Kind == core::Name("depth-linearise")) {
				const auto *background = node->Parameter(core::Name("background"));
				// Exported zero-background depth must not overwrite lighting's far-background
				// texture.
				return background && *background == "zero" ? ResourceRole::Unknown
														   : ResourceRole::LinearDepth;
			}
			if (node->Kind == core::Name("depth-validity")) {
				return ResourceRole::FirstSurfaceValidity;
			}
			if (node->Kind == core::Name("depth-peel")) {
				constexpr std::array roles{
					ResourceRole::SecondSurfaceZ,
					ResourceRole::SecondSurfaceDepth,
					ResourceRole::SecondSurfaceValidity,
				};
				return output < roles.size() ? roles[output] : ResourceRole::Unknown;
			}
			if (node->Kind == core::Name("ssao")) {
				return ResourceRole::OcclusionTrace;
			}
			if (node->Kind == core::Name("ssao-upsample")) {
				return ResourceRole::Occlusion;
			}
			if (node->Kind == core::Name("deferred-lighting")) {
				return output < node->WritePorts.size() &&
							   (node->WritePorts[output] == core::Name("lighting-baseline") ||
								node->WritePorts[output] == core::Name("directional-response") ||
								(node->WritePorts[output].Text().starts_with("local-light-response-") ||
								 node->WritePorts[output].Text().starts_with(
									 "local-light-shadow-visibility-"
								 )))
						   ? ResourceRole::Unknown
						   : ResourceRole::Lit;
			}
			if (node->Kind == core::Name("sky")) {
				return ResourceRole::SkyLit;
			}
			if (node->Kind == core::Name("fog")) {
				return ResourceRole::VolumeLit;
			}
			return std::nullopt;
		}

		// Every resource role of one pipeline, worked out once when it is
		// installed. An installed graph never changes, and `RoleFor` runs for
		// every texture a node resolves, so the walk over every node and the
		// interned kind names it compares must not happen per lookup.
		void BuildRoles(InstalledPipeline &pipeline) const {
			pipeline.Roles.clear();
			for (uint32_t value = 1; value <= pipeline.Graph.Count(); value++) {
				const graph::Node *node = pipeline.Graph.Find(graph::NodeId{value});
				if (node == nullptr) {
					continue;
				}
				for (size_t output = 0; output < node->Writes.size(); output++) {
					const graph::ResourceDesc *desc = pipeline.Graph.FindResourceDesc(node->Writes[output]);
					if (desc == nullptr) {
						continue;
					}
					const bool decided =
						std::any_of(pipeline.Roles.begin(), pipeline.Roles.end(), [&](const auto &entry) {
							return entry.first == desc->Name.Id();
						});
					if (decided) {
						continue;
					}
					// The first writer whose kind names a role wins, which is
					// the order the per-lookup walk used to answer in.
					if (const auto role = RoleOfWrite(node, output)) {
						pipeline.Roles.emplace_back(desc->Name.Id(), static_cast<uint8_t>(*role));
					}
				}
			}
			ReadImageFormats(pipeline);
		}

		// Takes the format of every image the renderer makes for a view from the
		// graph resource that names it. Fog writes over the lit image only while
		// both have one format, and into a graph target of its own otherwise.
		//
		// The scene depth and the shadow maps are held in the renderer's own depth
		// format unless the document asks for sixteen bits.
		void ReadImageFormats(InstalledPipeline &pipeline) const {
			ViewImageFormats &formats = pipeline.Formats;
			formats = {};
			formats.Depth = formats.Shadow = formats.LocalShadows = DepthFormat;
			const auto formatOf = [&](ResourceRole role) -> std::optional<SDL_GPUTextureFormat> {
				for (const auto &[identifier, held] : pipeline.Roles) {
					if (static_cast<ResourceRole>(held) != role) continue;
					for (uint32_t value = 1; value <= pipeline.Graph.ResourceCount(); ++value) {
						const graph::ResourceDesc &desc =
							*pipeline.Graph.FindResourceDesc(graph::ResourceId{value});
						if (desc.Name.Id() == identifier)
							return DeviceFormat(desc.Format, SDL_GPU_TEXTUREFORMAT_INVALID);
					}
				}
				return std::nullopt;
			};
			const auto take = [&](ResourceRole role, SDL_GPUTextureFormat &format) {
				format = formatOf(role).value_or(format);
			};
			take(ResourceRole::Albedo, formats.Albedo);
			take(ResourceRole::Normal, formats.Normal);
			take(ResourceRole::Material, formats.Material);
			take(ResourceRole::Emissive, formats.Emissive);
			take(ResourceRole::MeshUv, formats.MeshUv);
			take(ResourceRole::ObjectIds, formats.ObjectIds);
			take(ResourceRole::SemanticIds, formats.SemanticIds);
			take(ResourceRole::PartIds, formats.PartIds);
			take(ResourceRole::LinearDepth, formats.LinearDepth);
			take(ResourceRole::FirstSurfaceValidity, formats.FirstSurfaceValidity);
			take(ResourceRole::CameraMotionVectors, formats.CameraMotion);
			take(ResourceRole::SecondSurfaceDepth, formats.SecondSurfaceDepth);
			take(ResourceRole::SecondSurfaceValidity, formats.SecondSurfaceValidity);
			take(ResourceRole::OcclusionTrace, formats.OcclusionTrace);
			formats.Occlusion = formats.OcclusionTrace;
			take(ResourceRole::Occlusion, formats.Occlusion);
			take(ResourceRole::SkyLit, formats.SkyLit);
			take(ResourceRole::Surface, formats.Surface);
			for (const auto &[role, depth] :
				 {std::pair{ResourceRole::Depth, &formats.Depth},
				  std::pair{ResourceRole::Shadow, &formats.Shadow},
				  std::pair{ResourceRole::LocalShadows, &formats.LocalShadows}})
				if (formatOf(role) == SDL_GPU_TEXTUREFORMAT_D16_UNORM)
					*depth = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
			take(ResourceRole::VolumeLit, formats.Lit);
			take(ResourceRole::Lit, formats.Lit);
			if (formatOf(ResourceRole::VolumeLit).value_or(formats.Lit) != formats.Lit)
				std::erase_if(pipeline.Roles, [](const auto &entry) {
					return static_cast<ResourceRole>(entry.second) == ResourceRole::VolumeLit;
				});
		}

		ResourceRole RoleFor(core::Name resource) const {
			const InstalledPipeline *pipeline = PipelineFor(ActiveGraph);
			if (pipeline == nullptr) {
				return ResourceRole::Unknown;
			}
			for (const auto &[identifier, role] : pipeline->Roles) {
				if (identifier == resource.Id()) {
					return static_cast<ResourceRole>(role);
				}
			}
			return ResourceRole::Unknown;
		}

		struct PreviewReadback {
			SDL_GPUTransferBuffer *Transfer = nullptr;
			uint32_t Capacity = 0;
			SDL_GPUFence *Fence = nullptr;
			core::Name Source;
			size_t Slot = Renderer::ANY_VIEWPORT;
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint32_t BytesPerPixel = 0;
			bool Rgba = false;
			std::vector<uint32_t> Pixels;
			ImageHistogram Histogram;
			PendingReadback Pending;
		};

		PreviewReadback Preview;
		core::Name Inspected;

		size_t InspectedSlot = Renderer::ANY_VIEWPORT;
		uint64_t FrameCounter = 0;
		bool PreviewSubmitted = false;

		// A multi-view frame lends one command buffer to each view in turn. The
		// ordinary Render body still records a complete view, while these fields
		// keep acquisition, graph scope, timings, and submission frame-owned.
		enum class BatchSubmitStatus : uint8_t { NotAttempted, Submitted, Failed };
		struct BatchSubmitResult {
			// While NotAttempted, this is the command the batch still owns. After
			// submission it identifies the command whose history must be settled.
			SDL_GPUCommandBuffer *Command = nullptr;
			BatchSubmitStatus Status = BatchSubmitStatus::NotAttempted;

			bool OwnsCommand() const {
				return Command != nullptr && Status == BatchSubmitStatus::NotAttempted;
			}
		};
		BatchSubmitResult BatchSubmit;
		struct FrameBatchScratch {
			std::vector<FrameViewIdentity> Identities;
			std::vector<FrameViewGroup> Groups;
			std::vector<size_t> Order;
			std::vector<ViewMutationIdentity> Restorations;
			std::vector<const InstalledPipeline *> PlannedPipelines;
			std::vector<uint64_t> Worlds;

			void Clear() {
				Identities.clear();
				Order.clear();
				Restorations.clear();
				PlannedPipelines.clear();
				Worlds.clear();
				// Keep nested capacities without retaining borrowed pipeline identities.
				for (FrameViewGroup &group : Groups) {
					group.Identity = {};
					group.Views.clear();
				}
			}
		};
		FrameBatchScratch BatchScratch;
		bool BatchActive = false;
		bool BatchFirst = false;
		bool BatchFinal = false;
		bool BatchShared = false;
		// Whether a view of this batch asked for its world to be drawn.
		bool BatchDrawsWorld = false;
		// What the sun's maps hold by now in this batch: which world, seen how. A further
		// view reads them if it would have drawn the same, and draws its own if not.
		struct SunMapsDrawn {
			const void *Pipeline = nullptr;
			uint64_t World = 0;
			glm::mat4 Near{1.0f}, Middle{1.0f}, Far{1.0f}, Fine{1.0f};
			bool HasMiddle = false, HasFar = false, HasFine = false;
			// Whether the wide ones leave to rays what rays shadow.
			bool Traced = false;
			// The view whose own body casts nothing in them, counted from one, or none.
			uint64_t Bodiless = 0;

			bool operator==(const SunMapsDrawn &) const = default;
		};
		std::optional<SunMapsDrawn> BatchSun;
		// What lit passes are told of the wide ones among them.
		BeamUniforms BatchSunBeams;
		// All worlds share mesh buffers, so the residency node records at most
		// one delta for one submitted frame.
		bool MeshResidencyRecorded = false;
		FramePreparation PreparedScopes;
		bool BatchFailed = false;
		size_t BatchViewIndex = 0;
		size_t BatchWorldIndex = 0;
		SDL_GPUTexture *BatchSwapchain = nullptr;
		SDL_GPUCommandBuffer *BatchPresentationCommand = nullptr;
		uint32_t BatchWidth = 0;
		uint32_t BatchHeight = 0;
		uint32_t BatchTimingSlot = VulkanTimestamps::NO_SLOT;
		// A capture ticket needs a copy-pass timestamp even while normal profiler
		// sampling is off. Calculated for the complete submitted batch so a later
		// camera cannot miss the query begun by its first camera.
		bool BatchCaptureTimingRequested = false;

		// Later-transfer command buffer for previews and file captures. Owned HDR
		// exports copy at their declared graph read in the main buffer, before
		// resource alias reuse; those share the scene submission fence instead.
		// SDL's one unified queue executes submissions in order, so the copies
		// read the frame's finished images without a fence between the two.
		// Physical overlap is not available on that queue; the split is the
		// structural boundary `graph::PlanCommandBuffers` plans, in place for a
		// backend with an independent transfer queue.
		SDL_GPUCommandBuffer *DownloadCommand = nullptr;
		std::optional<SubmissionRange> DownloadTiming;

		SDL_GPUCommandBuffer *DownloadBuffer() {
			if (DownloadCommand == nullptr) {
				DownloadCommand = SDL_AcquireGPUCommandBuffer(Device);
				if (DownloadCommand == nullptr) {
					ENGINE_ERROR("SDL_AcquireGPUCommandBuffer (downloads): {}", SDL_GetError());
				}
				DownloadTiming.emplace(Device, DownloadCommand, "gpu downloads");
			}
			return DownloadCommand;
		}

		// Whether a pass that replaces all of a target asks SDL for another copy of it, its `cycle`.
		// The queue runs buffers in the order they are submitted, so only downloads recorded before
		// the pass and submitted after it would see the new pixels. A copy more for every frame in
		// flight costs the memory of the target each time.
		bool CyclesTargets() const {
			return DownloadCommand != nullptr;
		}

		// A frame that failed after downloads were recorded: the buffer is
		// cancelled rather than submitted, and a pending preview stops waiting
		// for pixels that will never arrive.
		void DropDownloads() {
			if (DownloadCommand != nullptr) {
				DownloadTiming.reset();
				SDL_CancelGPUCommandBuffer(DownloadCommand);
				DownloadCommand = nullptr;
			}
			if (PreviewSubmitted) {
				Preview.Pending.Poll(true);
				Preview.Pixels.clear();
				Preview.Histogram = ImageHistogram{};
				PreviewSubmitted = false;
			}
		}

		void CollectPreview();
		void PollPreview();
		bool RequestPreview(
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *texture,
			uint32_t width,
			uint32_t height,
			core::Name source,
			size_t slot,
			SDL_GPUTextureFormat format
		);

		struct PassMarks {
			core::Name Name;
			uint32_t Opened = VulkanTimestamps::MARKS;
			uint32_t Closed = VulkanTimestamps::MARKS;
			// Where its `render.pass-gpu` record belongs, when its frame was recorded.
			std::optional<RenderRecordSource> Source;
		};
		struct CaptureTimingMarks {
			uint64_t Id = 0;
			uint32_t Opened = VulkanTimestamps::MARKS;
			uint32_t Closed = VulkanTimestamps::MARKS;
		};
		enum class CaptureTimingState : uint8_t { AwaitingRecord, Pending, Ready, Unavailable };
		struct CaptureTiming {
			CaptureTimingState State = CaptureTimingState::AwaitingRecord;
			uint64_t Nanoseconds = 0;
			std::string Reason = "unavailable/no_completed_gpu_timestamp";
		};

		VulkanTimestamps Timestamps;

		// Per-mirror pixel counts from the main views' mirror passes, which
		// let an unseen mirror skip its capture. Shares the timers' Vulkan
		// access, so it is off wherever they are.
		SurfaceOcclusion SurfaceVisibility;
		std::array<std::vector<PassMarks>, VulkanTimestamps::SLOTS> PendingMarks;
		std::array<std::vector<CaptureTimingMarks>, VulkanTimestamps::SLOTS> PendingCaptureTimings;
		std::unordered_map<uint64_t, CaptureTiming> CaptureTimings;
		uint64_t NextCaptureTimingId = 1;

		// The `render` hook family's switch, rings and open frame.
		PipelineRecorder Recorder;

		ProfilingTier ProfileTier = ProfilingTier::Full;
		uint32_t ProfileSampleRate = 4;
		TimingTurns ProfileTurns;
		// Whether this frame is timed. A batch asks once, for its first view.
		bool FrameTimed = false;

		// Whether passes get their own timestamp range. Off while the GPU frame
		// graph is open without its precise breakdown: the frame then carries one
		// range, `gpu frame`, from `FrameOpenedMark` to its submit.
		bool PassMarksWanted() const {
			return ProfileTier == ProfilingTier::Full &&
				   (!core::GpuFrameGraph::IsEnabled() || core::GpuFrameGraph::IsPrecise());
		}
		bool FrameMarkWanted() const {
			return ProfileTier == ProfilingTier::Full && !PassMarksWanted();
		}
		// Records between two timestamps, for device work that belongs to no graph
		// node and would show as a gap between passes. `record` must not time a
		// range of its own.
		template <typename RecordWork>
		void TimeDeviceWork(
			std::string_view name, SDL_GPUCommandBuffer *command, uint32_t slot, RecordWork &&record
		) {
			const bool timed = slot < VulkanTimestamps::SLOTS && PassMarksWanted();
			const uint32_t opened = timed ? Timestamps.Mark(command) : VulkanTimestamps::MARKS;
			record();
			if (!timed) return;
			const uint32_t closed = Timestamps.Mark(command);
			if (opened < VulkanTimestamps::MARKS && closed < VulkanTimestamps::MARKS)
				PendingMarks[slot].push_back({core::Name(name), opened, closed, Recorder.Source()});
		}

		uint32_t FrameOpenedMark = VulkanTimestamps::MARKS;
		size_t DroppedProfileMarks = 0;

		// The frame-graph span name for each pass's *device* time, keyed by the
		// pass's `core::Name::Id`.
		//
		// **Decorated, because the undecorated name is already taken.**
		// `GraphRunner` opens a CPU scope named after the node - `ssao`,
		// `gbuffer` - so reporting device time under the same name puts two spans
		// with one label in every frame, and the profiler's per-span table sums
		// them. That is precisely the CPU-versus-GPU confusion
		// `ProfileCategory::Gpu` was added to end, arriving through the label
		// instead of through the colour.
		//
		// **Cached rather than built per frame**, and not for the allocation:
		// `FrameGraph::Report` borrows the text and the overlay reads it after
		// the frame has ended, so the string has to outlive the frame. Owning it
		// here is what makes that true, and a pass name is registered once and
		// then read every frame for the life of the process.
		std::unordered_map<uint32_t, std::string> GpuSpanNames;

		// The span name for one pass's device time, registering it on first use.
		std::string_view GpuSpanName(const core::Name &pass) {
			auto found = GpuSpanNames.find(pass.Id());
			if (found == GpuSpanNames.end()) {
				found = GpuSpanNames.emplace(pass.Id(), "gpu " + std::string(pass.Text())).first;
			}
			return found->second;
		}

		void CollectTimings();

		// A failed command buffer has no query result to collect. Every ticket that
		// recorded a mark in it must become explicitly unavailable instead of
		// waiting for a slot that was abandoned.
		void AbandonCaptureTimings(uint32_t slot) {
			if (slot >= VulkanTimestamps::SLOTS) return;
			for (const CaptureTimingMarks &marks : PendingCaptureTimings[slot]) {
				auto found = CaptureTimings.find(marks.Id);
				if (found == CaptureTimings.end()) continue;
				found->second.State = CaptureTimingState::Unavailable;
				found->second.Reason = "unavailable/capture_gpu_timestamp_abandoned";
			}
			PendingCaptureTimings[slot].clear();
		}

		static constexpr uint32_t SURFACE_FRAGMENT_SAMPLERS = 16;
		// What a surface fragment is given: its images, the crowns, then the lighting, the
		// lights and the beams.
		static constexpr ShaderSlots SURFACE_FRAGMENT_SLOTS{
			.Samplers = SURFACE_FRAGMENT_SAMPLERS, .StorageBuffers = 1, .Uniforms = 3
		};
		// Owns every pipeline drawn into a graph's targets, and the twins that
		// other target formats need.
		TargetPipelines Graphics;
		TargetPipeline OpaquePipeline;
		// Optional built-in states compile on first use. Arrays outlive startup's
		// stack descriptors; their pointers are rebound after records have moved.
		struct DeferredPipeline {
			TargetPipeline *Slot = nullptr;
			SDL_GPUGraphicsPipelineCreateInfo Info{};
			std::vector<SDL_GPUVertexBufferDescription> Buffers;
			std::vector<SDL_GPUVertexAttribute> Attributes;
			std::vector<SDL_GPUColorTargetDescription> Targets;
			std::string Name;
			// Direct slots own their handle; a two-sided record owns its twin.
			TargetPipeline Pipeline;
			bool TwoSided = false;
			bool Optional = false;
			bool Attempted = false;
		};
		std::vector<DeferredPipeline> DeferredPipelines;
		// Shared by deferred states and authored material vertex stages.
		std::vector<SDL_GPUShader *> PipelineShaders;
		bool DeferPipeline(
			TargetPipeline &slot,
			const SDL_GPUGraphicsPipelineCreateInfo &info,
			std::string_view name,
			bool twoSided = false,
			bool optional = false
		);
		bool DeferredPipelineReady(const TargetPipeline &slot) const;
		// Each builds for the formats of the pass that asks first.
		//@{
		TargetPipeline CreateDeferredPipeline(DeferredPipeline &pipeline, TargetFormats formats);
		TargetPipeline EnsureDeferredPipeline(TargetPipeline &slot, TargetFormats formats);
		TargetPipeline TwoSidedFor(const TargetPipeline &culled, TargetFormats formats);
		//@}
		TargetPipeline HdrOpaquePipeline;
		TargetPipeline HdrTransparentPipeline;
		TargetPipeline HdrWireframeOpaquePipeline;
		TargetPipeline HdrWireframeTransparentPipeline;
		TargetPipeline ForwardPipeline;
		TargetPipeline PackedOpaquePipeline;
		TargetPipeline PackedHdrOpaquePipeline;
		TargetPipeline PackedHdrTransparentPipeline;
		TargetPipeline PackedTransparentPipeline;
		TargetPipeline PackedForwardPipeline;
		TargetPipeline PackedGBufferPipeline;
		TargetPipeline PackedGBufferTransparentPipeline;
		TargetPipeline PackedWireframeGBufferPipeline;
		TargetPipeline PackedDepthPeelPipeline;

		// The forward and deferred geometry families, redrawn as lines. See where
		// they are created for why these are objects and not bindable state.
		TargetPipeline WireframeOpaquePipeline;
		TargetPipeline WireframeTransparentPipeline;
		TargetPipeline WireframeGBufferPipeline;
		TargetPipeline PackedWireframeOpaquePipeline;
		TargetPipeline PackedWireframeTransparentPipeline;
		TargetPipeline PackedHdrWireframeOpaquePipeline;
		TargetPipeline PackedHdrWireframeTransparentPipeline;

		// Whether `BindPipeline` should hand out the pair above instead of the
		// ordinary two. Off unless a caller has asked - `Renderer::
		// SetWireframe` is the only door.
		bool WireframeMode = false;

		// Whether every instance draws with the default texture rather than its
		// own. `Renderer::SetUntextured` is the only door; see `DrawSlots`,
		// where the substitution happens.
		bool UntexturedMode = false;

		// Set by `Renderer::SetImpostorView`.
		//@{
		bool ImpostorsTinted = false;
		bool ImpostorsEverywhere = false;
		//@}

		// The default graph's opaque path. Geometry writes material properties,
		// then screen-sized passes consume those textures. Portal panes and the
		// blended tail stay on the forward family below because their projected
		// images and ordering are not representable by one G-buffer pixel.
		TargetPipeline GBufferPipeline;
		TargetPipeline GBufferTransparentPipeline;
		TargetPipeline DepthPeelPipeline;
		TargetPipeline DepthLinearPipeline;
		TargetPipeline DepthValidityPipeline;
		TargetPipeline CameraMotionPipeline;
		TargetPipeline DepthComposePipeline;
		TargetPipeline ColourComposePipeline;
		TargetPipeline TransparentLayerPipeline;
		TargetPipeline TransparentLayerColourPipeline;
		TargetPipeline PackedTransparentLayerPipeline;
		TargetPipeline PackedTransparentLayerColourPipeline;
		// Effect variants share the mesh peeler's D32 choice, then replay colour
		// with each effect's ordinary alpha or additive blend rule.
		TargetPipeline ParticleLayerPipeline;
		TargetPipeline ParticleLayerColourPipeline;
		TargetPipeline AdditiveParticleLayerColourPipeline;
		TargetPipeline RibbonLayerPipeline;
		TargetPipeline RibbonLayerColourPipeline;
		TargetPipeline AdditiveRibbonLayerColourPipeline;
		bool EnsureTransparentLayer(SDL_GPUTextureFormat colour, SDL_GPUTextureFormat depth);
		TargetPipeline InterfaceLayerPipeline;
		TargetPipeline InterfaceLayerColourPipeline;
		bool EnsureInterfaceLayer(SDL_GPUTextureFormat colour, SDL_GPUTextureFormat depth);
		// Fills a depth of one size from one of another (`depth-fit.frag`).
		TargetPipeline DepthFitPipeline;
		bool EnsureDepthFit(SDL_GPUTextureFormat depth);
		TargetPipeline SsaoPipeline;
		TargetPipeline SsaoUpsamplePipeline;
		TargetPipeline PackChannelsPipeline;
		TargetPipeline DeferredLightingPipeline;
		TargetPipeline SkyPipeline;
		TargetPipeline WeatherFallbackPipeline;
		// volume.frag into the half-size RGBA16F media image, and
		// volume-composite.frag laying it over the lit image.
		TargetPipeline VolumePipeline;
		TargetPipeline VolumeCompositePipeline;
		// glass-near.frag, made when coloured glass first stands in fog.
		TargetPipeline GlassNearPipeline;
		// wormhole.frag into RGBA16F: one copy draw, then scissored draws per
		// mouth. Built with the PBR fullscreen set.
		TargetPipeline WormholePipeline;
		// wormhole-ambient.frag: each mouth's light on the scene around it.
		TargetPipeline WormholeAmbientPipeline;
		// wormhole-doorway.frag: a doorway too flat to bend a ray.
		TargetPipeline WormholeDoorwayPipeline;
		TargetPipeline BloomPipeline;
		// author-depth.frag, made when a graph first needs it.
		TargetPipeline AuthorDepthPipeline;
		TargetPipeline DepthOfFieldPipeline;
		TargetPipeline GodRaysPipeline;
		// Builds a full-screen pipeline the first time a pass draws with it, for the
		// formats that pass draws into. Does nothing once it exists.
		//
		// @return Whether the pipeline can be bound. A failure is logged.
		bool EnsureFullscreen(
			TargetPipeline &pipeline,
			std::string_view shader,
			uint32_t samplers,
			uint32_t uniforms,
			std::span<const SDL_GPUTextureFormat> formats,
			const SDL_GPUColorTargetBlendState &blend = {}
		);
		TargetPipeline TonemapPipeline;
		SDL_GPUComputePipeline *EnvironmentSkyCompute = nullptr;
		SDL_GPUComputePipeline *EnvironmentCloudCompute = nullptr;
		// Of worlds with round bodies, each made on first use.
		//@{
		SDL_GPUComputePipeline *PlanetEnvironmentCompute = nullptr;
		TargetPipeline PlanetSkyPipeline;
		TargetPipeline CapturePlanetSkyPipeline;
		PlanetClouds PlanetWeather;
		// The weather round the planet that `eye` sees, where it has any.
		PlanetClouds::Bound PlanetWeatherAt(
			SDL_GPUCommandBuffer *command,
			const scene::Environment &environment,
			const core::Vector3 &eye,
			const scene::RoundGround *ground
		);
		//@}
		SDL_GPUComputePipeline *WeatherClockCompute = nullptr;
		SDL_GPUComputePipeline *WeatherFieldCompute = nullptr;
		SDL_GPUComputePipeline *WeatherShadowCompute = nullptr;
		SDL_GPUComputePipeline *DomeCloudShadowCompute = nullptr;
		SDL_GPUComputePipeline *WeatherSummaryCompute = nullptr;
		SDL_GPUComputePipeline *WeatherRaysCompute = nullptr;
		// Bakes a world's field into `WeatherBake`; see weather-bake.comp.
		SDL_GPUComputePipeline *WeatherBakeCompute = nullptr;
		// Bakes clipmap level 0 from it; see weather-detail.comp.
		SDL_GPUComputePipeline *WeatherDetailCompute = nullptr;
		// Fills the march's 3D binding where no world bake exists (captures).
		WeatherBake WeatherFallbackBake;
		// Linear and clamped; every weather texture read uses it. See
		// `WeatherSamplerInfo`.
		SDL_GPUSampler *WeatherSampler = nullptr;
		SDL_GPUComputePipeline *WeatherTemporalCompute = nullptr;
		SDL_GPUComputePipeline *WeatherReconstructCompute = nullptr;
		struct WeatherTemporalTarget {
			size_t Slot = 0;
			uint64_t World = 0;
			core::Name Pipeline;
			WeatherTemporalHistory History;
		};
		std::vector<WeatherTemporalTarget> WeatherTemporalTargets;
		WeatherTemporalHistory &WeatherTemporalAt(size_t slot, uint64_t world, core::Name pipeline);
		void ReleaseWeatherTemporalSlot(size_t slot);
		void ForgetWeatherTemporalWorld(uint64_t world);
		void ReleaseWeatherTemporalHistories();
		void CommitWeatherTemporalWrites(const void *command);
		void DiscardWeatherTemporalWrites(const void *command = nullptr);
		SDL_GPUComputePipeline *WeatherEvolutionCompute = nullptr;
		// Fills a weather population's precipitation map; see `PrecipitationGpu.hpp`.
		SDL_GPUComputePipeline *WeatherPrecipitationCompute = nullptr;
		std::vector<WeatherGpuGeneration> WeatherGenerations;
		// The resident weather field a pipeline keeps for one world, or null.
		// A cloud painted on the sky keeps one with no pages, for its shadow map.
		// Every pass that reads a world's field finds it here.
		WeatherGpuGeneration *WeatherFieldOf(uint64_t world, core::Name pipeline) {
			for (WeatherGpuGeneration &generation : WeatherGenerations)
				if (generation.World == world && generation.Pipeline == pipeline) return &generation;
			return nullptr;
		}
		std::vector<std::unique_ptr<WeatherPhysicalOwner>> WeatherPhysicalOwners;
		WeatherPhysicalOwner &WeatherPhysicalFor(uint64_t world, uint64_t recipeSignature);
		void PruneWeatherPhysicalOwners();
		std::vector<WeatherGpuWorldView> WeatherViews;
		bool HasPendingWeatherWork(uint64_t world = 0) const {
			for (const auto &owner : WeatherPhysicalOwners)
				if ((!world || owner->World == world) && (owner->Physical.Fence || owner->CatchupPending))
					return true;
			for (const auto &generation : WeatherGenerations)
				if ((!world || generation.World == world) &&
					(generation.Topology.WorkActive || generation.Topology.ClassificationActive ||
					 generation.TransitionAlpha < 1.0f))
					return true;
			return false;
		}
		void ForgetWeatherWorld(uint64_t world);
		// Drops every world's weather state kept under a pipeline whose graph
		// resources are being released. A generation points at that pipeline's
		// page, field and shadow resources, so one left behind would hand a
		// reinstalled pipeline of the same name freed buffers and textures.
		void ForgetWeatherPipeline(core::Name pipeline);
		void ForgetWeatherTemporalPipeline(core::Name pipeline);
		void ReleaseWeatherPipelines();

		// Each owner selects one grade. Missing owners use the engine tonemap.
		struct PostProcessVariant {
			core::Name Shader;
			assets::ContentHash CodeHash;
			TargetPipeline Pipeline;
		};
		// An authored pass: one pipeline that fills scratch and one that blends
		// over the lit image by alpha.
		struct PassVariant {
			assets::ContentHash CodeHash;
			// As `ShaderVariant::Programs` and `ShaderVariant::Users`.
			assets::ContentHash Programs;
			std::shared_ptr<const int> Users;
			TargetPipeline Scratch{};
			TargetPipeline Composite{};
			// Set instead of the two above for a compute pass.
			SDL_GPUComputePipeline *Compute = nullptr;
			// The named images the pass reads, bound after the G-buffer.
			std::vector<core::Name> Images;
		};
		std::unordered_map<uint64_t, PassVariant> PassPipelines;
		void ReleasePass(PassVariant &variant);
		// As `DescribeVariant` and `InstallVariant`, for an authored pass.
		std::optional<ShaderBuild> DescribePass(
			PassVariant &variant, const core::Name &name, std::span<const uint32_t> spirv, bool compute
		);
		bool InstallPass(Renderer &renderer, uint64_t key, PassVariant &variant, ShaderBuild &build);
		// Puts a built variant in place of the one the key has.
		void PutPass(Renderer &renderer, uint64_t key, PassVariant variant);
		std::unordered_map<uint64_t, assets::ContentHash> PassRefusals;
		std::array<scene::ResolvedPass, scene::MAX_RENDER_PASSES> Passes{};
		size_t PassCount = 0;
		std::unordered_map<uint32_t, PostProcessVariant> PostProcessPipelines;
		std::optional<ShaderBuild>
		DescribeGrade(PostProcessVariant &variant, const core::Name &name, std::span<const uint32_t> spirv);
		bool InstallGrade(
			Renderer &renderer, core::Name owner, const PostProcessVariant &variant, ShaderBuild &build
		);

		struct NamedTexture {
			SDL_GPUTexture *Texture = nullptr;
			uint32_t Width = 0;
			uint32_t Height = 0;
			SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;

			bool IsValid() const {
				return Texture != nullptr && Width > 0 && Height > 0;
			}

			// The size of its one level, or nothing without a texture.
			uint64_t Bytes() const {
				return IsValid() ? SDL_CalculateGPUTextureFormatSize(Format, Width, Height, 1) : 0;
			}
		};

		// The size and format of every renderer-owned image. A change remakes them.
		struct PbrDimensions {
			uint32_t TargetWidth = 0;
			uint32_t TargetHeight = 0;
			uint32_t ViewWidth = 0;
			uint32_t ViewHeight = 0;
			uint32_t LinearWidth = 0;
			uint32_t LinearHeight = 0;
			uint32_t OcclusionWidth = 0;
			uint32_t OcclusionHeight = 0;
			uint32_t LitWidth = 0;
			uint32_t LitHeight = 0;
			bool FirstSurfaceValidity = false;
			bool SecondSurface = false;
			bool CameraMotion = false;
			// Whether ambient occlusion traces into a half-resolution target first.
			bool HalfOcclusion = false;
			ViewImageFormats Formats;

			bool operator==(const PbrDimensions &) const = default;
		};

		struct PbrSlot {
			// The format of the depth buffer `SecondSurfaceDepth` was peeled from.
			SDL_GPUTextureFormat PeeledDepth = SDL_GPU_TEXTUREFORMAT_INVALID;
			NamedTexture Albedo;
			NamedTexture Normal;
			NamedTexture Material;
			NamedTexture Emissive;
			NamedTexture MeshUv;
			NamedTexture ObjectIds;
			NamedTexture SemanticIds;
			NamedTexture PartIds;
			// Authored passes: the lit image they read and what each leaves for the
			// next, at Lit size, made on the first frame that runs one.
			SDL_GPUTexture *PassColour = nullptr;
			std::array<SDL_GPUTexture *, 2> PassScratch{};
			// Images passes drew by `Output` name, and the part of each drawn.
			struct PassImage {
				SDL_GPUTexture *Texture = nullptr;
				glm::vec2 Scale{1.0f};
			};
			std::unordered_map<uint32_t, PassImage> PassImages;
			NamedTexture LinearDepth;
			NamedTexture FirstSurfaceValidity;
			NamedTexture CameraMotionVectors;
			glm::mat4 PreviousCameraMotionViewProjection{1.0f};
			uint64_t PreviousCameraMotionFrame = 0;
			uint64_t CameraMotionSourceFrame = 0;
			uint64_t PreviousCameraMotionWorld = 0;
			core::Name PreviousCameraMotionWorldName;
			std::string PreviousCameraTemporalId;
			uint64_t PreviousCameraTemporalSequence = 0;
			bool CameraMotionHistory = false;
			bool CameraMotionProduced = false;
			NamedTexture SecondSurfaceZ;
			NamedTexture SecondSurfaceDepth;
			NamedTexture SecondSurfaceValidity;
			NamedTexture Occlusion;
			// Half-resolution trace target, present only for `HalfOcclusion`.
			NamedTexture HalfOcclusion;
			// Kept with the allocation so a graph cache hit retains the frame that
			// actually produced this occlusion image.
			AmbientOcclusionProvenance OcclusionProvenance;
			NamedTexture Lit;
			NamedTexture SkyLit;
			SDL_GPUTexture *RefractionGuard = nullptr;
			SDL_GPUTexture *RefractionGuardDepth = nullptr;
			uint32_t RefractionGuardWidth = 0;
			uint32_t RefractionGuardHeight = 0;
			// Fog's half-size media image, made on the first frame fog draws.
			NamedTexture FogMedium;
			// The same before coloured glass: how near that is, the weather and its depths, and
			// all media. Made on the first frame that has both.
			std::array<NamedTexture, 4> HazeImages;
			// The two half-size images bloom works in, made on the first frame it draws.
			std::array<NamedTexture, 2> BloomImages;
			// `ViewRecording::AuthorDepth`: one for each depth a node of a game's own reads.
			std::vector<NamedTexture> AuthorDepths;
			PbrDimensions Dimensions;

			// Every image a graph resource may name, and the half-size occlusion.
			std::array<NamedTexture *, 18> Images() {
				return {
					&Albedo,
					&Normal,
					&Material,
					&Emissive,
					&MeshUv,
					&ObjectIds,
					&SemanticIds,
					&PartIds,
					&LinearDepth,
					&FirstSurfaceValidity,
					&CameraMotionVectors,
					&SecondSurfaceZ,
					&SecondSurfaceDepth,
					&SecondSurfaceValidity,
					&Occlusion,
					&HalfOcclusion,
					&Lit,
					&SkyLit
				};
			}

			// The image a graph role names, or null for a role held elsewhere.
			const NamedTexture *Image(ResourceRole role) const {
				switch (role) {
				case ResourceRole::Albedo:
					return &Albedo;
				case ResourceRole::Normal:
					return &Normal;
				case ResourceRole::Material:
					return &Material;
				case ResourceRole::Emissive:
					return &Emissive;
				case ResourceRole::MeshUv:
					return &MeshUv;
				case ResourceRole::ObjectIds:
					return &ObjectIds;
				case ResourceRole::SemanticIds:
					return &SemanticIds;
				case ResourceRole::PartIds:
					return &PartIds;
				case ResourceRole::LinearDepth:
					return &LinearDepth;
				case ResourceRole::FirstSurfaceValidity:
					return &FirstSurfaceValidity;
				case ResourceRole::CameraMotionVectors:
					return &CameraMotionVectors;
				case ResourceRole::SecondSurfaceZ:
					return &SecondSurfaceZ;
				case ResourceRole::SecondSurfaceDepth:
					return &SecondSurfaceDepth;
				case ResourceRole::SecondSurfaceValidity:
					return &SecondSurfaceValidity;
				// Traced at full resolution, the trace is the finished image.
				case ResourceRole::OcclusionTrace:
					return HalfOcclusion.IsValid() ? &HalfOcclusion : &Occlusion;
				case ResourceRole::Occlusion:
					return &Occlusion;
				case ResourceRole::Lit:
				case ResourceRole::VolumeLit:
					return &Lit;
				case ResourceRole::SkyLit:
					return &SkyLit;
				default:
					return nullptr;
				}
			}
		};

		std::vector<PbrSlot> PbrSlots;

		PbrSlot &PbrAt(size_t slot) {
			if (PbrSlots.size() <= slot) {
				PbrSlots.resize(slot + 1);
			}
			return PbrSlots[slot];
		}

		bool EnsurePbr(size_t slot, const PbrDimensions &dimensions);
		bool EnsureRefractionGuard(PbrSlot &slot, uint32_t width, uint32_t height);
		// Makes an image a node keeps for itself, such as `PbrSlot::FogMedium`, exactly this
		// large. It is drawn into and sampled, and what `also` says.
		bool EnsureNodeImage(
			NamedTexture &image,
			uint32_t width,
			uint32_t height,
			SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
			SDL_GPUTextureUsageFlags also = 0
		);
		// An image in the window's format for an interface hook that draws in no
		// other, made when a graph first asks for another. One serves every view.
		SDL_GPUTexture *EnsureInterfaceImage(uint32_t width, uint32_t height);
		NamedTexture InterfaceImage;
		// What interface passes borrow, one for each window format and glyph size in use.
		struct LentInterface {
			float PixelSize = 0.0f;
			std::shared_ptr<InterfaceKit> Kit;
		};
		std::vector<LentInterface> InterfaceKits;
		void ReleasePbr(PbrSlot &slot);

		// Graph-owned history images hold each world's sky and cloud layers. This
		// cache only records their completed content signatures, so regeneration
		// is skipped until an authored provider or resident source handle changes.
		struct EnvironmentTarget {
			SDL_GPUTexture *SkyTarget = nullptr;
			SDL_GPUTexture *CloudTarget = nullptr;
			// What lies past the air in a cloud target that has the sky of a planet.
			SDL_GPUTexture *Space = nullptr;
			GraphHistoryGeneration Sky;
			GraphHistoryGeneration Cloud;
		};

		std::vector<EnvironmentTarget> Environments;
		bool RecordEnvironmentSkybox(
			const scene::Environment &environment,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *destination,
			uint32_t width,
			uint32_t height,
			uint32_t &dispatches,
			const std::function<void()> &beginWork
		);
		bool RecordEnvironmentClouds(
			const scene::Environment &environment,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *source,
			SDL_GPUTexture *destination,
			uint32_t width,
			uint32_t height,
			uint32_t &dispatches,
			bool opaqueSkySource,
			const std::function<void()> &beginWork,
			bool weatherIntegrationEnabled = false
		);
		// The sky of a planet around the eye of `place`, in the place of the clouds. `space` is what
		// lies past its air.
		bool RecordPlanetEnvironment(
			const PlaceRows &place,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *space,
			SDL_GPUTexture *destination,
			uint32_t width,
			uint32_t height,
			uint32_t &dispatches,
			const std::function<void()> &beginWork
		);
		// The `space` of an image made by that, or null.
		SDL_GPUTexture *SpaceOf(SDL_GPUTexture *environment) const;
		bool IsBlackEnvironment(
			const scene::Environment &environment, const void *command, SDL_GPUTexture *texture
		) const;
		// Changes when what an environment image holds does. Zero for one nothing wrote.
		uint64_t EnvironmentSignature(const void *command, SDL_GPUTexture *texture) const;
		void ReleaseEnvironments();
		// Drops the signatures recorded for a graph image about to be released,
		// so a closed world's sky does not stay listed and a later image at the
		// same address does not inherit them.
		void ForgetEnvironmentTexture(SDL_GPUTexture *texture);
		void CommitEnvironmentWrites(SDL_GPUCommandBuffer *command);
		void DiscardEnvironmentWrites(SDL_GPUCommandBuffer *command = nullptr);

		// Owns every graph-declared resource and its deferred retirement state.
		// A resource moves from allocation, through a submitted command, to either
		// reusable history or explicit release. Keeping that lifecycle together
		// prevents a pipeline replacement, a world teardown, or a cancelled image
		// readback from leaving one half of an allocation behind.
		struct GraphResourceCache {
			// Graph targets are isolated by the pipeline that declared them and by
			// the scope that produced them. A view target belongs to a viewport slot,
			// while world work belongs to the caller's stable world key.
			struct GraphTarget {
				core::Name Pipeline;
				core::Name Resource;
				graph::NodeScope Scope = graph::NodeScope::Frame;
				uint64_t Owner = 0;
				SDL_GPUTexture *Texture = nullptr;
				SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
				uint32_t Width = 0;
				uint32_t Height = 0;
				uint64_t HistorySignature = 0;
				bool HistoryReady = false;
				// `FrameCounter` when the texture was last handed out. See
				// `ReleaseIdleFrameTargets`.
				uint64_t UsedFrame = 0;
			};

			std::vector<GraphTarget> Targets;
			// A world-scoped graph owner uses a process-local id. Keep its stable name
			// so ForgetWorld cannot retire another world's resources on a bad match.
			std::unordered_map<uint64_t, core::Name> WorldNames;

			// A history image becomes readable only after the command buffer that wrote
			// it has entered the queue. Batched views share one command buffer, so this
			// state belongs to the renderer rather than one view recording.
			struct PendingGraphHistoryWrite {
				const InstalledPipeline *Pipeline = nullptr;
				SDL_GPUCommandBuffer *Command = nullptr;
				core::Name Resource;
				graph::NodeScope Scope = graph::NodeScope::Frame;
				uint64_t Owner = 0;
				uint64_t Signature = 0;
				bool Submitted = false;
			};

			std::vector<PendingGraphHistoryWrite> PendingHistoryWrites;

			// Buffer resources use the same ownership key as images. A graph can name
			// the same buffer in several views without letting one view overwrite another.
			struct GraphBuffer {
				core::Name Pipeline;
				core::Name Resource;
				graph::NodeScope Scope = graph::NodeScope::Frame;
				uint64_t Owner = 0;
				SDL_GPUBuffer *Buffer = nullptr;
				uint32_t Bytes = 0;
				SDL_GPUBufferUsageFlags Usage = 0;
			};

			std::vector<GraphBuffer> Buffers;

			struct ResourcePreviewTarget {
				ResourcePreviewRoute Route;
				std::array<SDL_GPUTexture *, 2> Textures{};
				ResourcePreviewSlots Slots;
				bool ReverseSpectrum = false;
				bool Refresh = true;
			};

			std::vector<ResourcePreviewTarget> Previews;

			// Resource-image requests share frame submission fences with retained
			// scene frames, so their slots and fence ledger are one ownership unit.
			static constexpr size_t RESOURCE_IMAGE_CAPACITY = 12;
			struct StagedSceneFrame {
				size_t Slot = 0;
				uint32_t Frame = 0;
				uint64_t Sequence = 0;
			};
			struct StagedSpatialDepth {
				size_t Slot = 0;
				SpatialDepthFrameKey Key;
				bool Publishable = false;
			};
			struct PendingSceneSubmission {
				SDL_GPUFence *Fence = nullptr;
				std::vector<StagedSceneFrame> Frames;
				std::vector<StagedSpatialDepth> SpatialDepths;
				std::array<uint32_t, RESOURCE_IMAGE_CAPACITY> Images{};
				uint32_t ImageCount = 0;
			};
			enum class ResourceImagePhase : uint8_t { Free, Queued, Recorded, Submitted, Ready };
			struct ResourceImageSlot {
				ResourceImagePhase Phase = ResourceImagePhase::Free;
				ResourceImage Image;
				SDL_GPUTexture *Resident = nullptr;
				SDL_GPUTexture *ResidentDepth = nullptr;
				SDL_GPUTexture *ResidentNormal = nullptr;
				SDL_GPUTexture *ResidentAmbientResponse = nullptr;
				SDL_GPUTexture *ResidentLightingBaseline = nullptr;
				SDL_GPUTexture *ResidentDirectionalResponse = nullptr;
				SDL_GPUTransferBuffer *Transfer = nullptr;
				uint32_t TransferBytes = 0;
				uint32_t TransferStride = 0;
				uint32_t DepthStride = 0;
				uint32_t DepthOffset = 0;
				uint32_t NormalStride = 0, NormalOffset = 0;
				uint32_t AmbientResponseStride = 0, AmbientResponseOffset = 0;
				uint32_t LightingBaselineStride = 0, LightingBaselineOffset = 0;
				uint32_t DirectionalResponseStride = 0, DirectionalResponseOffset = 0;
				bool Cancelled = false;
			};
			struct ResidentImagePair {
				SDL_GPUTexture *Colour = nullptr;
				SDL_GPUTexture *Depth = nullptr;
				SDL_GPUTexture *Normal = nullptr;
				SDL_GPUTexture *AmbientResponse = nullptr;
				SDL_GPUTexture *LightingBaseline = nullptr;
				SDL_GPUTexture *DirectionalResponse = nullptr;
				uint32_t Width = 0, Height = 0;
			};

			std::array<ResourceImageSlot, RESOURCE_IMAGE_CAPACITY> Images;
			std::array<ResidentImagePair, 4> ResidentImageCache{};
			size_t NextResidentCache = 0;
			uint64_t NextResourceImageToken = 1;
			std::vector<StagedSceneFrame> StagedSceneFrames;
			std::vector<StagedSpatialDepth> StagedSpatialDepths;
			std::vector<PendingSceneSubmission> PendingSceneSubmissions;
			std::vector<SDL_GPUTexture *> RetiredTextures;
		};
		using GraphTarget = GraphResourceCache::GraphTarget;
		using PendingGraphHistoryWrite = GraphResourceCache::PendingGraphHistoryWrite;
		using GraphBuffer = GraphResourceCache::GraphBuffer;
		using ResourcePreviewTarget = GraphResourceCache::ResourcePreviewTarget;
		using StagedSceneFrame = GraphResourceCache::StagedSceneFrame;
		using PendingSceneSubmission = GraphResourceCache::PendingSceneSubmission;
		using StagedSpatialDepth = GraphResourceCache::StagedSpatialDepth;
		using ResourceImageSlot = GraphResourceCache::ResourceImageSlot;
		using ResourceImagePhase = GraphResourceCache::ResourceImagePhase;
		using ResidentImagePair = GraphResourceCache::ResidentImagePair;
		static constexpr size_t RESOURCE_IMAGE_CAPACITY = GraphResourceCache::RESOURCE_IMAGE_CAPACITY;
		GraphResourceCache GraphResources;

		// One device owner accounts for ordinary graph buffers and every compute VM.
		std::shared_ptr<ScriptComputeBridge> ComputeRegistry{};
		// The post-skin deformation stage, created with the device.
		std::unique_ptr<MeshDeformStage> MeshDeform{};
		uint64_t GraphBufferBytes() const;
		uint64_t ComputeBufferBytes() const;
		// Bound unchecked width, height and stride before resource allocation.
		static constexpr uint64_t MAX_GRAPH_BUFFER_BYTES = 64u * 1024u * 1024u;
		static constexpr uint64_t MAX_GRAPH_BUFFER_TOTAL_BYTES = 256u * 1024u * 1024u;
		// The images whose size a render graph decides, over every view.
		uint64_t GraphImageBytes() const;
		// Whether a graph may have an image of this size beside `held` bytes of others.
		// Says why not in the log.
		static bool AdmitsGraphImage(
			core::Name name, SDL_GPUTextureFormat format, uint32_t width, uint32_t height, uint64_t held
		);
		static constexpr uint64_t MAX_GRAPH_IMAGE_BYTES = 1024u * 1024u * 1024u;
		static constexpr uint64_t MAX_GRAPH_IMAGE_TOTAL_BYTES = 4 * MAX_GRAPH_IMAGE_BYTES;
		struct TessellationState {
			SDL_GPUBuffer *Plans = nullptr;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			SDL_GPUComputePipeline *Compute = nullptr;
			uint32_t Capacity = 0;
			uint32_t Count = 0;
			bool Fallback = false;
			std::vector<GpuTessellationPlan> Entries;
		};
		TessellationState Tessellation;

		graph::NodeScope ResourceScope(const InstalledPipeline &pipeline, graph::ResourceId resource) const;
		NamedTexture FindGraphTarget(
			const InstalledPipeline &pipeline, core::Name resource, graph::NodeScope scope, uint64_t owner
		) const;
		NamedTexture FindGraphHistoryForRead(
			const InstalledPipeline &pipeline,
			core::Name resource,
			graph::NodeScope scope,
			uint64_t owner,
			uint64_t signature
		) const;
		NamedTexture FindCurrentGraphHistoryWrite(
			const InstalledPipeline &pipeline,
			SDL_GPUCommandBuffer *readCommand,
			core::Name resource,
			graph::NodeScope scope,
			uint64_t owner
		) const;
		void CommitGraphHistoryWrite(
			const InstalledPipeline &pipeline,
			core::Name resource,
			graph::NodeScope scope,
			uint64_t owner,
			uint64_t signature
		);
		void StageGraphHistoryWrite(
			const InstalledPipeline &pipeline,
			SDL_GPUCommandBuffer *command,
			core::Name resource,
			graph::NodeScope scope,
			uint64_t owner,
			uint64_t signature
		);
		void CommitPendingGraphHistoryWrites(SDL_GPUCommandBuffer *command);
		void DiscardPendingGraphHistoryWrites(SDL_GPUCommandBuffer *command = nullptr);
		void ClearSubmittedGraphHistoryWrites();
		core::Name GraphTargetName(const InstalledPipeline &pipeline, core::Name resource) const;
		// Makes room for a frame-wide target at a new extent without releasing
		// the extent it has. Returns true when an earlier extent that matches was
		// swapped into `current`; otherwise `current`'s texture has been set
		// aside as a later row and the caller creates a new one. The target list
		// may grow, so `current` must not be used after a false return.
		bool RetainFrameTargetExtent(
			GraphTarget &current, SDL_GPUTextureFormat format, uint32_t width, uint32_t height
		);
		// Makes `texture` the image of a key that holds several, so that every lookup finds
		// it. One that is null or not there leaves the key without an image, with the
		// others kept as later rows.
		void ShowGraphTarget(
			const InstalledPipeline &pipeline,
			core::Name resource,
			graph::NodeScope scope,
			uint64_t owner,
			SDL_GPUTexture *texture
		);
		// Frees one image of a graph and the row that held it.
		void ReleaseGraphTarget(SDL_GPUTexture *texture);
		// The device format a graph image is held in.
		SDL_GPUTextureFormat
		StoredFormat(const InstalledPipeline &pipeline, graph::ResourceId resource) const;

		// Attachment formats a node draws into, beside the ones its recipes were
		// written for.
		struct PipelineTwin {
			core::Name Node;
			TargetFormats Kept = 0;
			TargetFormats Stored = 0;
			// Whether only the shaders of a world's materials are drawn so. The engine's own
			// pipelines have these formats from the start.
			bool Materials = false;
		};

		// Every pair of formats a document's passes need that differ. Empty for a
		// document that asks for no precision.
		std::vector<PipelineTwin> TwinsOf(const InstalledPipeline &pipeline) const;

		// Builds the pipelines a document needs at its own precisions.
		//
		// @param offender The node whose pipeline the device refused.
		// @return `false` when it refused one.
		bool WarmPipeline(const InstalledPipeline &pipeline, core::Name &offender);

		// `WarmPipeline` for every installed document, after a shader was added.
		void WarmInstalled();

		// Has `build` make the twins every installed document needs of its pipelines, so
		// that `WarmInstalled` finds them there.
		void AddTwins(ShaderBuild &build) const;

		NamedTexture EnsureGraphTarget(
			const InstalledPipeline &pipeline,
			graph::ResourceId resource,
			uint64_t owner,
			uint32_t viewWidth,
			uint32_t viewHeight,
			bool authoredExtent = false
		);
		SDL_GPUBuffer *FindGraphBuffer(
			const InstalledPipeline &pipeline, core::Name resource, graph::NodeScope scope, uint64_t owner
		) const;
		SDL_GPUBuffer *EnsureGraphBuffer(
			const InstalledPipeline &pipeline,
			graph::ResourceId resource,
			uint64_t owner,
			uint32_t viewWidth,
			uint32_t viewHeight,
			uint64_t actualBytes = 0
		);

		struct GraphRasterPipeline {
			core::Name Pipeline;
			core::Name Node;
			std::vector<SDL_GPUTextureFormat> Formats;
			uint32_t Samplers = 0;
			TargetPipeline Handle;
		};

		struct GraphComputePipeline {
			core::Name Pipeline;
			core::Name Node;
			uint32_t Samplers = 0;
			uint32_t Storage = 0;
			uint32_t ReadStorage = 0;
			uint32_t Uniforms = 0;
			uint32_t LocalX = 1;
			uint32_t LocalY = 1;
			uint32_t LocalZ = 1;
			SDL_GPUComputePipeline *Handle = nullptr;
		};

		std::vector<GraphRasterPipeline> GraphRasterPipelines;
		std::vector<GraphComputePipeline> GraphComputePipelines;
		struct GraphCaptureReceipt {
			core::Name Pipeline;
			core::Name Node;
			std::string Path;
		};
		std::vector<GraphCaptureReceipt> GraphCaptureReceipts;
		std::unordered_map<std::string, uint64_t> GraphCaptureFrames;

		// Cooked shader assets registered for graph nodes, by name then stage.
		// See `Renderer::AddGraphShader`.
		struct GraphShaderModule {
			ShaderStage Stage = ShaderStage::Fragment;
			std::string EntryPoint;
			std::vector<uint8_t> SpirV;
		};
		std::unordered_map<std::string, std::vector<GraphShaderModule>> GraphShaders;

		// Releases every cached graph raster and compute pipeline, so nodes
		// rebuild against changed graph shaders. Targets and buffers stay.
		void ReleaseGraphPipelines();

		// The words or text a node's stage runs. False, with a warning, when there is
		// none or it reads past `slots`.
		bool GraphShaderCode(
			const graph::Node &node,
			ShaderStage stage,
			const ShaderSlots &slots,
			std::vector<uint8_t> &bytes,
			std::string &entryPoint
		) const;
		SDL_GPUGraphicsPipeline *GraphRasterFor(
			const InstalledPipeline &pipeline,
			const graph::Node &node,
			std::span<const SDL_GPUTextureFormat> formats,
			uint32_t samplers
		);
		SDL_GPUComputePipeline *GraphComputeFor(
			const InstalledPipeline &pipeline,
			const graph::Node &node,
			uint32_t samplers,
			uint32_t storage,
			uint32_t readStorage,
			uint32_t uniforms,
			uint32_t localX,
			uint32_t localY,
			uint32_t localZ
		);
		// What a replaced frame hands on to the next one. Everything else it retained is
		// released, so history restarts wherever what feeds it changed.
		struct KeptGraphState {
			// Resources whose history still means the same thing.
			std::vector<core::Name> History;
			// The baked weather volume and its buffers, and the clouds' own temporal
			// history.
			bool WeatherField = false;
			bool WeatherHistory = false;

			bool Keeps(core::Name resource) const {
				return std::find(History.begin(), History.end(), resource) != History.end();
			}
		};
		static KeptGraphState KeptAcross(const InstalledPipeline &before, const InstalledPipeline &after);
		void ReleaseGraphState(core::Name pipeline) {
			ReleaseGraphState(pipeline, KeptGraphState());
		}
		void ReleaseGraphState(core::Name pipeline, const KeptGraphState &kept);
		void ReleaseAllGraphState();

		// The same geometry and the same shaders as the opaque pipeline, with
		// blending on and depth writes off. Two pipelines rather than one with
		// a uniform, because blend state is baked into a pipeline on every
		// modern API and cannot be changed by a draw call.
		TargetPipeline TransparentPipeline;

		// The transparent node copies its completed opaque input before drawing
		// this tail. Transmission samples that immutable copy, never the target it
		// is blending into, which avoids a read/write feedback loop.
		SDL_GPUTexture *RefractionTexture = nullptr;
		SDL_GPUTexture *RefractionGuardTexture = nullptr;
		// Whether that is what rays found at the glass, and not a wider picture to bend.
		bool RefractionGuardTraced = false;
		// What clear things take of what is seen through them, while a pass draws with it. See
		// `nodes/EyeTint.hpp`. Null leaves each pane to colour what is behind it alone.
		SDL_GPUTexture *ClearTakes = nullptr;
		// With that, the media before the nearest clear thing that has a colour, or null. See
		// `ViewRecording::RecordHazeBefore`.
		SDL_GPUTexture *HazeBefore = nullptr;
		SDL_GPUSampler *RefractionSampler = nullptr;

		// The ground grid, drawn in the transparent pass. See `grid.frag`: a
		// fullscreen triangle that finds the ground plane per pixel and draws
		// over opaque parts with no depth test. Null when the shader failed to
		// build, which disables the grid and nothing else.
		TargetPipeline GridPipeline;
		TargetPipeline HdrGridPipeline;
		// Grid-only composition reads the immutable colour in one draw.
		TargetPipeline HdrGridCompositePipeline;

		// --- shader variants --------------------------------------------------
		//
		// **A pipeline per named shader, per family, and no more general than
		// that.** `scene::MaterialRef::Shader` selects a *fragment* shader -
		// `scene::ShaderSource` says why only that stage - so a variant is the
		// opaque and transparent pipelines with one shader object swapped and
		// everything else identical. The vertex layout, the depth state and the
		// blend state are the renderer's and stay the renderer's.
		//
		// Blend state and attachment format are baked into each pipeline, so
		// opaque and transparent draws each have display and HDR variants.
		//
		// **The shadow pass has no variant and must not grow one.** It writes
		// depth and no colour, so a fragment shader that computed a colour would
		// cost a pass over the whole scene to produce nothing.
		//
		// This is a table of *substitutions*, not the beginning of a render
		// graph. When the node system arrives it is what says which shader a
		// pass wants, and this table becomes the backend that answers - so do
		// not grow a second way to describe a frame here in the meantime.
		struct ShaderVariant {
			assets::ContentHash CodeHash;
			// Every word its pipelines were made of, for owners that share them. Zero when they
			// are the variant's alone.
			assets::ContentHash Programs;
			// Counts the owners that share the pipelines, the last of which releases them.
			std::shared_ptr<const int> Users;
			// For a device without half float targets. Others keep the four for light, and a
			// document that draws materials straight to display colour gets their twins.
			TargetPipeline Opaque;
			TargetPipeline Transparent;
			TargetPipeline HdrOpaque;
			TargetPipeline HdrTransparent;
			TargetPipeline PackedOpaque;
			TargetPipeline PackedTransparent;
			TargetPipeline PackedHdrOpaque;
			TargetPipeline PackedHdrTransparent;
			// A surface's own G-buffer draw; null for a whole program, which is
			// drawn lit ahead of the pass.
			TargetPipeline GBuffer;
			TargetPipeline PackedGBuffer;
			// Whether a surface has a `Vertex` hook.
			bool Moves = false;
			// Whether that hook may put vertices elsewhere, and not only hand values on.
			bool Places = false;
			// Whether it may cast another outline than its mesh and its picture say. Then it has
			// shadow pipelines of its own.
			bool Outlines = false;
			TargetPipeline Shadow;
			TargetPipeline PackedShadow;
			// The motion image's, of a hook that puts vertices elsewhere; see
			// `VertexStage`.
			TargetPipeline Velocity;
			TargetPipeline PackedVelocity;
			// Whether the box and the row of an instance do not say where it is drawn.
			bool Deformed() const {
				return Places;
			}
			// Whether that goes for its shadow as well: a coat stands off its skin and casts none.
			bool BendsShadow() const {
				return Places && Outlines;
			}
			// Which authored texture slots are arrays; see `MaterialArraySlots`.
			uint8_t ArraySlots = 0;
			// How it is drawn in layers, and the pipelines that stand its edges up at the
			// silhouette: into one colour and into the G-buffer. See `fin-corner.glsl`.
			scene::SurfaceShells Shells;
			TargetPipeline Fin;
			TargetPipeline PackedFin;
			TargetPipeline FinGBuffer;
			TargetPipeline PackedFinGBuffer;
			// Drawn ahead of the G-buffer rather than in it.
			bool DrawnAhead() const {
				return HdrOpaque != nullptr && GBuffer == nullptr;
			}
			// Every pipeline the variant may hold, some of them null.
			std::array<TargetPipeline *, 18> Pipelines() {
				return {
					&Opaque,
					&Transparent,
					&HdrOpaque,
					&HdrTransparent,
					&PackedOpaque,
					&PackedTransparent,
					&PackedHdrOpaque,
					&PackedHdrTransparent,
					&GBuffer,
					&PackedGBuffer,
					&Shadow,
					&PackedShadow,
					&Velocity,
					&PackedVelocity,
					&Fin,
					&PackedFin,
					&FinGBuffer,
					&PackedFinGBuffer
				};
			}
		};

		// A material name resolves within its residency owner.
		static uint64_t ShaderVariantKey(core::Name name, core::Name owner) {
			return (uint64_t(owner.Id()) << 32) | name.Id();
		}
		std::unordered_map<uint64_t, ShaderVariant> ShaderVariants;

		// Lens pipelines are separate from material variants because their fixed
		// fragment interface samples scene images rather than material textures.
		struct LensVariant {
			assets::ContentHash CodeHash;
			TargetPipeline Pipeline;
		};
		std::unordered_map<uint64_t, LensVariant> LensPipelines;
		struct PortalLensProgramBinding {
			core::Name Shader;
			assets::ContentHash Hash;
			TargetPipeline Pipeline{};
			bool operator==(const PortalLensProgramBinding &other) const {
				return Shader == other.Shader && Hash == other.Hash;
			}
		};
		struct PortalLensProgramGroup {
			uint64_t Token = 0;
			size_t References = 0;
			std::vector<PortalLensProgramBinding> Bindings;
		};
		// Captured programs have independent residency from authored world namespaces.
		std::array<PortalLensProgramGroup, 256> PortalLensPrograms;
		TargetPipeline CreateLensPipeline(core::Name name, std::span<const uint32_t> spirv);
		std::optional<ShaderBuild>
		DescribeLens(LensVariant &variant, const core::Name &name, std::span<const uint32_t> spirv);
		bool InstallLens(Renderer &renderer, uint64_t key, const LensVariant &variant, ShaderBuild &build);
		// A pass over the whole target with `overlay.vert`, as a lens and a grade are.
		std::optional<ShaderBuild> DescribeScreen(
			TargetPipeline &slot,
			std::string subject,
			std::span<const uint32_t> spirv,
			const ShaderSlots &slots,
			SDL_GPUTextureFormat format
		);

		// Failed material, lens and grade attempts are bounded by current owner demand.
		std::array<std::unordered_map<uint64_t, assets::ContentHash>, 3> ShaderRefusals;

		// Authored materials borrow the vertex stages owned by PipelineShaders.
		SDL_GPUShader *OpaqueVertexShader = nullptr;
		SDL_GPUShader *PackedOpaqueVertexShader = nullptr;

		// The two descriptors a variant is derived from, kept whole.
		//
		// **Members rather than the locals `CreatePipelines` builds**, because a
		// `SDL_GPUGraphicsPipelineCreateInfo` is a struct of *pointers* into
		// arrays the caller owns - so keeping the info and letting the arrays go
		// out of scope is a dangling read at the next `AddShader`. The arrays
		// live here and the infos point at them.
		//@{
		SDL_GPUVertexBufferDescription VariantBuffers[1]{};
		SDL_GPUVertexAttribute VariantAttributes[5]{};
		SDL_GPUColorTargetDescription VariantOpaqueTarget{};
		SDL_GPUColorTargetDescription VariantBlendedTarget{};
		std::array<SDL_GPUColorTargetDescription, 8> VariantGBufferTargets{};
		SDL_GPUGraphicsPipelineCreateInfo VariantOpaqueInfo{};
		// The shadow pipeline's description and fragment stage, for a surface
		// whose `Vertex` hook moves its shadow.
		SDL_GPUGraphicsPipelineCreateInfo VariantShadowInfo{};
		SDL_GPUShader *ShadowFragmentShader = nullptr;
		SDL_GPUGraphicsPipelineCreateInfo VariantBlendedInfo{};
		bool VariantsReady = false;
		//@}

		// What a `Content` hook shader is drawn with: its own particle, field
		// and cloud programs, built from the engine pipelines' descriptions
		// below. Particles index blended, additive, HDR blended, HDR additive;
		// fields SDR then HDR.
		struct ContentVariant {
			assets::ContentHash CodeHash;
			std::array<TargetPipeline, 4> Particle{};
			std::array<TargetPipeline, 2> Field{};
			SDL_GPUComputePipeline *Clouds = nullptr;
			SDL_GPUComputePipeline *WeatherClouds = nullptr;
			// Transparent-layer particles: nearest, blended, additive. Built from
			// `LayerSpirV` on first use.
			std::array<TargetPipeline, 3> Layer{};
			std::vector<uint32_t> LayerSpirV{};
			// The weather fallback's full-screen pass.
			TargetPipeline WeatherFallback{};
		};
		std::unordered_map<uint64_t, ContentVariant> ContentVariants;
		// The hook variant for `shader` in `owner`'s namespace, or null.
		const ContentVariant *ContentVariantFor(core::Name shader, core::Name owner) const;
		// The shader namespace of the view being recorded, for content hooks.
		core::Name ActiveShaderOwner;
		void ReleaseContentVariant(ContentVariant &variant);
		// @param programs In `ContentProgram` order.
		std::optional<ShaderBuild> DescribeContent(
			ContentVariant &variant,
			const core::Name &name,
			std::span<const std::span<const uint32_t>> programs
		);
		bool InstallContent(Renderer &renderer, uint64_t key, ContentVariant &variant, ShaderBuild &build);
		std::array<TargetPipeline, 3> ParticleLayerPipelines(
			SDL_GPUShader *vertex,
			SDL_GPUShader *fragment,
			SDL_GPUTextureFormat colour,
			SDL_GPUTextureFormat depth
		);
		// The transparent-layer particle pipelines of hook `shader`, built on
		// first use since the layer itself is; null when it has none.
		const ContentVariant *ContentLayerFor(core::Name shader);
		// The weather reconstruction a cloud with hook `shader` composites with.
		SDL_GPUComputePipeline *WeatherReconstructFor(core::Name shader) const {
			const ContentVariant *content = ContentVariantFor(shader, ActiveShaderOwner);
			return content != nullptr && content->WeatherClouds != nullptr ? content->WeatherClouds
																		   : WeatherReconstructCompute;
		}

		// The engine particle and field descriptions a content variant copies,
		// with the arrays they point into, for `VariantOpaqueInfo`'s reason.
		//@{
		SDL_GPUShader *ParticleVertexShader = nullptr;
		SDL_GPUShader *FieldVertexShader = nullptr;
		SDL_GPUVertexBufferDescription ContentParticleBuffers[1]{};
		SDL_GPUVertexAttribute ContentParticleAttributes[5]{};
		SDL_GPUColorTargetDescription ContentParticleTargets[2]{};
		SDL_GPUGraphicsPipelineCreateInfo ContentParticleInfo{};
		SDL_GPUVertexBufferDescription ContentFieldBuffers[1]{};
		SDL_GPUVertexAttribute ContentFieldAttributes[2]{};
		SDL_GPUColorTargetDescription ContentFieldTarget{};
		SDL_GPUGraphicsPipelineCreateInfo ContentFieldInfo{};
		//@}

		// Which family the open pass last bound, so `DrawSlots` knows which
		// variant a slot's shader means and what to put back afterwards.
		enum class PipelineFamily : uint8_t {
			// Anything with no variants: the shadow, overlay, particle and
			// ribbon passes. A slot's shader is ignored while one is bound.
			Other,
			// The maps of the sun, of the rain and of lamps: the engine's pipeline, or a
			// deforming surface's own.
			Shadow,
			GBuffer,
			DepthPeel,
			Opaque,
			Transparent,
			HdrOpaque,
			HdrTransparent,
			// The motion image: the engine's pipeline, or a deforming surface's own.
			Velocity,
		};

		PipelineFamily ActiveFamily = PipelineFamily::Other;
		TargetPipeline ActivePipeline;
		// The formats of the pass `ActivePipeline` was bound in.
		TargetFormats ActiveFormats = 0;

		// While `HoldDrawPipelines` is set, `DrawSlots` leaves the last
		// pipeline it chose bound in `HeldDrawPipeline` rather than binding
		// `ActivePipeline` again, and starts the next call from it, so a run of
		// calls that all pick the same variant binds it once. Only for a caller
		// that issues nothing but `DrawSlots`, uniform pushes and queries in
		// between; `ReleaseDrawPipelines` puts the pass's own pipeline back.
		bool HoldDrawPipelines = false;
		TargetPipeline HeldDrawPipeline;
		void ReleaseDrawPipelines(SDL_GPURenderPass *pass) {
			if (HeldDrawPipeline != nullptr && HeldDrawPipeline != ActivePipeline &&
				ActivePipeline != nullptr) {
				Graphics.Bind(pass, ActivePipeline, ActiveFormats);
			}
			HoldDrawPipelines = false;
			HeldDrawPipeline = {};
		}

		// The submission order, rebuilt each frame and kept so it is not
		// reallocated per frame. See `scene::OrderForDrawing`.
		std::vector<uint32_t> DrawOrder;
		scene::LookGrouping Looks;

		// Entity-list and viewpoint storage belongs to the renderer rather than one
		// `RenderView` call. Filter chains clear their contents between views while
		// retaining the capacity paid for by the largest view seen so far.
		graph::EntityFlow GraphEntities;
		graph::Viewpoints GraphViewpoints;

		// Indices surviving culling.
		std::vector<uint32_t> Visible;
		// Camera and portal selection borrow input or Drawable during synchronous Begin/Finish.
		std::span<const scene::DrawInstance> VisibleInstances;

		// The whole draw list, ordered for the surface camera. What the shadow
		// pass and the surface pass draw, because neither is the eye's: a caster
		// off screen still shadows, and a mirror shows what is behind the
		// viewer.
		//
		// Borrows the view's rows during synchronous Begin/Finish, as
		// `VisibleInstances` does. `SceneInstanceRows` holds a copy only when a
		// row must change first (a skin range past the palette, or a throat
		// rider moved to its apparent place): at 100,000 rows the copy cost 3 ms.
		std::span<const scene::DrawInstance> SceneInstances;
		std::vector<scene::DrawInstance> SceneInstanceRows;
		// Watches the row and slot arrays that are filled anew each view. See `TrimViewRows`.
		ScratchTrim ViewRowTrim;
		std::vector<core::CFrame> SceneJointFrames;

		// The instances whose geometry has arrived, which is what every pass
		// below works from. See the filter in `Render` for why an instance
		// naming an absent mesh is dropped rather than drawn as a cube.
		//
		// Kept on the state rather than made per frame, so a steady scene stops
		// allocating after its first one - the rule every buffer here follows.
		std::vector<scene::DrawInstance> Drawable;
		std::vector<uint32_t> DrawableHidden;
		// What a list held when it was last looked through for absent meshes and hide
		// distances. It holds while the list's caller promises the same rows and the meshes
		// held are the same, and then no row is read again. See `ViewPreparation::SelectRows`.
		struct RowFilter {
			const scene::DrawInstance *Rows = nullptr;
			size_t Count = 0;
			// The rows' revision with everything else the answer comes from, or zero.
			uint64_t Key = 0;
			// Whether every row stays. When not, `Drawable` is what is left, and `Hidden` the
			// eye-hidden rows of `HiddenOf` as indices into it.
			bool Complete = true;
			bool Hiders = false;
			std::vector<uint32_t> HiddenOf;
			std::vector<uint32_t> Hidden;
		} FilteredRows;
		// The rows that are not past their hide distance, and the eye-hidden indices
		// remapped into them. Filled only when a row carries a hide distance.
		scene::NearRows DrawableNear;
		std::vector<uint32_t> DrawableNearHidden;
		// The twins of the parts standing in doorways (`AppendDoorwayTwins`), and
		// the view's rows with them appended. Filled only when there are any.
		std::vector<scene::DrawInstance> DoorwayTwins;
		std::vector<scene::DrawInstance> DrawableTwinned;

		// The rows whose entities have a visibility row, ascending, and what list and world they
		// were looked up for. See `ViewPreparation::RowsObserved`.
		struct ObservedRowList {
			const scene::DrawInstance *Rows = nullptr;
			size_t Count = 0;
			uint64_t Revision = 0;
			core::Name World;
			std::vector<uint32_t> Observed;
			std::vector<std::vector<uint32_t>> Ranges;
			// `VisibilityObservations::PlaceOf` of every row, which is a walk through a table that
			// is half full. While the rows stay, a camera that moves only reads these.
			std::vector<int16_t> Places;

			// Where an outcome of this row is written down, or -1.
			int32_t PlaceOf(uint32_t row) const {
				return row < Places.size() ? Places[row] : -1;
			}
		} ObservedRows;

		std::vector<uint32_t> SceneOrder;
		// The target whose `SceneSlot::InstanceSourceOrder` it is the same as, when that is known.
		size_t SceneOrderTarget = std::numeric_limits<size_t>::max();
		// What is known of the rows of `SceneInstances`, or null.
		const scene::RowFacts *SceneLooks = nullptr;
		// The scene slot that first had each look, for `SlotRunOf`.
		std::unordered_map<uint32_t, uint32_t> FirstOfLook;

		// Inverse of `SceneOrder`, from an own-world source row to its packed
		// scene slot. The camera range contains a subset of those exact rows, so
		// it can reuse their resident slots instead of resolving and packing each
		// visible instance a second time.
		std::vector<uint32_t> SceneSlotOfSource;
		// Per copy range `PreparedView::SceneRowFlags`, folded after the parallel copy.
		std::vector<uint8_t> SceneRangeFlags;
		// What `InspectSceneRows` said of a list that its caller promised, and for how many
		// joint frames.
		struct RowInspection {
			const scene::DrawInstance *Rows = nullptr;
			size_t Count = 0;
			size_t Joints = 0;
			uint64_t Revision = 0;
			uint8_t Flags = 0;
		} InspectedRows;
		// The target whose own-world metadata still occupies the shared slot
		// arrays. A repeated single-target view can retain that dense prefix.
		size_t PackedMetadataTarget = std::numeric_limits<size_t>::max();
		// The camera order whose rows still occupy the tail of those arrays, and whether
		// it does. `CameraSlots` is the scene slot each of them came from.
		bool PackedCameraReady = false;
		std::vector<uint32_t> PackedCameraOrder;
		std::vector<uint32_t> CameraSlots;
		// Per scene slot, whether it looks like the slot before it. See `SlotsShareRun`.
		enum class SlotJoin : uint8_t { Unknown, Joins, Breaks };
		std::vector<SlotJoin> SlotJoins;
		// Per scene slot, the number of joins that break before it, for the first
		// `SlotRunsKnown` slots. Two slots with one number look alike.
		std::vector<uint32_t> SlotRuns;
		size_t SlotRunsKnown = 0;
		// Per scene slot, a number that is another one whenever its row is written again, for
		// who keeps something it made of the row. Never zero.
		std::vector<uint32_t> SlotStamps;
		uint32_t LastSlotStamp = 0;
		// The newest of them in each stretch of this many slots, so that who keeps something of
		// a stretch asks one number and not two thousand.
		static constexpr size_t SLOT_STRETCH = 2048;
		std::vector<uint32_t> StretchStamps;
		// Gives every scene slot a new stamp.
		void StampSlots(size_t sceneSlots) {
			SlotStamps.assign(sceneSlots, ++LastSlotStamp);
			StretchStamps.assign((sceneSlots + SLOT_STRETCH - 1) / SLOT_STRETCH, LastSlotStamp);
		}
		// Has room for a scene of another length, with all that is kept of the slots that stay.
		void ResizeSlots(size_t sceneSlots) {
			SlotJoins.resize(sceneSlots, SlotJoin::Unknown);
			SlotRunsKnown = std::min(SlotRunsKnown, sceneSlots);
			const uint32_t stamp = ++LastSlotStamp;
			SlotStamps.resize(sceneSlots, stamp);
			StretchStamps.resize((sceneSlots + SLOT_STRETCH - 1) / SLOT_STRETCH, stamp);
			if (!StretchStamps.empty()) StretchStamps.back() = stamp;
		}
		// The scene slots that hold another row than in this target's last view.
		std::vector<uint32_t> MovedSlots;
		// The resident slots that no row of this target names since its last view.
		std::vector<uint32_t> SlotsLeft;
		std::vector<uint32_t> BlendedOrder;
		TargetPipeline ImagePipeline;
		TargetPipeline OverlayPipeline;

		// Every mesh and texture available to the renderer.
		MeshTable Meshes;
		TextureTable Textures;
		bool RetainSourceTextures = false;
		size_t TextureBudgetBytes = TextureTable::MAXIMUM_BYTES;
		// Named resources can change without changing any submitted draw row.
		// Active view scope for native environment, particle and ribbon texture bindings.
		core::Name ActiveContentOwner;
		core::Name ActiveImageGraphWorld;
		core::Name ActiveLocalImageGraphWorld;
		static core::Name MeshContentOwner(core::Name name, core::Name owner);
		// The mesh namespace for `name` drawn by a view scoped to `owner`, from
		// `world`. Studio views keep assets shared but upload each world's
		// `editable-mesh://` names under the world, because the name is an entity
		// id two worlds can share; one uploaded under the world is found there.
		core::Name ViewMeshOwner(core::Name name, core::Name owner, core::Name world) const {
			const core::Name scoped = MeshContentOwner(name, owner);
			if (scoped.IsValid() || !world.IsValid() || !name.Text().starts_with("editable-mesh://"))
				return scoped;
			return Meshes.Has(name, world) ? world : scoped;
		}
		static core::Name TextureContentOwner(core::Name name, core::Name owner, core::Name world = {});
		// See `Renderer::SetShaderOwnersFollowWorlds`.
		bool ShaderOwnersFollowWorlds = false;
		// The shader namespace for a row of `view` from `sourceWorld`.
		core::Name ShaderOwnerOf(const View &view, core::Name sourceWorld) const {
			if (!ShaderOwnersFollowWorlds) return view.ContentOwnerOf(sourceWorld);
			return sourceWorld.IsValid() ? sourceWorld : view.WorldName;
		}
		core::Name TextureContentOwnerWithFallback(
			core::Name name, core::Name owner, core::Name world, core::Name authoredWorld
		) const {
			const core::Name local = TextureContentOwner(name, owner, world);
			if (!authoredWorld.IsValid() || authoredWorld == world || Textures.Peek(name, local) != nullptr)
				return local;
			return TextureContentOwner(name, owner, authoredWorld);
		}
		core::Name ParticleTextureOwner(
			core::Name name, core::Name contentOwner, core::Name sourceWorld, core::Name authoredWorld
		) const;

		uint64_t ResourceEpoch = 0;
		// How many of those were new pictures in textures that a `RenderCamera` already had.
		// And by the marks of the pictures, see `CameraPictureMark`.
		//@{
		uint64_t CameraPictureEpoch = 0;
		std::array<uint64_t, 64> CameraPictureEpochs{};
		//@}
		// The authored surfaces and passes that draw the same at any time, by `ShaderVariantKey`.
		std::unordered_set<uint64_t> StillShaders;

		// How long animation has been running, as the caller measures it.
		//
		// **Given rather than read.** `render` holds no clock, which is the
		// standing rule `assets::Grant` and `cdn::Service::Pump` keep for the
		// same reason: a module with a notion of "now" of its own has one to
		// drift, and a recorded run could not replay.
		double AnimationSeconds = 0.0;

		// The wind of the view being drawn, in metres a second along the ground. The plants
		// and every authored `Vertex` bend to it.
		core::Vector3 Wind;

		// How many levels of mirror-in-mirror to capture, or zero for the
		// renderer's own depth. See `Renderer::SetSurfaceBounces`.
		uint32_t SurfaceBounces = 0;

		// How many mirrors a view captures from its own eye.
		//
		// **Held rather than taken per frame, for `SurfaceBounces`' reason**: it
		// is a property of the world being drawn rather than of this frame, and
		// a host writes it from `scene::SurfaceLimitOf` before each world's
		// render. See `Renderer::SetSurfaceLimit` for which mirrors keep it.
		uint32_t SurfaceLimit = static_cast<uint32_t>(scene::DEFAULT_SURFACE_LIMIT);

		// The world's directional light, as the shader wants it.
		//
		// **Held rather than taken per frame, for `SetSurfaceBounces`' reason**:
		// it is a property of what is being drawn rather than of this frame, and
		// threading it through `Render` would put it in a signature every host
		// calls to say the same thing on every frame. `client::Client::Frame`
		// writes it from `scene::LightingOf` before each world's render.
		glm::vec3 Sun{SUN_DIRECTION};
		glm::vec4 Ambient{SUN_AMBIENT};
		glm::vec4 OutdoorAmbient{0.0f, 0.0f, 0.0f, 1.0f};
		glm::vec4 Direct{1.0f, 1.0f, 1.0f, 1.0f};
		glm::vec4 FogColour{0.05f, 0.06f, 0.09f, 1.0f};
		float FogStart = 100000.0f;
		float FogEnd = 100001.0f;
		float HazeDistance = 0.0f;
		float BloomThreshold = 1.0f;
		float BloomIntensity = 0.0f;
		float BloomRadius = 6.0f;
		float DepthOfFieldIntensity = 0.0f;
		float DepthOfFieldFocusDistance = 24.0f;
		float DepthOfFieldFocusRange = 8.0f;
		float DepthOfFieldRadius = 6.0f;
		float GodRayIntensity = 0.0f;
		float GodRayThreshold = 1.0f;
		float GodRayRadius = 48.0f;
		scene::StarsEffect Stars{.Enabled = false};
		scene::AuroraEffect Aurora{.Enabled = false};
		scene::Environment EnvironmentState;
		std::array<scene::VolumeState, scene::MAX_SCENE_VOLUMES> Volumes{};
		size_t VolumeCount = 0;
		SDL_GPUBuffer *CloudDensityBuffer = nullptr;
		SDL_GPUTransferBuffer *CloudDensityTransfer = nullptr;
		uint32_t CloudDensityCapacity = 0;
		std::vector<scene::CloudDensityGpuNode> CloudDensityUploadedNodes;
		LampGlowGpu Glow;
		std::array<scene::ShaderLensState, scene::MAX_SCENE_SHADER_LENSES> ShaderLenses{};
		size_t ShaderLensCount = 0;
		std::array<scene::WormholeState, scene::MAX_SCENE_WORMHOLES> Wormholes{};
		size_t WormholeCount = 0;
		// Parked riders and the eye's own throat state, for the wormhole pass.
		std::array<scene::WormholeRiderState, scene::MAX_SCENE_WORMHOLE_RIDERS> WormholeRiders{};
		size_t WormholeRiderCount = 0;
		scene::WormholeEyeState WormholeEye{};
		// This frame's riders at their apparent place, as bounding spheres
		// (`PlaceWormholeRiders`); the lens pass leaves them in front.
		std::array<glm::vec4, 8> WormholeRiderSpheres{};
		size_t WormholeRiderSphereCount = 0;
		// Per-mouth environment cubes and sphere lens tables, owned by
		// `nodes/WormholeNodes.cpp`. Shared rather than unique so the complete
		// type stays in that file; nothing else holds a reference.
		std::shared_ptr<WormholeResources> WormholeCache;
		// Rain exposure maps and `SurfaceWetness` state images, owned by
		// `weather/RainGpu.hpp`; shared for `WormholeCache`'s reason.
		std::shared_ptr<RainResources> Rain;
		RainResources &RainState();
		// The rain of the world being drawn, set by the `rain-exposure` node;
		// `DrawSlots` hands its map and uniforms to every draw.
		RainWorld *ActiveRain = nullptr;
		// The crowns that shade the view being drawn, or null; see `CrownRowsBound`.
		SDL_GPUBuffer *ActiveCrowns = nullptr;
		// Each world's water and the pipelines that draw it, owned by
		// `water/WaterGpu.hpp`.
		std::shared_ptr<WaterResources> Water;
		// The screen-space reflection pyramid, trace and composite, owned by
		// `nodes/ReflectionNodes.cpp`.
		std::shared_ptr<ReflectionResources> Reflections;
		// Bounced light's trace, blur and composite, owned by `nodes/BounceNodes.cpp`.
		std::shared_ptr<BounceResources> Bounces;
		// The highlights' composite, owned by `nodes/HighlightNodes.cpp`.
		std::shared_ptr<HighlightResources> Highlights;
		// The projected decals' pipeline and per-view rows, owned by
		// `nodes/DecalNodes.cpp`.
		std::shared_ptr<DecalResources> Decals;
		// The mesh particles' pipelines, owned by `nodes/ParticleMeshNodes.cpp`.
		std::shared_ptr<ParticleMeshResources> ParticleMeshes;
		// Which rows cover a pixel, for highlights and decals. See
		// `nodes/InstanceMask.hpp`.
		std::shared_ptr<InstanceMask> RowMask;
		// Which casters each map of the sun draws. See `nodes/SunCasters.hpp`.
		std::shared_ptr<SunCasters> SunPicks;
		// Those of the fine map close round the eye. See `Lighting.FineShadowDistance`.
		std::shared_ptr<SunCasters> FineSunPicks;
		// The colour clear things give the sun. See `nodes/SunTint.hpp`.
		std::shared_ptr<SunTint> ClearCasters;
		// The colour they give what the eye sees through them.
		std::shared_ptr<EyeTint> ClearSeen;
		// Its pipelines without and with the depth test, and their packed-mesh
		// twins, which `DrawSlots` swaps a packed mesh onto. Null until the first
		// mask is drawn.
		std::array<TargetPipeline, 2> InstanceMaskPipelines{};
		std::array<TargetPipeline, 2> PackedInstanceMaskPipelines{};
		// What views remember between frames, and the passes that read it, in
		// `upscale/TemporalViews.hpp`; made by the first pipeline that asks.
		std::shared_ptr<TemporalResources> Temporal;
		// The pipelines the `velocity` node draws moved rows with, held here so
		// `DrawSlots` finds the packed one.
		TargetPipeline VelocityPipeline;
		TargetPipeline PackedVelocityPipeline;
		// How far below their own level materials are read in the view being drawn,
		// zero or less; see `TextureTable::Sampler`.
		float MaterialMipBias = 0.0f;
		// The `adornments` node's pipelines and per-view rows, owned by
		// `nodes/AdornmentNodes.cpp`.
		std::shared_ptr<AdornmentResources> Adornments;
		// The world feature layer and occlusion quality from the last
		// `SetLighting`, kept so `CurrentLighting` hands every pass what the
		// world authored rather than defaults.
		scene::RenderFeaturePolicy WorldRenderFeatures;
		bool HalfResolutionAmbientOcclusion = false;
		scene::ScreenSpaceReflectionsQuality ScreenSpaceReflections =
			scene::ScreenSpaceReflectionsQuality::Off;
		// arch-waiver ecs-copy: handed over by `SetLighting` like the rest here. The renderer has no store to
		// ask.
		scene::BouncedLightQuality BouncedLight = scene::BouncedLightQuality::Off;
		std::array<scene::LightProbeState, scene::MAX_SCENE_LIGHT_PROBES> LightProbes{};
		size_t LightProbeCount = 0;
		// arch-waiver ecs-copy: as the light probes.
		std::array<scene::ReflectionProbeState, scene::MAX_SCENE_REFLECTION_PROBES> ReflectionProbes{};
		size_t ReflectionProbeCount = 0;
		// arch-waiver ecs-copy: the clamped snapshot `SetLighting` hands over with the rest of a frame's
		// lighting. The renderer has no store to read it from, and never writes it back.
		scene::SunShadowSettings SunShade;

		// What the player has the world scaled by. Whatever reads a distance of the game asks
		// `QualityScalesOf` for it.
		scene::QualityLevel Quality = scene::QualityLevel::Game;

		// What is in each slot of the instance buffer, filled in the same loop
		// that fills the buffer itself.
		//
		// **Parallel arrays rather than a struct**, because the draw loop
		// compares consecutive entries to find its runs and does it far more
		// often than it reads them.
		//
		// A `SlotTable` keeps the scene's slots and answers for the camera's too.
		SlotTable<const MeshEntry *> SlotMesh{CameraSlots};
		SlotTable<core::Name> SlotTexture{CameraSlots};
		SlotTable<core::Name> SlotContentOwner{CameraSlots};
		// Each slot's shader namespace; see `ShaderOwnerOf`.
		SlotTable<core::Name> SlotShaderOwner{CameraSlots};
		SlotTable<core::Name> SlotImageGraphWorld{CameraSlots};
		SlotTable<core::Name> SlotImageGraphFallbackWorld{CameraSlots};
		SlotTable<core::Name> SlotNormalMap{CameraSlots};
		SlotTable<core::Name> SlotRoughnessMap{CameraSlots};
		SlotTable<core::Name> SlotOcclusionMap{CameraSlots};
		SlotTable<core::Name> SlotHeightMap{CameraSlots};
		SlotTable<core::Name> SlotMetalnessMap{CameraSlots};
		SlotTable<core::Name> SlotEmissiveMap{CameraSlots};
		SlotTable<core::Name> SlotPackedPbrMap{CameraSlots};
		SlotTable<glm::vec4> SlotPackedPbrChannels{CameraSlots};
		SlotTable<float> SlotSpecularFactor{CameraSlots};
		SlotTable<float> SlotTransmissionFactor{CameraSlots};
		SlotTable<float> SlotIndexOfRefraction{CameraSlots};
		SlotTable<float> SlotThickness{CameraSlots};
		SlotTable<core::Name> SlotScatterMap{CameraSlots};
		// `LightingUniforms::Scatter`, without its last lane.
		SlotTable<glm::vec3> SlotScatter{CameraSlots};
		// An authored material's values per slot.
		struct MaterialValues {
			float Values[16] = {};
			uint16_t Mask = 0;
			bool operator==(const MaterialValues &) const = default;
		};
		SlotTable<core::Name> SlotMaterialTexture0{CameraSlots};
		SlotTable<core::Name> SlotMaterialTexture1{CameraSlots};
		SlotTable<MaterialValues> SlotMaterialValues{CameraSlots};
		// What the `Vertex` of a slot's surface reads this frame.
		VertexValues VertexValuesOf(uint32_t slot) const;
		SlotTable<scene::SurfaceResampleMode> SlotResample{CameraSlots};
		// Whether a shadow run needs per-material alpha state.
		SlotTable<uint8_t> SlotShadowDetail{CameraSlots};
		// The box of each scene slot's thing, so that a pass can choose among the slots
		// without reading their rows, which are large and lie scattered.
		struct Box {
			core::CFrame Frame;
			core::Vector3 HalfExtent;
			// From the middle to a corner.
			float Radius = 0.0f;
		};
		std::vector<Box> SlotBox;
		// Whether the slot is a surface's part and draws both faces.
		SlotTable<uint8_t> SlotTwoSided{CameraSlots};
		// Whether the slot stands for a group's points or a field's bodies. Its row is a box
		// around them all, so it never joins a run, not even with a part of the same look.
		SlotTable<uint8_t> SlotCarries{CameraSlots};

		// Which shader each slot asks for, or an invalid name for the engine's.
		//
		// **A name per slot rather than a resolved pipeline**, because the run
		// loop compares consecutive entries far more often than it uses one -
		// the same reason every array here is parallel rather than a struct. The
		// lookup happens once per run, where the pipeline is bound.
		SlotTable<core::Name> SlotShader{CameraSlots};

		// The part each slot draws when it has a `SurfaceWetness` state image,
		// else zero; empty while no part has one. Refreshed every pack while
		// any does (one lookup a slot), and compared by the run loop so two
		// parts never share one image.
		std::vector<uint64_t> SlotWetness;
		// The owner a slot's `SurfaceWetness` is synced under: its content owner,
		// or, in a view whose content is shared (Studio's), the world the row
		// came from, which is the name that host passes to `SyncSurfaceWetness`.
		core::Name WetnessOwnerOf(uint32_t slot) const {
			const core::Name owner = SlotContentOwner[slot];
			return owner.IsValid() ? owner : SlotImageGraphWorld[slot];
		}

		// Each slot's tag mask, for the surface passes that filter by one.
		SlotTable<uint64_t> SlotTags{CameraSlots};

		std::vector<InstanceKey> SlotInstanceKey;
		std::vector<uint8_t> SlotInstanceCurrent;
		std::vector<uint32_t> SlotLod;
		// Whether every `SlotLod` is `NO_LOD_DRAW`, so that packing has none to put back.
		bool SlotLodPlain = true;

		SDL_GPUBuffer *InstanceBuffer = nullptr;
		SDL_GPUTransferBuffer *InstanceTransfer = nullptr;
		uint32_t InstanceCapacity = 0;
		SDL_GPUBuffer *InstancePrefixBuffer = nullptr;
		uint32_t InstancePrefixCapacityBytes = 0;
		bool EnsureInstancePrefixCapacity(uint32_t bytes);
		SDL_GPUBuffer *InstanceIndexBuffer = nullptr;
		SDL_GPUTransferBuffer *InstanceIndexTransfer = nullptr;
		uint32_t InstanceIndexCapacity = 0;
		SDL_GPUBuffer *SkinOffsetBuffer = nullptr;
		SDL_GPUTransferBuffer *SkinOffsetTransfer = nullptr;
		SDL_GPUBuffer *JointBuffer = nullptr;
		SDL_GPUTransferBuffer *JointTransfer = nullptr;
		// Bound in place of any instance storage buffer a view has not set up.
		// A view that packed no instances leaves the four above unset or naming
		// another view's buffers, and it draws no instanced geometry, so this is
		// never read; it exists so a scene pass always binds valid buffers.
		SDL_GPUBuffer *EmptyStorageBuffer = nullptr;
		// Makes `EmptyStorageBuffer` when it is first asked for; null when refused.
		SDL_GPUBuffer *EnsureEmptyStorage();

		// Packed rows are world-owned. Several cameras looking at one world share
		// this pool and upload changed rows once; each target keeps only its own
		// visibility and draw-order index stream.
		struct InstanceWorld {
			uint64_t Id = 0;
			core::Name Name;
			InstanceResidency Instances;
			SDL_GPUBuffer *Buffer = nullptr;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			uint32_t Capacity = 0;
			uint64_t MetricFrame = 0;
		};
		std::vector<InstanceWorld> InstanceWorlds;
		InstanceWorld *ActiveInstanceWorld = nullptr;
		struct PendingInstanceUpload {
			uint64_t Id = 0;
			core::Name Name;
		};
		std::vector<PendingInstanceUpload> PendingInstanceUploads;

		// --- authored mesh LOD -----------------------------------------------
		//
		// One compact set per view. Host code packs each level against its own
		// mesh bounds. The compute node chooses the level by projected pixel area
		// and enables only that level's indexed indirect commands.
		struct LodState {
			SDL_GPUComputePipeline *Select = nullptr;
			SDL_GPUBuffer *Selections = nullptr;
			SDL_GPUBuffer *Clusters = nullptr;
			SDL_GPUBuffer *Instances = nullptr;
			SDL_GPUBuffer *Indices = nullptr;
			SDL_GPUBuffer *SkinOffsets = nullptr;
			SDL_GPUBuffer *Arguments = nullptr;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			uint32_t SelectionCapacity = 0;
			uint32_t ClusterCapacity = 0;
			uint32_t InstanceCapacity = 0;
			uint32_t ArgumentCapacity = 0;
			uint32_t TransferCapacity = 0;
			// CPU mirror of the selected pages for FrameResult's triangle estimate.
			std::vector<uint8_t> SelectedLevels;
			bool Ready = false;
			// Distance floors every view uses where a part has none. Set by
			// `Renderer::SetMeshLodDefaults`; negative leaves the area rule alone.
			std::array<float, 3> DefaultDistances{-1.0f, -1.0f, -1.0f};
			// Whether offscreen LOD clusters are dropped before indirect drawing.
			bool CullOffscreen = true;
		};
		LodState Lod;
		// This view's, and the last one that was built, which it takes when nothing in it has changed.
		LodPlan LodFrame, LodKept;
		std::vector<LodAsk> LodAsks;

		// The levels a slot is drawn from once this view has chosen among them, or
		// null for one drawn from its resident row.
		const LodDraw *LevelsAt(uint32_t slot) const {
			const uint32_t draw = slot < SlotLod.size() ? SlotLod[slot] : NO_LOD_DRAW;
			const bool drawn = Lod.Ready && draw < LodFrame.Draws.size() && LodFrame.Draws[draw].Slot == slot;
			return drawn ? &LodFrame.Draws[draw] : nullptr;
		}

		bool EnsureLodResources(uint32_t selections, uint32_t instances, uint32_t arguments);
		bool DispatchLodSelection(
			SDL_GPUCommandBuffer *command,
			const glm::mat4 &viewProjection,
			const scene::Viewer &viewer,
			uint32_t width,
			uint32_t height
		);
		void ReleaseLod();

		// --- occlusion culling ------------------------------------------------
		//
		// The machinery behind `culling = "occlusion"` on an authored entity
		// filter node: a depth pyramid seeded by the occluders the CPU picked,
		// a compute pass that tests every remaining opaque instance's box
		// against it, and indexed indirect draw arguments so the survivor
		// counts never make the round trip back to the CPU.
		//
		// **The pyramid is separate textures rather than one texture's mips.**
		// A compute pass cannot bind one mip of a texture for writing while
		// sampling another mip of the same texture, and SDL's read-only
		// storage-texture binding cannot name a mip at all. Twelve levels cover
		// a screen rectangle up to 2048 texels wide; a candidate wider than
		// that is declared visible, which is the conservative direction.
		static constexpr uint32_t PYRAMID_LEVEL_LIMIT = 12;

		struct OcclusionState {
			SDL_GPUComputePipeline *Seed = nullptr;
			SDL_GPUComputePipeline *Reduce = nullptr;
			SDL_GPUComputePipeline *Cull = nullptr;
			SDL_GPUComputePipeline *Args = nullptr;

			SDL_GPUTexture *Levels[PYRAMID_LEVEL_LIMIT] = {};
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint32_t LevelCount = 0;

			// The per-frame buffers, all sized in whole entries and grown in
			// powers of two like `InstanceBuffer`. One transfer buffer stages
			// everything the CPU writes, packed back to back.
			SDL_GPUBuffer *Arguments = nullptr;	 // indexed indirect commands, early then late
			SDL_GPUBuffer *Candidates = nullptr; // two vec4 per candidate
			SDL_GPUBuffer *RunTable = nullptr;	 // per slot-run: first late slot
			SDL_GPUBuffer *ArgRuns = nullptr;	 // per late argument: its slot-run
			SDL_GPUBuffer *Counts = nullptr;	 // per slot-run: survivor count
			SDL_GPUBuffer *LateIndices = nullptr;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			uint32_t ArgumentCapacity = 0;
			uint32_t CandidateCapacity = 0;
			uint32_t RunCapacity = 0;
			uint32_t LateCapacity = 0;
			uint32_t TransferCapacity = 0;
		};
		OcclusionState Occlusion;

		// What this frame's cull draws, decided while the instances convert.
		//
		// `RunEarly[r]` instances at the head of slot-run `r` are the occluders
		// the CPU picked; the `RunCandidates[r]` behind them wait on the GPU
		// test. Both phases walk the same runs `DrawSlots` walks, so the
		// argument order is the walk order and nothing stores a mapping.
		struct OcclusionPlan {
			bool Active = false;
			uint32_t RunCount = 0;
			uint32_t ArgCount = 0; // per phase: one per slot-run material range
			uint32_t CandidateCount = 0;
			uint32_t EarlyTotal = 0;
			std::vector<uint32_t> RunEarly;
			std::vector<uint32_t> RunCandidates;
			std::vector<uint32_t> RunFirstSlot;
			std::vector<scene::DrawInstance> EarlyInstances;
			std::vector<scene::DrawInstance> LateInstances;
			// Two vec4 per candidate, already in the layout the cull reads -
			// see occlusion-cull.comp.
			std::vector<glm::vec4> CandidatePairs;

			// Scratch stays with the plan because one recording builds many slot
			// runs. Clearing it between runs keeps its largest observed run ready
			// for the next view without publishing it to a pass.
			std::vector<uint32_t> EarlyRows;
			std::vector<uint32_t> LateRows;

			// A view consumes the payload until submission, then the next view may
			// reuse its storage. Assignment from an empty plan discarded all of
			// these capacities before every view and made the plan regrow them.
			void Reset() {
				Active = false;
				RunCount = 0;
				ArgCount = 0;
				CandidateCount = 0;
				EarlyTotal = 0;
				RunEarly.clear();
				RunCandidates.clear();
				RunFirstSlot.clear();
				EarlyInstances.clear();
				LateInstances.clear();
				CandidatePairs.clear();
				EarlyRows.clear();
				LateRows.clear();
			}
		};
		OcclusionPlan OcclusionFrame;

		// Parsed UDIM sets by slot name id. A set is one interned name, so its
		// parse never changes and is kept for the renderer's life.
		std::unordered_map<uint32_t, std::vector<scene::UdimTile>> TileSets;
		// Content on its way: requested, or an image graph output not published yet.
		bool AwaitingTexture(const core::Name &name, core::Name owner) const {
			return Textures.Expecting(name, owner) ||
				   (name.IsValid() && imagegraph::IsReference(name.Text()));
		}
		// Whether a set's tile draws. An explicit set's tiles always do, with the slot's
		// default until their texture arrives; a prefix set only probes for its tiles.
		bool TileDraws(core::Name set, const core::Name &texture, core::Name owner) const {
			return !set.Text().starts_with("udim://") || Textures.Peek(texture, owner) != nullptr ||
				   AwaitingTexture(texture, owner);
		}
		const std::vector<scene::UdimTile> &TileSetOf(core::Name name) {
			auto [found, inserted] = TileSets.try_emplace(name.Id());
			if (inserted) found->second = scene::ExpandTileSet(name.Text());
			return found->second;
		}

		// Whether two slots may share one instanced draw. Everything a run
		// binds per draw has to agree, so this is the run-break rule - the one
		// `DrawSlots` walks with and the occlusion plan must walk with, or the
		// plan's argument order names the wrong runs.
		//
		// The answer for neighbours of the scene order is kept while their rows stand, and
		// camera slots ask it for the scene slots they came from. Culling takes rows out
		// between them, so the kept answer is a run number and not one per pair. The level of
		// detail and the wetness are compared each time, since they are written to slots whose
		// rows did not change.
		//
		// Parts with levels of detail are drawn one by one. `finest` says that the pass has no levels to
		// choose from, so that they are like all others.
		bool SlotsShareRun(uint32_t slot, uint32_t next, bool finest = false) {
			if ((!finest && SlotLod[next] != SlotLod[slot]) || SlotMesh[next] != SlotMesh[slot] ||
				(next < SlotWetness.size() && SlotWetness[next] != SlotWetness[slot]))
				return false;
			const size_t scene = SlotJoins.size();
			const auto sceneSlot = [&](uint32_t at) -> size_t {
				if (at < scene) return at;
				return at - scene < CameraSlots.size() ? CameraSlots[at - scene] : scene;
			};
			const size_t from = sceneSlot(slot), to = sceneSlot(next);
			if (from >= scene || to >= scene) return SlotsLookAlike(slot, next);
			if (SlotRunOf(from) == SlotRunOf(to)) return true;
			// Two runs that are not neighbours may still look alike under two numbers.
			return from + 1 != to && SlotsLookAlike(slot, next);
		}

		// How many slots from one on share its run by their run numbers alone, at the most
		// `count`. The one behind them may share it too, which `SlotsShareRun` says.
		//
		// @param shadow Whether to look at `SlotShadowDetail` too.
		// @param simple Set to false when one of them has any.
		uint32_t SlotsAlikeFrom(uint32_t slot, uint32_t count, bool shadow, bool &simple) {
			const size_t scene = SlotJoins.size();
			if (!SlotWetness.empty() || !LodFrame.Draws.empty() || slot >= SlotMesh.size()) return 1;
			count = std::min<uint32_t>(count, uint32_t(SlotMesh.size() - slot));
			// A run that starts among the scene's slots is counted to their end at most.
			const uint32_t *const named = slot < scene ? nullptr : CameraSlots.data() + (slot - scene);
			if (named == nullptr) count = std::min<uint32_t>(count, uint32_t(scene - slot));
			const size_t lead = named != nullptr ? named[0] : slot;
			if (lead >= scene) return 1;
			// This runs for every row in sight of every pass. The numbers lie scattered for the
			// camera, so it reads nothing else of a row that joins.
			const uint32_t number = SlotRunOf(lead);
			const uint32_t *const numbers = SlotRuns.data();
			const size_t known = SlotRunsKnown;
			uint32_t run = 1;
			for (; run < count; ++run) {
				const size_t at = named != nullptr ? named[run] : slot + run;
				if (at < known ? numbers[at] != number : at >= scene || SlotRunOf(at) != number) break;
				if (shadow && simple) simple = SlotShadowDetail.Kept()[at] == 0;
			}
			return run;
		}

		// The same among picked slots, where those between them draw nothing and end no run.
		//
		// @param picked From the slot on that starts the run, in their order.
		// @param end    The first slot that is not to be drawn.
		// @return The last one that shares its run by its run number.
		uint32_t LastPickAlike(std::span<const uint32_t> picked, uint32_t end, bool shadow, bool &simple) {
			const uint32_t slot = picked.front();
			end = std::min(end, uint32_t(std::min(SlotJoins.size(), SlotMesh.size())));
			if (!SlotWetness.empty() || !LodFrame.Draws.empty() || slot >= end) return slot;
			const uint32_t number = SlotRunOf(slot);
			uint32_t last = slot;
			for (const uint32_t next : picked.subspan(1)) {
				if (next >= end || SlotRunOf(next) != number) break;
				if (shadow && simple) simple = SlotShadowDetail[next] == 0;
				last = next;
			}
			return last;
		}

		// The run number of a scene slot, which is the first slot of its run, or that of an
		// earlier run found to look the same. Counted on from the last one known.
		uint32_t SlotRunOf(size_t sceneSlot) {
			if (sceneSlot < SlotRunsKnown) return SlotRuns[sceneSlot];
			SlotRuns.resize(SlotJoins.size());
			for (size_t at = SlotRunsKnown; at <= sceneSlot; at++) {
				if (at == 0) {
					SlotRuns[0] = 0;
					continue;
				}
				SlotJoin &join = SlotJoins[at];
				if (join == SlotJoin::Unknown)
					join = SlotsLookAlike(static_cast<uint32_t>(at - 1), static_cast<uint32_t>(at))
							   ? SlotJoin::Joins
							   : SlotJoin::Breaks;
				if (join == SlotJoin::Joins) {
					SlotRuns[at] = SlotRuns[at - 1];
					continue;
				}
				SlotRuns[at] = static_cast<uint32_t>(at);
				const uint32_t row = at < SceneOrder.size() ? SceneOrder[at] : 0;
				if (SceneLooks == nullptr || row >= SceneLooks->Count()) continue;
				// Rows of one look are a hint and no proof, and what was found under other rows
				// or for a slot that is numbered again is not even that.
				const auto [first, added] =
					FirstOfLook.try_emplace(SceneLooks->LookOf(row), static_cast<uint32_t>(at));
				if (added) continue;
				if (first->second < at && SlotsLookAlike(first->second, static_cast<uint32_t>(at)))
					SlotRuns[at] = SlotRuns[first->second];
				else
					first->second = static_cast<uint32_t>(at);
			}
			SlotRunsKnown = sceneSlot + 1;
			return SlotRuns[sceneSlot];
		}

		// Drops what is kept of a scene slot whose row is written again.
		void ForgetSlotJoins(size_t sceneSlot) {
			SlotJoins[sceneSlot] = SlotJoin::Unknown;
			if (sceneSlot + 1 < SlotJoins.size()) SlotJoins[sceneSlot + 1] = SlotJoin::Unknown;
			SlotRunsKnown = std::min(SlotRunsKnown, sceneSlot);
			if (sceneSlot < SlotStamps.size())
				StretchStamps[sceneSlot / SLOT_STRETCH] = SlotStamps[sceneSlot] = ++LastSlotStamp;
		}

		// Finds the scene slots of the things that may touch some place by the boxes the view
		// was culled with, and so without a look at every slot.
		//
		// @param touches See `graph::RowBounds::Gather`.
		// @param slots   Filled in with scene slots in their order, those of things that may be
		//                drawn outside their box always among them.
		// @return `false` when the boxes of this view are not at hand, and nothing is known.
		template <class Touches> bool SlotsTouching(Touches touches, std::vector<uint32_t> &slots) {
			const graph::RowBounds *const kept = RowsKept();
			if (kept == nullptr || SceneSlotOfSource.size() < SceneInstances.size()) return false;
			kept->Gather(touches, slots);
			size_t found = 0;
			for (const uint32_t row : slots) {
				const uint32_t slot = SceneSlotOfSource[row];
				if (slot < SceneOrder.size() && SceneOrder[slot] == row) slots[found++] = slot;
			}
			slots.resize(found);
			AddBodySlots(slots);
			std::sort(slots.begin(), slots.end());
			slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
			return true;
		}
		// The boxes of this view's rows, or null when they were not made in this frame or say
		// too little about where the rows are drawn.
		const graph::RowBounds *RowsKept();
		// Adds the scene slots that stand for bodies on the device.
		void AddBodySlots(std::vector<uint32_t> &slots) const;

		// Whether everything a run binds that is written with a slot's row agrees.
		bool SlotsLookAlike(uint32_t slot, uint32_t next) const {
			return SlotCarries[next] == 0 && SlotCarries[slot] == 0 && SlotMesh[next] == SlotMesh[slot] &&
				   SlotTexture[next] == SlotTexture[slot] &&
				   SlotContentOwner[next] == SlotContentOwner[slot] &&
				   SlotShaderOwner[next] == SlotShaderOwner[slot] &&
				   SlotImageGraphWorld[next] == SlotImageGraphWorld[slot] &&
				   SlotImageGraphFallbackWorld[next] == SlotImageGraphFallbackWorld[slot] &&
				   SlotNormalMap[next] == SlotNormalMap[slot] &&
				   SlotRoughnessMap[next] == SlotRoughnessMap[slot] &&
				   SlotOcclusionMap[next] == SlotOcclusionMap[slot] &&
				   SlotHeightMap[next] == SlotHeightMap[slot] &&
				   SlotMetalnessMap[next] == SlotMetalnessMap[slot] &&
				   SlotEmissiveMap[next] == SlotEmissiveMap[slot] &&
				   SlotPackedPbrMap[next] == SlotPackedPbrMap[slot] &&
				   glm::all(glm::equal(SlotPackedPbrChannels[next], SlotPackedPbrChannels[slot])) &&
				   SlotSpecularFactor[next] == SlotSpecularFactor[slot] &&
				   SlotTransmissionFactor[next] == SlotTransmissionFactor[slot] &&
				   SlotIndexOfRefraction[next] == SlotIndexOfRefraction[slot] &&
				   SlotThickness[next] == SlotThickness[slot] &&
				   SlotScatterMap[next] == SlotScatterMap[slot] && SlotScatter[next] == SlotScatter[slot] &&
				   SlotMaterialTexture0[next] == SlotMaterialTexture0[slot] &&
				   SlotMaterialTexture1[next] == SlotMaterialTexture1[slot] &&
				   SlotMaterialValues[next] == SlotMaterialValues[slot] &&
				   SlotResample[next] == SlotResample[slot] && SlotShader[next] == SlotShader[slot] &&
				   SlotTwoSided[next] == SlotTwoSided[slot];
		}

		// One phase of the occlusion-culled pass for `DrawSlots`: where its
		// indirect arguments start and how many instances each slot-run may
		// draw, which is what lets a run with nothing to draw skip its binds.
		struct IndirectPhase {
			SDL_GPUBuffer *Arguments = nullptr;
			uint32_t FirstArgument = 0;
			const std::vector<uint32_t> *RunDraws = nullptr;
		};

		bool EnsureOcclusionResources(
			uint32_t argCount, uint32_t candidateCount, uint32_t runCount, uint32_t lateCount
		);
		bool EnsurePyramid(uint32_t width, uint32_t height);
		void BuildPyramid(SDL_GPUCommandBuffer *command, SDL_GPUTexture *depth);
		void DispatchOcclusionCull(SDL_GPUCommandBuffer *command, const glm::mat4 &viewProjection);
		void ReleaseOcclusion();

		// --- particles --------------------------------------------------------
		//
		// **Two pipelines and one buffer.** The two differ only in their blend
		// state - one mixes into the target and one adds to it - and blend state
		// is baked into a pipeline on every modern API, which is the same reason
		// `TransparentPipeline` is a second object rather than a uniform on the
		// first.
		//
		// **Additive is not a cosmetic variant.** Adding is commutative, so an
		// additive emitter's particles need no back-to-front sort at all; at half a
		// million particles that is the difference between sorting and not.
		TargetPipeline ParticlePipeline;
		TargetPipeline HdrParticlePipeline;
		TargetPipeline AdditiveParticlePipeline;
		TargetPipeline HdrAdditiveParticlePipeline;

		// Shared programs for every world's particle pool. The state and output
		// buffers are world-owned below; the shaders carry no world state.
		SDL_GPUComputePipeline *ParticleStep = nullptr;
		SDL_GPUComputePipeline *ParticleEmit = nullptr;
		SDL_GPUComputePipeline *ParticleScatter = nullptr;
		// Moves a resident pool with its world's origin.
		SDL_GPUComputePipeline *ParticleMove = nullptr;

		// Authored initial conditions seed device-local state. Only a bounded draw
		// cohort crosses the raster pipeline; the full requested population stays
		// resident and is stepped on the device.
		SDL_GPUComputePipeline *GpuParticleFieldStep = nullptr;
		TargetPipeline GpuParticleFieldPipeline;
		TargetPipeline HdrGpuParticleFieldPipeline;
		struct GpuParticleFieldWorld {
			uint64_t Id = 0;
			core::Name Name;
			ecs::Entity Source = ecs::NULL_ENTITY;
			bool Weather = false;
			size_t ViewSlot = 0;
			SDL_GPUBuffer *States = nullptr;
			uint32_t Capacity = 0;
			uint32_t ActiveCount = 0;
			uint32_t RequestedCount = 0;
			uint32_t Seed = 0;
			uint8_t Layers = 0;
			SDL_GPUBuffer *Samples = nullptr;
			SDL_GPUTransferBuffer *SampleTransfer = nullptr;
			uint32_t SampleCapacity = 0;
			// What falls round a weather population, and the plan it was filled from; zero for none.
			SDL_GPUBuffer *Precipitation = nullptr;
			uint64_t PrecipitationSignature = 0;
			LocalPrecipitation Fall;
			bool SamplesDirty = true;
			bool SampleUploadPending = false;
			core::CFrame Frame;
			scene::VectorFieldSample ForceField;

			scene::GpuParticleField Field;
			scene::WorldLighting Lighting;
			// The source's `scene::ContentEffect` grade, refreshed every prepare.
			scene::SurfaceEffect Effect = scene::SurfaceEffect::None;
			// The source's `Content` hook shader, refreshed with the grade.
			core::Name Shader;
			bool ResetPending = true;
			bool SubmissionPending = false;
			uint64_t PreparedFrame = std::numeric_limits<uint64_t>::max();
			ecs::Entity DefinitionSource = ecs::NULL_ENTITY;
			uint64_t DefinitionRevision = 0;
			bool DefinitionValid = false;
			// The origin the resident particles are relative to. A command that
			// is not submitted starts the population over.
			world::WorldOrigin Origin;
		};
		std::vector<GpuParticleFieldWorld> GpuParticleFieldWorlds;
		GpuParticleFieldWorld *ActiveGpuParticleFieldWorld = nullptr;
		std::vector<size_t> ActiveGpuParticleFieldIndices;

		GpuParticleFieldWorld &GpuParticleFieldWorldFor(
			uint64_t id, core::Name name, ecs::Entity source, bool weather, size_t viewSlot
		) {
			for (GpuParticleFieldWorld &world : GpuParticleFieldWorlds) {
				if (world.Id == id && world.Name == name && world.Source == source &&
					world.Weather == weather && world.ViewSlot == viewSlot)
					return world;
			}
			GpuParticleFieldWorld world;
			world.Id = id;
			world.Name = name;
			world.Source = source;
			world.Weather = weather;
			world.ViewSlot = viewSlot;
			GpuParticleFieldWorlds.push_back(std::move(world));
			return GpuParticleFieldWorlds.back();
		}
		bool ReserveGpuParticleField(uint32_t count);
		struct GpuParticleFieldPreparation {
			uint32_t Dispatches = 0;
			uint32_t Count = 0;
		};
		// `lighting` is what this view is drawn in, which `View::Lighting` holds only for a view that
		// overrides it: the client gives its own to `SetLighting`.
		GpuParticleFieldPreparation PrepareGpuParticleFields(
			const View &view,
			const scene::WorldLighting &lighting,
			SDL_GPUCommandBuffer *command,
			uint32_t timingSlot
		);
		// Describes what falls round a weather population, and refreshes the map of it. False while
		// the weather's field is not on the device.
		//@{
		bool PreparePrecipitationMap(
			const View &view,
			const scene::Environment &environment,
			const GpuParticleFieldView &source,
			SDL_GPUCommandBuffer *command,
			GpuParticleFieldWorld &state,
			LocalPrecipitationUniforms &uniforms,
			GpuParticleFieldPreparation &prepared
		);
		bool PrepareLocalPrecipitation(
			const View &view,
			const scene::Environment &environment,
			const GpuParticleFieldView &source,
			SDL_GPUCommandBuffer *command,
			GpuParticleFieldWorld &state,
			LocalPrecipitationUniforms &uniforms,
			GpuParticleFieldPreparation &prepared
		);
		//@}
		GpuParticleFieldPreparation PrepareGpuParticleField(
			const View &view,
			const scene::WorldLighting &lighting,
			const GpuParticleFieldView &source,
			bool weather,
			SDL_GPUCommandBuffer *command,
			uint32_t timingSlot
		);
		uint32_t DrawOneGpuParticleField(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::CFrame &eye,
			const scene::Viewer &viewer,
			uint64_t &triangles,
			uint32_t &particlesDrawn,
			const LightUniforms &lights,
			WorldColourTarget target,
			float captureCorner
		);
		uint32_t DrawGpuParticleField(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::CFrame &eye,
			const scene::Viewer &viewer,
			uint64_t &triangles,
			uint32_t &particlesDrawn,
			const LightUniforms &lights,
			WorldColourTarget target,
			float captureCorner,
			bool underWater
		);
		void ReleaseGpuParticleField();
		// The splashes rain left where it landed, over the weather's falling
		// drops; see `rain-splash.vert`.
		uint32_t DrawRainSplashes(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::CFrame &eye
		);

		// One run of particles that share every uniform and every binding.
		//
		// **What makes the target count drawable at all.** One draw call per
		// emitter is a hundred thousand of them at the roadmap's scale; grouping
		// by state takes a grid of identical emitters to a single call.
		struct ParticleGroup : ParticlePlace {
			// Which batch's state this group draws with. Every batch folded into
			// it compares equal under `SameParticleState`, so any of them would
			// do and the first is the one kept.
			uint32_t Batch = 0;

			// Where this group's particles start in the shared buffer.
			uint32_t First = 0;

			// How many there are.
			uint32_t Count = 0;

			// Whether the place, a coarse conservative one shared by every emitter in this
			// material run, was told. Invalid authored motion leaves `Cullable` false and draws it.
			bool HasBounds = false;

			// The areas and the densities of the clouds, summed over its particles. See
			// `CoverView::MostOf`.
			//@{
			float Area = 0.0f;
			float Density = 0.0f;
			//@}

			// The emitter-sized spans folded into this material run. They let a
			// camera reject particles behind it even when the aggregate box surrounds
			// the eye, while adjacent visible spans still collapse into one draw.
			uint32_t FirstSpan = 0;
			uint32_t SpanCount = 0;

			// Its spans, `ParticleStretch::SPANS` at a time.
			//@{
			uint32_t FirstStretch = 0;
			uint32_t StretchCount = 0;
			//@}
		};

		struct ParticleCullSpan : ParticlePlace {
			uint32_t Batch = 0;
			uint32_t First = 0;
			uint32_t Count = 0;
			// Those of its cloud, times its particles.
			//@{
			float Area = 0.0f;
			float Density = 0.0f;
			//@}
			// Where its cloud is, if it has one.
			core::AABB Cloud;
			uint32_t Stretch = 0;
		};

		// Spans of one group that lie one after another, folded. A picture asks these first, and
		// only the spans of one at its edge for themselves.
		struct ParticleStretch : ParticlePlace {
			static constexpr uint32_t SPANS = 16;
			uint32_t FirstSpan = 0;
			uint32_t SpanCount = 0;
			// How many particles there are.
			uint32_t Count = 0;
			// For `CoverView::MostOf`.
			//@{
			float Area = 0.0f;
			float Density = 0.0f;
			core::AABB Clouds;
			//@}
			// Whether one of its spans was settled anew.
			bool Touched = false;
		};

		struct ParticleDrawRun {
			uint32_t First = 0;
			uint32_t Count = 0;
			// The share of them that is thinned out.
			float Gone = 0.0f;
		};

		struct ParticleDrawGroup {
			uint32_t FirstRun = 0;
			uint32_t RunCount = 0;
			uint32_t Culled = 0;
		};

		// --- ribbons ----------------------------------------------------------
		//
		// **The same two-pipeline shape the particles have**, and for the same
		// reason: blend state is baked into a pipeline, and an additive ribbon is
		// order-independent where a blended one is not.
		//
		// The primitive differs. A particle is a quad expanded from its vertex
		// index; a ribbon is a real vertex stream, because its geometry is a
		// function of where its endpoints are and that is resolved on the CPU
		// where a test can reach it - `ribbon.vert` carries the argument.
		TargetPipeline RibbonPipeline;
		TargetPipeline HdrRibbonPipeline;
		TargetPipeline AdditiveRibbonPipeline;
		TargetPipeline HdrAdditiveRibbonPipeline;

		SDL_GPUBuffer *RibbonBuffer = nullptr;
		SDL_GPUTransferBuffer *RibbonTransfer = nullptr;
		uint32_t RibbonCapacity = 0;
		// Strings the strips of images on faces together. Null where it could not be made.
		SDL_GPUBuffer *RibbonIndices = nullptr;
		bool RibbonIndicesSent = false;
		RibbonUploads RibbonsHeld;
		// By the world whose streams they are of.
		std::unordered_map<uint32_t, FacePictures> PicturedFaces;

		// Grows the ribbon buffer, on `ReserveParticles`'s terms.
		bool ReserveRibbons(uint32_t count);

		// Packs what the device lacks of a ribbon stream.
		//
		// @param vertices The stream.
		// @param faces    Which of it is face images, or null when nobody knows.
		// @return How many vertices the stream has, or zero when it cannot be drawn.
		uint32_t PrepareRibbons(
			std::span<const effects::RibbonVertex> vertices, const effects::FaceImageStretch *faces = nullptr
		);

		// Uploads what `PrepareRibbons` packed, outside every render pass.
		//
		// @return How many bytes crossed.
		uint64_t UploadRibbons(SDL_GPUCopyPass *copy, std::string_view label);
		// Makes and sends `RibbonIndices`, unless they are on their way.
		uint64_t MakeRibbonIndices(SDL_GPUCopyPass *copy);

		// Draws the runs `effects::BuildRibbons` produced.
		//
		// **One draw call for each beam and trail.** A scene has tens of them, and two strips
		// cannot be one primitive as they are. Images on faces come by the hundred thousand,
		// so neighbours that look alike are one draw, strung together by `RibbonIndices`.
		//
		// @param faces Which runs are face images, so that whole chunks of them
		//        out of sight are left out, or null when nobody knows.
		// @param triangles Added to, rather than set - `DrawSlots` takes the
		//        frame's running total the same way.
		// @param firstVertex Where the runs' vertices start in `RibbonBuffer`,
		//        for captures that share one upload of several faced copies.
		// @param captureCorner A capture atlas cell's corner, as `DrawParticles`
		//        takes it.
		// @param shownHeight How many pixels high the picture is shown, to leave out face
		//        images too small to see in it. Zero draws every one.
		// @return How many draw calls were issued.
		uint32_t DrawRibbons(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::CFrame &eye,
			const scene::Viewer &viewer,
			std::span<const effects::RibbonRun> runs,
			const effects::FaceImageStretch *faces,
			uint64_t &triangles,
			WorldColourTarget target = WorldColourTarget::Display,
			TransparentLayerPhase layer = TransparentLayerPhase::None,
			uint32_t firstVertex = 0,
			float captureCorner = 0.0f,
			uint32_t shownHeight = 0
		);

		// --- the device-resident pool -----------------------------------------
		//
		// **The particles live here and are simulated here.** Until v0.17 the
		// host stepped the pool into its own array and this class copied the
		// result across every frame: at half a million particles that is sixteen
		// megabytes, and `particles.pack` was the single largest thing a
		// particle frame did - larger than the simulation and two orders of
		// magnitude larger than recording the draw.
		//
		// Steady frames cross only parameter or curve records that changed. The
		// flat work list crosses when emitter layout changes.
		// `particle-step.comp` does the rest and writes its output straight into
		// its world's buffer at the offsets `PrepareParticles` worked out, so the
		// draw grouping is exactly what it was and there is no gather pass.
		struct ParticlePool {
			// One state per slot, `STATE_WORDS` wide, read and written by the
			// integration pass and written by emission. Never read by the host.
			SDL_GPUBuffer *States = nullptr;
			SDL_GPUTransferBuffer *StateStaging = nullptr;
			uint32_t Slots = 0;

			// The resident work list: one block and state-row pair per particle slot,
			// in sorted draw order. It crosses only when the layout changes, then lets
			// the device run full 64-wide groups across emitter boundaries.
			//@{
			SDL_GPUBuffer *Work = nullptr;
			SDL_GPUTransferBuffer *WorkStaging = nullptr;
			uint32_t WorkCapacity = 0;
			//@}

			// Emission runs once per admitted emitter, while integration visits
			// every slot. Both lists derive from the same prepared layout.
			SDL_GPUBuffer *EmitWork = nullptr;
			SDL_GPUTransferBuffer *EmitWorkStaging = nullptr;
			uint32_t EmitWorkCapacity = 0;

			// Bursts that start somewhere else than their emitter, made for the first.
			SDL_GPUBuffer *Births = nullptr;
			SDL_GPUTransferBuffer *BirthStaging = nullptr;
			uint32_t BirthCapacity = 0;

			// The two tables the step reads by block index, and the one staging
			// staging records that feed them.
			//
			// **Persistent, and written only where they disagree with the host.**
			// See `PARTICLE_WORK_WORDS` for why: staging every block every frame
			// is more traffic than the pool itself used to cost.
			//@{
			SDL_GPUBuffer *Params = nullptr;
			SDL_GPUBuffer *Curves = nullptr;
			SDL_GPUBuffer *EmitterRuntime = nullptr;
			SDL_GPUTransferBuffer *EmitterRuntimeStaging = nullptr;
			uint32_t TableRows = 0;

			// The records that update them, staged and scattered.
			//
			// **One pair each, and they cannot share.** A scatter record is its
			// destination row followed by the payload, so its stride *is* the
			// payload width - fifty-one words for a parameter record and
			// sixty-five for a curve one. The first version put both in one
			// buffer from its two ends and told the shader one width, so every
			// parameter update but the first landed at the wrong offset and the
			// table filled with garbage capacities. It drew, which is why it took
			// a side-by-side capture rather than a crash to find.
			//@{
			SDL_GPUBuffer *ParamUpdateBuffer = nullptr;
			SDL_GPUTransferBuffer *ParamStaging = nullptr;
			uint32_t ParamStagingRows = 0;

			SDL_GPUBuffer *CurveUpdateBuffer = nullptr;
			SDL_GPUTransferBuffer *CurveStaging = nullptr;
			uint32_t CurveStagingRows = 0;
			//@}
			//@}

			// What the device was last told about each block, indexed by block.
			//
			// **Compared against `EmitterBlock::Revision` rather than against the
			// record itself**, because comparing the record means reading both
			// copies of ninety-six bytes for every emitter every frame - which at
			// a hundred thousand of them is most of the traffic the counter exists
			// to avoid. `EmitterBlock` revisions begin at zero, so the sentinel
			// must be outside that initial value or a new block would never reach
			// its device table.
			//@{
			static constexpr uint32_t UNUPLOADED_REVISION = std::numeric_limits<uint32_t>::max();
			std::vector<uint32_t> ParamRevision;
			std::vector<uint32_t> CurveRevision;
			//@}

			// The first row, the rows and the tenancy it was last told a block has. One that
			// has to wait for its update is drawn as it was as long as these still hold.
			std::vector<std::array<uint32_t, 3>> SentRows;
			// Where in the draw order the updates of the next frame begin, so that all
			// blocks get their turn when more change in every frame than one can send.
			uint32_t UpdateFrom = 0;
			// Whether any emitter lays its particles along those of another.
			bool Trails = false;

			// One bounded table of distinct variable timelines for this world.
			// Offset zero is the fixed-rate sentinel.
			SDL_GPUBuffer *Timeline = nullptr;
			std::unordered_map<uint64_t, uint32_t> TimelineOffsets;
			uint64_t TimelineRevision = 0;
			uint64_t TimelineResidentRevision = 0;
			bool TimelineIncomplete = false;
			core::Name TimelineOwner;

			// What changed for the dispatch being recorded.
			//@{
			uint32_t WorkItems = 0;
			uint32_t WorkUpdates = 0;
			uint32_t EmitWorkItems = 0;
			uint32_t EmitWorkUpdates = 0;
			uint32_t BirthRows = 0;
			uint32_t ParamUpdates = 0;
			uint32_t CurveUpdates = 0;
			float Delta = 0.0f;
			double SimulatedSeconds = 0.0;
			std::vector<ParticleCullRecord> CullRecords;
			//@}
		};

		// Particle simulation is world-owned for the same reason instance rows
		// are. Block indices start at zero inside each world, and every world's
		// generated vertex stream must survive until a batched command buffer has
		// drawn it.
		struct ParticleWorld {
			uint64_t Id = 0;
			core::Name Name;
			ParticlePool Pool;

			// One prepared scene shared by every camera for this logical world in
			// the current renderer frame. The first view stages and advances it;
			// later views reuse both its material groups and device output.
			uint64_t PreparedFrame = 0;
			uint64_t PreparedRevision = 0;
			uint64_t PreparedLayoutRevision = 0;
			uint64_t PreparedResidentRevision = 0;
			bool PreparedRevisionValid = false;
			bool ResidentRefreshPending = false;
			uint32_t PreparedCount = 0;
			std::vector<ParticleBatch> PreparedBatches;
			std::vector<ParticleGroup> PreparedGroups;
			std::vector<ParticleCullSpan> PreparedSpans;
			std::vector<ParticleStretch> PreparedStretches;
			std::vector<uint32_t> PreparedOrder;
			std::vector<ParticleWorkBlock> PreparedWorkBlocks;
			// The span of each batch, or `NO_SPAN` for one that is not drawn.
			static constexpr uint32_t NO_SPAN = std::numeric_limits<uint32_t>::max();
			std::vector<uint32_t> PreparedSpanOf;
			// The list the rows were read from and the last `ParticleBatch::Changed` in it. From
			// the same list only the rows with a greater one are read again.
			//@{
			const ParticleBatch *PreparedSource = nullptr;
			uint64_t PreparedChange = 0;
			//@}
			bool VariableTimeline = false;

			// Emitter bounds and their folded runs are host facts. Keep the last
			// camera's plan until one of those facts changes or an old-bound
			// lifetime expires.
			ParticleDrawPlanStamp DrawPlanStamp;
			std::vector<ParticleDrawGroup> DrawGroups;
			ParticleDrawOrder DrawOrder;
			std::vector<ParticleDrawRun> DrawRuns;
			// The screens each run covers while a picture may have too many of them, and
			// scratch. `Thinned` is what the plan leaves out.
			//@{
			std::vector<float> DrawScreens;
			std::vector<float> DrawScratch;
			uint32_t Thinned = 0;
			bool ToldOfThinning = false;
			//@}

			// Time recorded into the command currently owned by the host. A submit
			// failure carries it into the next device step instead of losing time.
			//@{
			float CarriedDelta = 0.0f;
			float PendingDelta = 0.0f;
			bool SubmissionPending = false;
			bool StateInitialisationPending = false;
			//@}

			// The origin the resident particles are relative to, the one they
			// will be when the recorded command is submitted, and the one the
			// host's cull bounds are.
			//@{
			world::WorldOrigin Origin;
			world::WorldOrigin PendingOrigin;
			world::WorldOrigin BoundsOrigin;
			//@}

			// Written by this world's compute step and read as its vertex stream.
			// There is no transfer buffer: these rows never live on the host.
			SDL_GPUBuffer *Buffer = nullptr;
			uint32_t Capacity = 0;
		};
		std::vector<ParticleWorld> ParticleWorlds;
		ParticleWorld *ActiveParticleWorld = nullptr;

		ParticleWorld &ParticleWorldFor(uint64_t id, core::Name name) {
			const auto found =
				std::find_if(ParticleWorlds.begin(), ParticleWorlds.end(), [&](const ParticleWorld &world) {
					return world.Id == id && world.Name == name;
				});
			if (found != ParticleWorlds.end()) {
				return *found;
			}
			ParticleWorlds.push_back(ParticleWorld{});
			ParticleWorlds.back().Id = id;
			ParticleWorlds.back().Name = name;
			return ParticleWorlds.back();
		}

		// Grows the pool's state buffer and the staging buffers to what this frame
		// needs.
		//
		// **The state buffer is never re-created once it is big enough**, and it
		// must not be: it is the simulation. Re-creating it would empty every
		// live particle in the scene, which is a visible pop rather than a slow
		// frame.
		//@{
		bool ReserveParticlePool(uint32_t slots, SDL_GPUCommandBuffer *command);
		bool PrepareParticleTimeline(const View &view, SDL_GPUCommandBuffer *command);
		bool ReserveParticleTables(uint32_t blocks, SDL_GPUCommandBuffer *command);
		bool ReserveParticleStaging(uint32_t workItems, uint32_t emitters, uint32_t births);
		// Writes the bursts that start somewhere else for `particle-emission.comp`.
		//
		// @return How many rows it wrote.
		uint32_t StageParticleBirths(std::span<const effects::ParticleBirths> births);
		//@}

		// Runs changed-state uploads, emission and integration in the frame's
		// command buffer.
		//
		// **Once per world rather than once per view.** The pool is a world's and
		// not a camera's; `PrepareParticles` records it for the first view and
		// later cameras reuse the output. Recording it here removes the separate
		// submission while command order still makes the following draws see it.
		struct ParticleDispatch {
			bool Succeeded = false;
			uint32_t Count = 0;
		};
		ParticleDispatch DispatchParticles(SDL_GPUCommandBuffer *command, uint32_t timingSlot);

		// Records the pass that moves the position in every row of a pool.
		//
		// @param layout Rows, words in a row, and the word a position starts at.
		// @return False when the device refused it, with nothing recorded.
		bool MoveResidentRows(
			SDL_GPUCommandBuffer *command,
			SDL_GPUBuffer *rows,
			const std::array<uint32_t, 3> &layout,
			const core::Vector3 &delta
		);

		// Moves the active world's host cull bounds to `origin`.
		void MoveParticleBounds(const world::WorldOrigin &origin);

		void ReleaseParticlePool();

		// Grows the particle buffer to hold at least `count`, keeping what fits.
		//
		// **Grown and never shrunk**, exactly as the instance buffer is: an
		// explosion is a spike in the particle count and a frame that reallocated
		// on the way back down would pay for the spike twice.
		bool ReserveParticles(uint32_t count);

		// Groups the batches, decides where each block's run lands in the draw
		// stream, and stages the changed records and seams the device will read.
		//
		// **Outside every render pass**, because the copy that follows it is a
		// copy pass and a copy pass cannot be started while a render pass is
		// open. The first version of this did the memcpy inside the draw and
		// never issued the copy at all, so the vertex buffer held whatever the
		// previous frame left - which draws *something*, which is why it took a
		// capture rather than a crash to find.
		//
		struct ParticlePreparation {
			uint32_t Count = 0;
			uint32_t Dispatches = 0;
		};

		// @return How many instance slots and compute dispatches the frame recorded.
		ParticlePreparation
		PrepareParticles(const View &view, SDL_GPUCommandBuffer *command, uint32_t timingSlot);

		// The solid scene and its water behind what is blended over them, for particles with a
		// `DepthFade`. Null where there is no such image, and then none fades.
		struct SceneBehind {
			// Metres along the lens.
			SDL_GPUTexture *LinearDepth;
			// How many texels of it one pixel is wide and high.
			glm::vec2 TexelsPerPixel;
			// The plane that gives a point's depth along the lens.
			glm::vec4 Ahead;
		};

		// Shares out what a plan has too much of. See `presentation/ParticleCover.hpp`.
		static void ThinParticles(ParticleWorld &world);
		// Says once for each world that a picture of it was thinned.
		static void TellOfThinning(ParticleWorld &world);

		// Draws what the step wrote.
		//
		// @param triangles Added to, rather than set - `DrawSlots` takes the
		//        frame's running total the same way.
		// @param captureCorner Where a capture drawn into an atlas cell starts
		//        in its page, packed as `CapturePixel` reads it, so content
		//        grades land where they would in a texture of the capture's
		//        own. Zero for every other target.
		// @param underWater Whether the eye is in water, which no rain reaches.
		// @param pixelRows How many the picture has, so that what is smaller than one still
		//        shows its light, or zero to leave it out.
		// @return How many draw calls were issued.
		uint32_t DrawParticles(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			const core::CFrame &eye,
			const scene::Viewer &viewer,
			uint64_t &triangles,
			uint32_t &particlesDrawn,
			uint32_t &culled,
			const LightUniforms &lights,
			WorldColourTarget target = WorldColourTarget::Display,
			TransparentLayerPhase layer = TransparentLayerPhase::None,
			float captureCorner = 0.0f,
			bool underWater = false,
			const SceneBehind *behind = nullptr,
			uint32_t pixelRows = 0
		);

		// Whether `DrawParticles` or `DrawMeshParticles` may draw one of the prepared particles
		// in any of these pictures. Those of a field on the device have no bounds to ask.
		bool ParticlesInSight(std::span<const graph::Frustum> sights) const;

		// Whether the prepared particles hold any mesh, or any that casts a shadow.
		bool HasMeshParticles(bool casting) const;

		// Draws the emitters whose particles are meshes. The picture look needs its
		// light bound first; see `ViewRecording::DrawPictureMeshParticles`.
		//
		// @param viewer Where the far mesh and the furthest distance are measured from,
		//        which for a shadow is the camera's and not the sun.
		void DrawMeshParticles(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			ParticleMeshLook look,
			const glm::mat4 &viewProjection,
			const scene::Viewer &viewer,
			TargetFormats formats,
			FrameResult &result
		);

		// Chosen once by `ChooseDepthFormat` so pipelines and depth textures,
		// including the graph's `D24S8` resources, use one supported format.
		SDL_GPUTextureFormat DepthFormat = SDL_GPU_TEXTUREFORMAT_D16_UNORM;

		// What scene targets are rounded up to. 1 on WebGPU, which refuses a pass whose depth image is
		// bigger than the image it draws to, as the view-sized ones are here.
		uint32_t TargetBlock = SCENE_TARGET_BLOCK;

		// The window's scene depth.
		NamedTexture WindowDepth;

		// --- the offscreen scene target ---------------------------------------
		//
		// Where the world goes when a caller asks for a texture instead of the
		// window. See `render::SceneTarget` for why an editor needs one.
		// One offscreen target per viewport asking for one.
		//
		// **A vector rather than a single texture, and the editor is why.** Two
		// viewports are two different sizes, so one shared target would be
		// destroyed and recreated twice a frame as each panel asked for its
		// own - a colour and a depth texture per frame, which is exactly the
		// cost `GraphResources.RetiredTextures` exists to avoid paying even once.
		struct SceneSlot {
			std::unique_ptr<SpatialDepthFrames> SpatialDepth;
			static constexpr size_t RETAINED_FRAMES = 3;
			uint64_t ContentSignature = 0;
			// `WaterSet::Revision` of the water this slot shows, zero for none.
			uint64_t WaterRevision = 0;
			// The projection its scene was last drawn with, unjittered.
			std::optional<glm::mat4> Lens;
			static constexpr uint32_t NO_RETAINED_FRAME = UINT32_MAX;
			PassActivity Activity;
			core::Name ForwardPipeline;
			uint64_t ForwardRevision = 0;
			uint64_t ForwardWorld = 0;
			bool ForwardUnavailable = false;
			// Non-owning current-image bindings, bounded by the installed graph.
			std::vector<NamedTexture> ForwardedTextures;
			struct WorkingForwardSet {
				core::Name Pipeline;
				uint64_t Revision = 0;
				uint64_t World = 0;
				uint64_t ContentSignature = 0;
				PassActivity Activity;
				std::vector<NamedTexture> Textures;
				bool Ready = false;
				SDL_GPUCommandBuffer *Command = nullptr;
			} ForwardWorking;

			// Stable mesh and resident identities beside a retained viewport.
			// Particle-only redraws still fill object draw metadata from the ECS rows,
			// but do not resolve meshes or probe identical resident rows again.
			struct InstanceSourceRow {
				InstanceKey Key;
				const MeshEntry *Mesh = nullptr;
				uint32_t ResidentSlot = 0;
			};

			SDL_GPUTexture *Texture = nullptr;

			// What was allocated, which is the panel's size rounded up to a
			// block. See `SCENE_TARGET_BLOCK`.
			uint32_t Width = 0;
			uint32_t Height = 0;

			// The rectangle inside it the world is drawn into, which is the
			// panel's size exactly. What the pass sets its viewport to and what
			// `SceneTextureExtent` reports. See `render::SceneExtent`.
			uint32_t DrawnWidth = 0;
			uint32_t DrawnHeight = 0;

			// The smaller block-rounded size this target has been asked for on
			// consecutive frames while it kept its bigger texture, and for how
			// many. See `SCENE_TARGET_SETTLE_FRAMES`.
			uint32_t SettlingWidth = 0;
			uint32_t SettlingHeight = 0;
			uint32_t SettlingFrames = 0;

			// Per-slot depth matches the block-rounded colour target dimensions.
			NamedTexture Depth;

			// The previous completed graph output. A swapchain image is neither
			// owned by the renderer nor guaranteed to support sampling, so the
			// last-frame graph resource must never alias it.
			SDL_GPUTexture *History = nullptr;
			uint32_t HistoryWidth = 0;
			uint32_t HistoryHeight = 0;
			bool HistoryReady = false;

			// Visibility and order remain target-owned. The packed rows they index
			// are shared by every camera carrying the same world key.
			std::vector<uint32_t> InstanceIndices;
			std::vector<InstanceSourceRow> InstanceSources;
			std::vector<uint32_t> InstanceSourceOrder;
			// Another number whenever the scene range of `InstanceIndices` was written.
			uint64_t SceneIndexStamp = 0;
			bool InstanceSourcesReady = false;
			// `InstanceResidency::Generation` when `InstanceSources` was recorded.
			uint64_t InstanceSourcesGeneration = 0;
			// What `InstanceSources` came from besides the rows: the meshes, the world
			// and who owns its content.
			uint64_t InstanceSourceSignature = 0;
			// Whether two of `InstanceSources` may have one resident slot.
			bool InstanceSourcesShared = false;
			// See `InstanceResidency::TouchAll`.
			uint64_t InstanceCoverage = 0;
			// The rows `InstanceSources` was recorded from, and the boxes of the view's.
			SceneRowWatch Rows;
			RowChangeSight RowChanges;
			// Whether its frame has shadows of the sun, and how those fell the last time. Unset
			// while nothing casts one.
			//@{
			bool SunShadows = false;
			std::optional<RowChangeSight::SunFall> SunFall;
			//@}
			graph::RowBounds Bounds;
			// The list `Bounds` holds the boxes of, and `FrameCounter` when they were made.
			std::span<const scene::DrawInstance> BoundsOf;
			uint64_t BoundsFrame = 0;
			scene::RowFacts Facts;
			scene::RowRanks Ranks;
			ScratchTrim RowTrim;
			// For each resident slot the row whose `InstanceSources` names it, and one more.
			// Zero for none. Made with the first row that is followed after a rebuild.
			std::vector<uint32_t> InstanceOwners;
			bool InstanceOwnersReady = false;
			// What `InstanceSourceOrder` was ordered as. Kept only for a scene without blended
			// surfaces, which are drawn behind the other blended things and sorted with none.
			struct SourcePlan {
				bool Ready = false;
				core::Vector3 Eye;
				scene::ScenePlan Plan;
				// How many rows were moved from run to run since all were put in order, and how
				// many frames ago that began.
				size_t Taken = 0;
				uint32_t Age = 0;
				// The blended rows in source order, and whether another one is among them now.
				std::vector<uint32_t> Blended;
				bool BlendedOld = false;
			} SourceOrdering;
			std::vector<uint32_t> SkinOffsets;
			// Whether every one of `SkinOffsets` says that there is no skin.
			bool SkinOffsetsPlain = true;
			std::vector<uint32_t> JointWords;
			uint64_t SkinOffsetSignature = 0;
			uint64_t JointWordSignature = 0;
			bool SkinOffsetsReady = false;
			bool JointWordsReady = false;
			bool SkinOffsetsDirty = false;
			bool JointWordsDirty = false;
			uint32_t SkinOffsetCapacity = 0;
			uint32_t JointWordCapacity = 0;
			SDL_GPUBuffer *SkinOffsetBuffer = nullptr;
			SDL_GPUTransferBuffer *SkinOffsetTransfer = nullptr;
			SDL_GPUBuffer *JointBuffer = nullptr;
			SDL_GPUTransferBuffer *JointTransfer = nullptr;

			// One acknowledged stream per possible in-flight frame. Partial copies
			// preserve unchanged device bytes, so a buffer cannot be reused until the
			// frame that last read it has retired.
			struct InstanceIndexVersion {
				SDL_GPUBuffer *Buffer = nullptr;
				SDL_GPUTransferBuffer *Transfer = nullptr;
				uint32_t Capacity = 0;
			};
			std::array<InstanceIndexVersion, IndexResidency::VERSIONS> InstanceIndexVersions;
			IndexResidency ResidentIndices;

			// Completed output images are separate from the target being written.
			// The CPU publishes one only after its submission fence signals, so an
			// interface never samples a texture the device is still replacing.
			struct RetainedFrame {
				SDL_GPUTexture *Texture = nullptr;
				uint32_t Width = 0;
				uint32_t Height = 0;
				uint32_t DrawnWidth = 0;
				uint32_t DrawnHeight = 0;
				FrameResult Result;
				uint64_t Sequence = 0;
				uint64_t Generation = 0; // `RenderGeneration` that recorded it.
				bool Pending = false;
			};
			std::array<RetainedFrame, RETAINED_FRAMES> Retained;
			uint32_t PublishedFrame = NO_RETAINED_FRAME;
			uint32_t NextRetainedFrame = 0;

			// The `RetainedFrame::Sequence` that holds what `Texture` holds now, 0
			// while no copy does: nothing drawn yet, every retained frame was busy,
			// or the submission carrying the copy was dropped.
			uint64_t RetainedTargetSequence = 0;
		};

		std::vector<SceneSlot> SceneSlots;
		NamedTexture ForwardedTexture(
			const InstalledPipeline &pipeline,
			core::Name resource,
			size_t slot,
			SDL_GPUCommandBuffer *command = nullptr
		) const {
			if (slot >= SceneSlots.size()) return {};
			const auto &scene = SceneSlots[slot];
			const auto &working = scene.ForwardWorking;
			const bool pending = command != nullptr && working.Command == GpuCommandIdentity(command) &&
								 working.Pipeline == pipeline.Name && working.Revision == pipeline.Revision;
			if (!pending &&
				(scene.ForwardPipeline != pipeline.Name || scene.ForwardRevision != pipeline.Revision))
				return {};
			const auto &textures = pending ? working.Textures : scene.ForwardedTextures;
			for (uint32_t value = 1; value <= pipeline.Graph.ResourceCount(); ++value) {
				const auto *desc = pipeline.Graph.FindResourceDesc(graph::ResourceId{value});
				if (desc && desc->Name == resource && value <= textures.size()) return textures[value - 1];
			}
			return {};
		}

		// One data-factory capture keeps its logical planes together. Shared
		// capture nodes reduce thirteen resource-backed logical planes to at most
		// ten deduplicated per-batch readback nodes. This is separate from the
		// twelve-slot global resident-image capacity below.
		static_assert(
			MAX_DATA_FACTORY_READBACK_NODES <= RESOURCE_IMAGE_CAPACITY,
			"data-factory readbacks must fit the renderer resource-image capacity"
		);
		// Bounded copied-image requests. The default data-factory capture has
		// thirteen logical planes, with shared resources deduplicated to ten
		// per-batch nodes. The global resident-image capacity remains twelve.
		bool ReuseResidentImage(
			ResourceImageSlot &slot,
			uint32_t width,
			uint32_t height,
			bool depth,
			bool normal,
			bool ambient = false,
			bool directional = false
		);
		void ReleaseResidentImageCache();
		DataCaptureSource ActiveDataCaptureSource;
		// A frame-scope capture may read any physical view target after the batch
		// has recorded it. Keep its observation facts beside that target rather
		// than attributing every readback to the batch's final view.
		std::vector<DataCaptureSource> DataCaptureSources;
		bool EnsureResourceImageTransfer(ResourceImageSlot &slot, uint32_t bytes);
		void RecordResourceImages(
			SDL_GPUCommandBuffer *command,
			const RenderObservationContext &observation,
			const DataCaptureSource &captureSource,
			core::Name pipeline,
			core::Name node,
			size_t slot,
			core::Name resource,
			const NamedTexture &source,
			core::Name depthResource,
			const NamedTexture &depth,
			core::Name normalResource,
			const NamedTexture &normal,
			core::Name ambientResponseResource,
			const NamedTexture &ambientResponse,
			core::Name lightingBaselineResource,
			const NamedTexture &lightingBaseline,
			core::Name directionalResponseResource,
			const NamedTexture &directionalResponse
		);
		void CollectResourceImage(uint32_t slot);
		void ReleaseResidentImage(ResourceImageSlot &slot);
		uint64_t NextSceneSequence = 1;

		// The slot the frame in progress is drawing into.
		size_t ActiveSlot = 0;

		SceneSlot &SlotAt(size_t slot) {
			if (SceneSlots.size() <= slot) {
				SceneSlots.resize(slot + 1);
			}
			return SceneSlots[slot];
		}

		InstanceWorld &InstanceWorldFor(uint64_t id, core::Name name) {
			const auto found =
				std::find_if(InstanceWorlds.begin(), InstanceWorlds.end(), [&](const InstanceWorld &world) {
					return world.Id == id && world.Name == name;
				});
			if (found != InstanceWorlds.end()) {
				return *found;
			}
			InstanceWorlds.push_back(InstanceWorld{});
			InstanceWorlds.back().Id = id;
			InstanceWorlds.back().Name = name;
			return InstanceWorlds.back();
		}

		void TrackInstanceUpload(const InstanceWorld &world) {
			const auto found = std::find_if(
				PendingInstanceUploads.begin(),
				PendingInstanceUploads.end(),
				[&](const PendingInstanceUpload &pending) {
					return pending.Id == world.Id && pending.Name == world.Name;
				}
			);
			if (found == PendingInstanceUploads.end()) {
				PendingInstanceUploads.push_back({world.Id, world.Name});
			}
		}

		void CompleteResidentUploads(bool submitted) {
			Meshes.Settle(submitted);
			SettleTerrain(Terrain.get(), submitted);
			SettleTerrain(PaintedWater.get(), submitted);
			if (!submitted) {
				for (const PendingInstanceUpload &pending : PendingInstanceUploads) {
					InstanceWorldFor(pending.Id, pending.Name).Instances.MarkAllDirty();
				}
			}
			PendingInstanceUploads.clear();

			for (ParticleWorld &world : ParticleWorlds) {
				if (!world.SubmissionPending) {
					continue;
				}
				if (submitted) {
					world.CarriedDelta = 0.0f;
					world.Origin = world.PendingOrigin;
				} else {
					world.PendingOrigin = world.Origin;
					world.PreparedRevisionValid = false;
					world.CarriedDelta = world.PendingDelta;
					if (world.StateInitialisationPending) {
						world.Pool.Slots = 0;
					}
					std::fill(
						world.Pool.ParamRevision.begin(),
						world.Pool.ParamRevision.end(),
						ParticlePool::UNUPLOADED_REVISION
					);
					std::fill(
						world.Pool.CurveRevision.begin(),
						world.Pool.CurveRevision.end(),
						ParticlePool::UNUPLOADED_REVISION
					);
				}
				world.PendingDelta = 0.0f;
				world.SubmissionPending = false;
				world.StateInitialisationPending = false;
			}
			for (GpuParticleFieldWorld &world : GpuParticleFieldWorlds) {
				if (!world.SubmissionPending && !world.SampleUploadPending) continue;
				if (!submitted && world.SampleUploadPending) world.SamplesDirty = true;
				world.SampleUploadPending = false;
				// A command buffer that never submitted cannot have initialized the
				// replacement buffer. Re-run the device-only reset next frame.
				if (!submitted) world.ResetPending = true;
				if (!submitted) world.PrecipitationSignature = 0;
				world.SubmissionPending = false;
			}
			if (!submitted) LoseRays();
		}

		// Frees what the previous frame retired. Called once at the top of a
		// frame, which is the only point at which no draw list can still name
		// one of them.
		void DrainRetiredScenes() {
			for (SDL_GPUTexture *texture : GraphResources.RetiredTextures) {
				gpu::ParkTarget(Device, texture);
			}
			GraphResources.RetiredTextures.clear();
			gpu::AgeTargets(Device);
			ReleaseIdleFrameTargets();
		}

		// Frames a frame-wide graph image may go unused before it is released.
		static constexpr uint64_t IDLE_FRAME_TARGET_FRAMES = 120;

		// Releases frame-wide graph images set aside for a view extent that no
		// view has asked for lately. `RetainFrameTargetExtent` keeps extra
		// extents behind the row in use so differently shaped viewports do not
		// reallocate every frame; one left over from a shape that no longer
		// exists, such as the window-sized one an editor draws before its
		// panels open, would otherwise be held until shutdown. The first row of
		// a key is never released here, so an image written once and read on
		// later frames keeps its texture. Called at the top of a frame, when no
		// draw list can name one.
		void ReleaseIdleFrameTargets() {
			auto &targets = GraphResources.Targets;
			for (size_t index = targets.size(); index > 0; index--) {
				GraphTarget &target = targets[index - 1];
				if (target.Scope != graph::NodeScope::Frame || target.Texture == nullptr ||
					target.UsedFrame + IDLE_FRAME_TARGET_FRAMES >= FrameCounter)
					continue;
				const bool setAside = std::any_of(
					targets.begin(), targets.begin() + (index - 1), [&](const GraphTarget &other) {
						return other.Pipeline == target.Pipeline && other.Resource == target.Resource &&
							   other.Scope == target.Scope && other.Owner == target.Owner;
					}
				);
				if (!setAside) continue;
				ForgetEnvironmentTexture(target.Texture);
				gpu::ReleaseTexture(Device, target.Texture);
				targets.erase(targets.begin() + static_cast<ptrdiff_t>(index - 1));
			}
		}

		// --- the frame that has been waited for but not yet recorded ----------
		//
		// Hold the claimed frame between WaitForFrame and Render.
		SDL_GPUCommandBuffer *PendingCommand = nullptr;
		SDL_GPUTexture *PendingSwapchain = nullptr;
		uint32_t PendingWidth = 0;
		uint32_t PendingHeight = 0;

		// Whether `BeginFrame` has claimed this frame and `Render` has not yet
		// consumed it.
		bool FrameClaimed = false;
		bool PendingPresentationPrepared = false;

		// A present mode asked for, waiting for a legal moment to be set.
		//
		// Changing present mode recreates the swapchain; apply only before acquire.
		SDL_GPUPresentMode PendingPresentMode = SDL_GPU_PRESENTMODE_VSYNC;
		// Set by `Renderer::PollForFrame` for one `BeginFrame`: try the
		// swapchain without waiting, and treat a busy one as a missed poll.
		bool PollAcquire = false;
		bool PresentModePending = false;

		// Sets it, if one was asked for. Safe only while no frame is claimed.
		void ApplyPresentMode() {
			if (!PresentModePending) {
				return;
			}
			PresentModePending = false;

			if (Device == nullptr || Window == nullptr) {
				return;
			}

			if (!SDL_SetGPUSwapchainParameters(
					Device, Window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, PendingPresentMode
				)) {
				// **Warned rather than reported back.** The caller was told
				// whether the mode was *supported* when it asked, which is the
				// question a checkbox can act on; a driver failing the set a frame
				// later is not something there is anybody left to tell. The mode
				// is unchanged, which is the safe outcome.
				ENGINE_WARN("SDL_SetGPUSwapchainParameters: {}", SDL_GetError());
			}
		}

		// Why this device can never draw again, or empty. A lost device refuses every later
		// call, and so does one whose textures were left without a layout.
		std::string DeviceLoss;

		// The last reason no image could be acquired, so a repeated one is logged once.
		std::string AcquireRefusal;

		// Keeps SDL's reason when it is one no later frame can get past. Any other refusal,
		// such as a driver out of memory or files, may be gone by the next frame.
		void NoteRefusal(std::string_view reason) {
			if (!DeviceLoss.empty()) return;
			if (reason.find("VK_ERROR_DEVICE_LOST") != std::string_view::npos ||
				reason.find("; recreate ") != std::string_view::npos)
				DeviceLoss = reason;
		}

		// Claims this frame: drains what the last one retired, takes a command
		// buffer, and waits for a swapchain image unless there is no window.
		//
		// **Idempotent within a frame**, so a caller that waits explicitly and a
		// `Render` that would have waited for itself cannot acquire twice. That
		// matters more than it looks: two swapchain acquisitions in one frame is
		// two frames in flight consumed for one presented, which reads as the
		// frame rate halving for no reason a profile can show.
		//
		// @return `false` when there was nothing to acquire - minimised or
		//         mid-resize, which is not an error - or when the device refused
		//         or is lost, which is.
		bool BeginFrame() {
			if (FrameClaimed) {
				return true;
			}
			if (Device == nullptr || !DeviceLoss.empty()) {
				PendingPresentationPrepared = false;
				return false;
			}
			PollSceneFrames();

			// **Before the acquire, which is the only moment it is legal.** See
			// `PendingPresentMode`.
			ApplyPresentMode();

			// **Before anything this frame records or binds.** Whatever a
			// previous frame retired is unreferenced now: its draw lists have
			// been replayed and thrown away, and nothing has yet recorded a bind
			// for this frame. Doing it here rather than in `Render` is what keeps
			// that true once the wait moved ahead of the interface - an editor
			// records its draw lists between the two calls.
			DrainRetiredScenes();
			PendingPresentationPrepared = !Headless() && GpuQueues.PreparePresentationAcquire();

			SDL_GPUCommandBuffer *command = nullptr;
			{
				ENGINE_PROFILE_CAT("acquire command buffer", core::ProfileCategory::Render);
				command = SDL_AcquireGPUCommandBuffer(Device);
			}
			if (command == nullptr) {
				PendingPresentationPrepared = false;
				NoteRefusal(SDL_GetError());
				ENGINE_ERROR("SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
				return false;
			}

			// **Headless waits for nothing and is not a failure.** There is no
			// swapchain to acquire and nothing to present; the frame is finished
			// when the world has been drawn into its target.
			if (Headless()) {
				PendingCommand = command;
				PendingSwapchain = nullptr;
				PendingWidth = 0;
				PendingHeight = 0;
				FrameClaimed = true;
				return true;
			}

			SDL_GPUTexture *swapchain = nullptr;
			uint32_t width = 0;
			uint32_t height = 0;
			bool acquired = false;
			{
				// Where the frame waits, and the reason this one has a span of
				// its own. "WaitAnd" is not decoration: with vertical sync on
				// this blocks until the display is ready, and with it off it
				// blocks until the GPU hands back a swapchain image. Either way
				// the time is real, the CPU is idle for it, and it is not a cost
				// anything above this can do anything about.
				//
				// A frame that looks slow with everything else on the panel
				// adding up to nothing is a frame that is waiting here - which
				// means the GPU is the limit, not the code above it.
				//
				// Idle, not Render. Nothing is being rendered here - the thread
				// is asleep until the display is ready for another image, and
				// counting that as rendering work makes the renderer look like
				// the most expensive thing in a frame it spent waiting.
				ENGINE_PROFILE_CAT("display waiting", core::ProfileCategory::Idle);
				// A poll asks once and never sleeps: no free image is a null
				// texture, handled below like a minimised window.
				acquired = PollAcquire
							   ? SDL_AcquireGPUSwapchainTexture(command, Window, &swapchain, &width, &height)
							   : gpu::RecordWait("swapchain acquire", [&] {
									 return SDL_WaitAndAcquireGPUSwapchainTexture(
										 command, Window, &swapchain, &width, &height
									 );
								 });
			}

			// Asked before the cancel below, which would replace SDL's reason. The next
			// frame asks again, and SDL then builds the window's images anew.
			if (!acquired) {
				const std::string reason = SDL_GetError();
				NoteRefusal(reason);
				if (reason != AcquireRefusal)
					ENGINE_ERROR("no image to draw into, this frame is skipped: {}", reason.c_str());
				AcquireRefusal = reason;
			} else {
				AcquireRefusal.clear();
			}
			if (!acquired || swapchain == nullptr) {
				PendingPresentationPrepared = false;
				// Minimised, mid-resize, or a poll that found no free image. Not
				// an error, and not a reason to
				// stop ticking - the simulation carries on and the next frame
				// presents.
				//
				// **Cancelled rather than submitted, which is what SDL's own
				// example does here.** No swapchain texture was acquired, so
				// there is nothing to present and nothing recorded worth
				// executing; submitting an empty buffer sends it through the
				// whole submit path and consumes a frame in flight for no work.
				// Cancel is only legal *because* the acquire failed -
				// `SDL_CancelGPUCommandBuffer` is documented as an error once a
				// swapchain texture has been acquired, which is why every later
				// bail-out submits instead.
				SDL_CancelGPUCommandBuffer(command);
				return false;
			}

			PendingCommand = command;
			PendingSwapchain = swapchain;
			PendingWidth = width;
			PendingHeight = height;
			FrameClaimed = true;
			return true;
		}

		// Hands the claimed frame to whoever is about to record it.
		void TakeFrame(
			SDL_GPUCommandBuffer *&command, SDL_GPUTexture *&swapchain, uint32_t &width, uint32_t &height
		) {
			command = PendingCommand;
			swapchain = PendingSwapchain;
			width = PendingWidth;
			height = PendingHeight;

			PendingCommand = nullptr;
			PendingSwapchain = nullptr;
			PendingWidth = 0;
			PendingHeight = 0;
			FrameClaimed = false;
			PendingPresentationPrepared = false;
		}

		// Gets rid of a frame that was claimed and will never be recorded.
		//
		// **Submitted and not cancelled**, because a swapchain texture has been
		// acquired by the time this can be reached and SDL documents cancelling
		// after that as an error. An empty submit presents nothing and costs one
		// trip through the submit path, which is the correct price for a caller
		// that waited for a frame and then decided to quit.
		void AbandonFrame() {
			PendingPresentationPrepared = false;
			if (!FrameClaimed) {
				return;
			}
			if (PendingCommand != nullptr) {
				SDL_SubmitGPUCommandBuffer(PendingCommand);
			}

			PendingCommand = nullptr;
			PendingSwapchain = nullptr;
			PendingWidth = 0;
			PendingHeight = 0;
			FrameClaimed = false;
		}

		// Where the next capture goes, or empty for none. See
		// `render::RequestSceneCapture`.
		std::filesystem::path CapturePath;

		// Where the next complete host overlay goes, or empty for none.
		std::filesystem::path WindowCapturePath;

		// Which viewport's scene the pending capture wants, or `ANY_VIEWPORT`.
		//
		// **A panel per scene means the next `Render` is usually the wrong
		// one.** See `render::RequestSceneCapture`: the request outlives the
		// call that made it, and honouring it in whichever call comes next
		// photographs whatever that panel happens to be showing.
		size_t CaptureSlot = Renderer::ANY_VIEWPORT;

		// A readable stand-in for the write-only swapchain on a requested Studio
		// screenshot frame. Released after its download fence signals.
		SDL_GPUTexture *WindowCaptureTexture = nullptr;
		uint32_t WindowCaptureWidth = 0;
		uint32_t WindowCaptureHeight = 0;

		struct OwnedSceneCapture {
			SceneCaptureRequest Request;
			SceneCaptureResult Result;
			SDL_GPUTransferBuffer *Transfer = nullptr;
			SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
			bool Complete = false;
		};
		static constexpr size_t SCENE_CAPTURE_BYTE_LIMIT = 64u * 1024u * 1024u;
		std::array<OwnedSceneCapture, 4> SceneCaptures;
		bool HasSceneCaptureTransfers() const;
		void CompleteSceneCaptures(bool succeeded);
		bool ReadCapture(
			SDL_GPUTransferBuffer *from,
			uint32_t width,
			uint32_t height,
			SDL_GPUTextureFormat format,
			SceneCaptureResult &result
		) const;
		bool WriteCapture(const SceneCaptureResult &image, const std::filesystem::path &path) const;

		bool WriteCapture(
			SDL_GPUTransferBuffer *from,
			uint32_t width,
			uint32_t height,
			SDL_GPUTextureFormat format,
			const std::filesystem::path &path
		) const;

		// --- the shadow map -------------------------------------------------
		//
		// A depth texture and the pipeline that fills it. The **same instance
		// buffer** the colour pass binds, which is what makes a shadow map one
		// more draw over data that is already on the device.
		TargetPipeline ShadowPipeline;
		TargetPipeline PackedMeshShadowPipeline;
		// The same for what has no holes. A shader that may discard keeps the device from
		// writing depth before it has run, so solid things are drawn without one.
		TargetPipeline SolidShadowPipeline;
		TargetPipeline PackedMeshSolidShadowPipeline;
		// One shadow map in each depth format the installed documents ask for, so two
		// views of different documents do not make it again every frame.
		struct ShadowMaps {
			struct Map {
				NamedTexture Image;
				uint64_t UsedFrame = 0;
			};
			std::array<Map, 2> Maps{};

			// The map of one format, made when there is none, and the other one let
			// go after two seconds without a reader. Invalid when it cannot be made.
			NamedTexture Ensure(
				SDL_GPUDevice *device,
				SDL_GPUTextureFormat format,
				uint32_t width,
				uint32_t height,
				uint64_t frame
			);
			void Release(SDL_GPUDevice *device);
		};
		ShadowMaps SunShadows;
		// The map the last `EnsureShadow` chose. `SunShadows` owns it.
		SDL_GPUTexture *ShadowTexture = nullptr;
		SDL_GPUTextureFormat ShadowFormat = SDL_GPU_TEXTUREFORMAT_INVALID;

		// Depth tiles for every shadow-casting local light, filled by the
		// `local-shadows` node and created on first use.
		ShadowMaps LocalShadowAtlases;
		// The atlas this view's graph names. `LocalShadowAtlases` owns it.
		NamedTexture LocalShadowAtlas;
		LocalShadowUniforms LocalShadows{};
		// What the node being recorded samples: the atlas when its graph wires one
		// to it and a light filled it, else all zero, which reads as no shadow.
		LocalShadowUniforms LocalShadowReads{};
		bool EnsureLocalShadowAtlas(SDL_GPUTextureFormat format);
		// The atlas `LocalShadowReads` describes, else the fallback texture.
		SDL_GPUTextureSamplerBinding LocalShadowAtlasBinding() const;
		SDL_GPUSampler *ShadowSampler = nullptr;

		// The shadow atlas the sun's wide maps are drawn into, bound at the authored
		// `beamMap` slot, and how many it has room for. It grows and stays so.
		SDL_GPUTexture *BeamTexture = nullptr;
		uint32_t BeamMaps = 0;
		// What the far and the middle map in it were drawn from (`ContentHash`), or zero for
		// one that has to be drawn again whatever comes. They stay from frame to frame, for
		// every view and world whose own come to the same.
		std::array<uint64_t, 3> BeamContent{};
		// Has them drawn from scratch: for a new texture, and after a command buffer that
		// never ran.
		void ForgetSunMaps();

		// What every pass pushes. Only the sun cascade fields are written; the
		// portal fields hold the round body under the eye and its air.
		BeamUniforms Beams;
		// The same rows by themselves, for passes that do not bind that block. They are those of the
		// picture being drawn: the view's, or a mirror's.
		PlaceRows Place;
		void UsePlace(const PlaceRows &rows) {
			Place = rows;
			PutPlace(Beams, rows);
		}

		// --- the surface target ----------------------------------------------
		//
		// One pane's root picture: the capture taken from the eye reflected in
		// that pane, which the world passes and other captures sample.
		struct SurfaceSlotState {
			SDL_GPUTexture *Texture = nullptr;
			SDL_GPUTexture *Depth = nullptr;
			uint32_t Width = 0;
			uint32_t Height = 0;

			// The slot's cell in its bank's `RootPages`, when its capture shares
			// an atlas page. Such a slot owns no texture (`Texture` and `Depth`
			// are null): its picture is the cell's top-left `Width` x `Height`
			// texels. See `SurfaceImage`.
			std::optional<CaptureCells::Cell> Atlas;

			// Whether the slot holds a picture yet.
			//
			// The first frame has nothing to show, so a mirror draws as its own
			// tint rather than sampling whatever the driver handed back.
			bool Ready = false;

			// The frame clock when this slot last drew, for
			// `SurfaceView::FPS`.
			//
			// **Per slot rather than one stamp for the pass**, because the
			// surfaces do not refresh together and never have: one that has
			// never rendered has nothing to compare against, and one whose
			// content has not moved is skipped for a different reason entirely.
			// A shared stamp would let a mirror that redrew for its own reasons
			// reset the interval of every other mirror in the room.
			double Drawn = -1.0;

			// World to the clip space of the camera that took the picture, which
			// is what a pane projects its own world position through to read it.
			glm::mat4 ViewProjection{1.0f};

			// How solid this surface's image is, from the view that wrote it.
			float ImageOpacity = 1.0f;

			// What the pane puts the image through when it samples it.
			//
			// **Not part of the signature**, unlike the matrix beside it: the
			// effect changes no texel of the texture, only how the screen pass
			// reads it. A mirror switched to thermal has to change this frame
			// rather than on whichever later frame something happens to move -
			// the same argument `ImageOpacity` makes one line up.
			scene::SurfaceEffect Effect = scene::SurfaceEffect::None;

			// What the scene looked like when this surface last rendered.
			//
			// **Compared rather than trusted to a dirty bit**, for
			// `SignatureOf`'s reason: the draw list is written in bulk and
			// announces nothing. A match means this pass would redraw the
			// texture it already holds, so it is not run.
			//
			// Meaningless while `Ready` is false - a slot that has never
			// rendered refreshes on the signature it happens to hold, which is
			// why the two are always tested together.
			uint64_t Signature = 0;

			// What the sky image held when the slot was drawn, as `EnvironmentSignature`
			// tells it. Apart from the other, which is known before the sky is made.
			uint64_t Sky = 0;

			// What the particles, ribbons and world-space signs in the picture were, as
			// `AcceptedView::Streams` tells it.
			uint64_t Streams = 0;

			// Whether a part that shows in the picture, or casts a shadow in it, changed since
			// it was drawn, and which `SceneRowWatch::Changes::Sequence` was the last one asked.
			bool RowsStale = true;
			uint64_t RowsSeen = 0;
		};

		// The images doorways show, written by the capture node of the view whose
		// `View::DoorwayImage` names one. An image's texture follows that view's size.
		struct DoorwayImage {
			uint64_t Handle = 0;
			SDL_GPUTexture *Texture = nullptr;
			uint32_t Width = 0;
			uint32_t Height = 0;
			SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
		};
		std::vector<DoorwayImage> DoorwayImages;
		uint64_t NextDoorwayImage = 1;
		// The texture of a doorway image that has been written, or null.
		SDL_GPUTexture *DoorwayTexture(uint64_t handle) const;
		bool RecordDoorwayImage(SDL_GPUCommandBuffer *command, uint64_t handle, const NamedTexture &source);

		// Owned foreign radiance, queued on the CPU and accepted after graph submission.
		struct ImportedPortalImage {
			uint64_t Handle = 0;
			uint64_t LayerSet = 0;
			uint8_t LayerSetCount = 0;
			PortalImageBinding Binding;
			assets::ContentHash PixelHash;
			assets::ContentHash DepthHash;
			assets::ContentHash NormalHash;
			assets::ContentHash AmbientResponseHash;
			assets::ContentHash LightingBaselineHash;
			assets::ContentHash DirectionalResponseHash;
			std::optional<uint64_t> CaptureTick;
			uint64_t ContentRevision = 0;
			uint64_t LightingRevision = 0;
			uint32_t Width = 0;
			uint32_t Height = 0;
			SDL_GPUTexture *Texture = nullptr;
			SDL_GPUTexture *DepthTexture = nullptr;
			SDL_GPUTexture *NormalTexture = nullptr;
			SDL_GPUTexture *AmbientResponseTexture = nullptr;
			SDL_GPUTexture *LightingBaselineTexture = nullptr;
			SDL_GPUTexture *DirectionalResponseTexture = nullptr;
			size_t TextureBytes = 0;
			uint32_t TextureWidth = 0;
			uint32_t TextureHeight = 0;
			std::vector<std::byte> Pending;
			std::vector<std::byte> PendingDepth;
			std::vector<std::byte> PendingNormal;
			std::vector<std::byte> PendingAmbientResponse;
			std::vector<std::byte> PendingLightingBaseline;
			std::vector<std::byte> PendingDirectionalResponse;
			SDL_GPUCommandBuffer *Recorded = nullptr;
			bool Ready = false;
		};
		std::array<ImportedPortalImage, MAX_IMPORTED_PORTAL_IMAGES> ImportedPortals;
		std::array<ImportedPortalCaptureTree, MAX_IMPORTED_PORTAL_CAPTURE_TREES> ImportedPortalTrees;
		SDL_GPUTransferBuffer *PortalImportStaging = nullptr;
		// This buffer shares the aggregate staging budget with per-shadow buffers,
		// but its capacity is independent of their combined charge.
		size_t PortalImportStagingBytes = 0;
		PortalImageImportUsage PortalImportUsage;
		void ReportPortalImportUsage();
		void CacheResidentImage(ImportedPortalImage &image);
		void ReleasePortalImport(ImportedPortalImage &image, bool keepResidentCache = false);
		void RecordPortalImports(SDL_GPUCommandBuffer *command, const View &view, size_t viewSlot);
		void FinishPortalImports(SDL_GPUCommandBuffer *command, bool submitted);

		// Where one capture draws: a colour and a depth texture of one size.
		//
		// A pane seen in another capture has one per level (`MirrorLevel`),
		// written once and then read by the captures of the level above it, all
		// inside one frame: the order of `SurfaceCapturePlan::Postorder` is the
		// only ordering, and nothing is kept across frames.
		//
		// `EnsureSurface` and `EnsureMirror` set a target aside as a spare when
		// its slot is asked for another size, and take one back of the asked size
		// instead of creating textures: one frame's plan can visit a slot at one
		// level several times, each sized to that pane's footprint in a different
		// parent, and the facets of a turning mirror ball trade the same few
		// sizes every frame. `Parked` is the bank's `SpareFrame` when it was last
		// set aside.
		struct CaptureTarget {
			SDL_GPUTexture *Colour = nullptr;
			SDL_GPUTexture *Depth = nullptr;
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint64_t Parked = 0;
		};

		struct MirrorLevel {
			CaptureTarget Targets[scene::MAX_SURFACES];
		};

		// How many of a bank's frames a spare target waits unused before
		// `ReleaseStaleSpares` frees it.
		static constexpr uint64_t SPARE_TARGET_FRAMES = 120;

		// Every surface a viewport owns.
		//
		// **Indexed by surface number, and never released short of shutdown.**
		// A slot is allocated the first time an index is rendered and then kept,
		// which is deliberate rather than lax: the studio round-robins its
		// viewports, so one frame draws a world full of mirrors and the next
		// draws one with none. Releasing on absence would destroy and recreate
		// every surface texture on alternate frames, which is the same
		// reallocation `SCENE_TARGET_BLOCK` exists to avoid one layer up. The
		// high-water mark is bounded by `scene::MAX_SURFACES`.
		struct SurfaceBank {
			WeatherCaptureScratch WeatherCapture;
			SurfaceCapturePlan CapturePlan;
			SurfaceCaptureCache CaptureCache;
			std::vector<effects::RibbonVertex> CaptureRibbons;
			std::vector<CaptureBlendSlot> CaptureBlendOrder;
			SurfaceSlotState Surfaces[scene::MAX_SURFACES];

			// The environment image these captures were last drawn with. A capture is
			// drawn again when what it holds changed.
			SDL_GPUTexture *Sky = nullptr;

			// **Grown to the depth actually reached**, so a world with no
			// recursive mirrors costs one empty vector per viewport.
			std::vector<MirrorLevel> Mirrors;

			// Targets no slot holds now, of any size; see `CaptureTarget`.
			std::vector<CaptureTarget> SpareTargets;

			// What every colour image here is stored as, whatever the window's format
			// is: captures hold scene radiance, which the view's own tonemap maps.
			// `SurfacesAt` empties the bank when the graph asks for another format.
			SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;

			// Counts the frames this bank was drawn, for aging the spares.
			uint64_t SpareFrame = 0;

			// Root captures' shared colour pages and the cells handed out of
			// them; see `SurfaceSlotState::Atlas`. Pages stay until shutdown,
			// as slot textures do.
			CaptureCells RootCells;
			std::vector<SDL_GPUTexture *> RootPages;

			// The depth every atlas page pass clears and draws against.
			SDL_GPUTexture *AtlasDepth = nullptr;
		};

		// **One bank per viewport, and that is what makes a mirror a mirror when
		// a world is on screen twice.** A reflection is of the viewer: `scene::
		// AimSurfaceCameras` mirrors the world's `ActiveCamera` through each
		// pane, so two panels looking at one world want two different images out
		// of the same `SurfaceCamera`. With one shared bank they got one - the
		// panel that drew most recently wrote every surface texture, and the
		// other panel then composited its panes from a reflection computed for
		// somebody else's eye. Flying either camera moved the mirrors in both
		// windows, at half the frame rate, which reads as a projection fault
		// rather than as one texture with two authors.
		//
		// The aim is still world state and still per frame - one panel draws per
		// frame and re-aims before it does - so what has to be per viewport is
		// the *texture*, which outlives the frame that drew it. A panel that is
		// not this frame's shows its own last image rather than another panel's
		// current one.
		//
		// **Grown on demand rather than sized to a maximum.** A client has one
		// viewport and a scene with no mirrors has no banks at all; the studio's
		// four allocate as their panels first draw a surface, and each costs a
		// texture per live surface index and nothing per unused one.
		//
		// **Behind a pointer, null until its viewport draws.** A bank is hundreds of
		// kilobytes of slots, and a render camera's viewport is number 128 and up, so
		// a plain row of them made more than a hundred banks for the first one.
		std::vector<std::unique_ptr<SurfaceBank>> SurfaceBanks;

		SurfaceBank &SurfacesAt(size_t viewport) {
			if (SurfaceBanks.size() <= viewport) SurfaceBanks.resize(viewport + 1);
			if (SurfaceBanks[viewport] == nullptr) {
				ENGINE_PROFILE_CAT("make surface bank", core::ProfileCategory::Portals);
				SurfaceBanks[viewport] = std::make_unique<SurfaceBank>();
			}
			return *SurfaceBanks[viewport];
		}

		// A viewport's bank, or null when it never drew.
		const SurfaceBank *FindSurfaces(size_t viewport) const {
			return viewport < SurfaceBanks.size() ? SurfaceBanks[viewport].get() : nullptr;
		}

		// One viewport's bank, holding images of `format`.
		SurfaceBank &SurfacesAt(size_t viewport, SDL_GPUTextureFormat format) {
			SurfaceBank &bank = SurfacesAt(viewport);
			if (bank.Format != format) {
				ReleaseSurfaces(bank);
				bank.Format = format;
			}
			return bank;
		}

		// Frees every texture of a bank and forgets what its slots held.
		void ReleaseSurfaces(SurfaceBank &bank);

		SDL_GPUSampler *SurfaceSampler = nullptr;

		// Makes `ShadowTexture` a map of this format, and drops the other once no
		// view has used it for a second or two.
		bool EnsureShadow(SDL_GPUTextureFormat format);
		bool EnsureShadowSampler();
		TargetPipeline AmbientResponsePipeline;
		TargetPipeline DeferredLightingBaselinePipeline;
		TargetPipeline DeferredLightingDirectionalPipeline;
		// The lighting pass that mixes in what the `ray-trace` node found.
		TargetPipeline DeferredLightingRaysPipeline;
		TargetPipeline DeferredLocalLightPipeline;
		TargetPipeline DeferredLocalLightAccumulationPipeline;
		TargetPipeline AmbientMergePipeline;
		TargetPipeline AmbientCorrectPipeline;
		TargetPipeline DirectionalCorrectPipeline;

		// The beam atlas, made on the frame a hole first transports a shadow.
		//
		// **Shares `ShadowSampler`**, because it is the same kind of map read the
		// same way - a depth texture clamped at the edge, with the fragment
		// shader range-checking anyway.
		// @param maps How many wide maps of the sun it has to hold.
		bool EnsureBeams(uint32_t maps);

		// The one sampler every offscreen scene texture is read through.
		//
		// **Its own call because two passes need it and only one of them used to
		// create it.** It was made inside `EnsureSurface`, which a world of
		// nothing but portals never reaches - so the portal pass captured a null
		// sampler and handed it to `SDL_BindGPUFragmentSamplers`, which
		// dereferences it. A scene with a single mirror in it hid that
		// completely.
		//
		// Linear and clamped: the clamp is what stops a fragment at the very edge
		// of a pane wrapping to the far side of the picture.
		bool EnsureSurfaceSampler();

		// Sizes one surface slot's colour and depth. False when the slot
		// has nothing to draw into this frame: the device refused a first
		// build, or this frame already spent `MAX_SURFACE_ALLOCATIONS_PER_FRAME`
		// and the slot waits, keeping whatever picture it had.
		//
		// With `atlas`, the slot takes a cell of its bank's root pages instead of
		// textures of its own (see `SurfaceSlotState::Atlas`); a slot changing
		// between the two counts as a resize.
		bool
		EnsureSurface(size_t viewport, size_t index, uint32_t width, uint32_t height, bool atlas = false);

		// A target of exactly this size for a capture of `bank`'s: a spare when
		// one fits, newly made otherwise. Both textures are null when the device
		// refused either.
		CaptureTarget TakeCaptureTarget(SurfaceBank &bank, uint32_t width, uint32_t height);

		// What a pane samples for `surface`: the texture its picture is in and
		// the picture's rectangle there, in texture UV (x, y, width, height).
		struct SurfaceImageView {
			SDL_GPUTexture *Texture = nullptr;
			glm::vec4 Rect{0.0f, 0.0f, 1.0f, 1.0f};
		};
		SurfaceImageView SurfaceImage(const SurfaceBank &bank, const SurfaceSlotState &surface) const;

		// Page `index` of the bank's root pages, made on first use. Null when the
		// device refused it.
		SDL_GPUTexture *EnsureAtlasPage(SurfaceBank &bank, size_t index);

		// The bank's atlas depth, made on first use.
		bool EnsureAtlasDepth(SurfaceBank &bank);

		// A pipeline that draws one triangle over a capture, inside its pass. `behind`
		// tests depth, so it fills only what nothing covered.
		bool EnsureCaptureTriangle(
			TargetPipeline &pipeline,
			const char *vertexName,
			const char *fragmentName,
			uint32_t samplers,
			bool behind,
			uint32_t uniforms = 1
		);

		// Fills the viewport with one colour and leaves depth alone: how an
		// atlas page pass clears a cell without clearing the page. Made on
		// first use.
		TargetPipeline CaptureClearPipeline;
		bool EnsureCaptureClearPipeline();

		// Draws the sky where a capture has nothing yet. Made on first use.
		TargetPipeline CaptureSkyPipeline;
		bool EnsureCaptureSkyPipeline();

		// Surface slots built or resized during frame `FrameCounter`.
		uint32_t SurfaceAllocationsThisFrame();
		uint64_t SurfaceAllocationFrame = 0;
		uint32_t SurfaceAllocations = 0;

		// The target a capture below the root draws into, for pane `index` at
		// mirror level `level`, resized to what the capture plan asked.
		//
		// @return `null` when the device refused either texture.
		CaptureTarget *
		EnsureMirror(size_t viewport, uint32_t level, size_t index, uint32_t width, uint32_t height);

		// Starts a frame of `bank`'s spare targets: counts the frame and frees
		// the spares no slot has taken for `SPARE_TARGET_FRAMES` frames.
		void ReleaseStaleSpares(SurfaceBank &bank);

		// One opaque white texel, bound wherever a real texture is missing.
		//
		// **The pipelines declare two fragment samplers and a draw must bind
		// both.** An unbound sampler is undefined behaviour on several backends
		// where a wrongly bound one is merely ignored, and the uniform flag is
		// what stops the result being read - so any valid texture will do, and
		// what matters is that there is always one.
		//
		// This used to be `OverlayTexture`, which is created only when a debug
		// panel has something in it, standing in for `ShadowTexture`, which is
		// created only when something casts. Both are absent together in an
		// ordinary case - a scene of nothing but transparent geometry, with the
		// panels closed - and the screen pass then bound no samplers at all and
		// drew anyway. Owning a texture for the job costs four bytes of device
		// memory and removes the case rather than making it rarer.
		SDL_GPUTexture *FallbackTexture = nullptr;
		// The rows of `crown-sky.glsl` for a view no crown shades.
		SDL_GPUBuffer *NoCrowns = nullptr;
		// What every shader that declares CROWN_ROWS_BINDING is given.
		SDL_GPUBuffer *CrownRowsBound() const {
			return ActiveCrowns != nullptr ? ActiveCrowns : NoCrowns;
		}

		// GPU texture arrays built from a `layers:` set, keyed by the set's name
		// and owner, rebuilt when a layer's content changes.
		struct LayeredTextureEntry {
			SDL_GPUTexture *Texture = nullptr;
			std::vector<uint64_t> Revisions;
		};
		std::unordered_map<uint64_t, LayeredTextureEntry> LayeredTextures;
		// What a `strand:` or `scatter:` text says, and the texture that hands it to a shader; see
		// `scene/materials/StyleFields.hpp`. Keyed by the text's name, as any world may use it.
		struct StrandEntry {
			// Of a `scatter:` text only its layers and fins.
			scene::StrandStyle Style;
			// Null for a text that is no style.
			SDL_GPUTexture *Texture = nullptr;
			// The last frame that asked for it.
			uint64_t Used = 0;
			// Of a `scatter:` text, what finding its pieces needs to know.
			ScatterStack Stack;
		};
		std::unordered_map<uint32_t, StrandEntry> Strands;
		// The pieces of scattered parts, made with the first of them.
		std::shared_ptr<ScatterPoints> Pieces;
		// What `PiecesOf` last looked for in this frame and what it got. Neighbouring slots
		// mostly are parts of one size in one coat.
		struct PiecesAsked {
			uint64_t Frame = 0;
			const MeshEntry *Mesh = nullptr;
			glm::vec3 Scale{0.0f};
			float Size = 0.0f;
			core::Name Texts[2];
			const ScatterPoints::Set *Found = nullptr;
		} LastPieces;
		std::shared_ptr<ScatterShapes> PieceShapes;
		// Those of the part in a slot, or null while the slices have to look for them.
		const ScatterPoints::Set *PiecesOf(const scene::SurfaceShells &shells, uint32_t slot);
		// What each kind of them looks like, or null for one that is not asked for.
		using PieceSheets = std::array<const ScatterShapes::Sheets *, scene::MAXIMUM_SCATTER_PIECES>;
		// @param height   How tall the coat is, where a length of 1 is a metre.
		// @param sight    How far off a piece is told apart, for each metre of what is told apart of it.
		// @param nearest  How far off the nearest piece is. Kinds nobody tells apart from there are not
		//                 asked for.
		// @param pictures The other texture of the coat.
		// @return Whether all that are needed are baked.
		bool PieceSheetsOf(
			uint32_t slot,
			const ScatterPoints::Set &pieces,
			float height,
			float sight,
			float nearest,
			SDL_GPUTexture *pictures,
			PieceSheets &sheets
		);
		// The style of that name, read and uploaded the first time it is asked for.
		const StrandEntry &StrandsOf(core::Name name);
		// The style a slot wears, or null.
		const StrandEntry *StrandEntryOf(uint32_t slot);
		// One white layer, bound where an array slot has nothing to read.
		SDL_GPUTexture *FallbackArrayTexture = nullptr;

		// The UV-space draw of each `bake/` surface, and what each output was
		// last baked from.
		struct BakeVariant {
			assets::ContentHash CodeHash;
			TargetPipeline Pipeline;
			uint8_t ArraySlots = 0;
		};
		std::unordered_map<uint64_t, BakeVariant> BakePipelines;
		// The program counts as well as the revision, as a shader's newer text may be there
		// some frames after the revision that came with it.
		struct BakedFrom {
			uint64_t Revision = 0;
			assets::ContentHash CodeHash;
			bool operator==(const BakedFrom &) const = default;
		};
		std::unordered_map<uint64_t, BakedFrom> BakedRevisions;
		SDL_GPUShader *BakeVertexShader = nullptr;
		// Builds or replaces a bake pipeline; false when it cannot be built.
		bool AddBakeVariant(const core::Name &name, core::Name owner, std::span<const uint32_t> spirv);
		std::optional<ShaderBuild>
		DescribeBake(BakeVariant &variant, const core::Name &name, std::span<const uint32_t> spirv);
		bool InstallBake(uint64_t key, const BakeVariant &variant, ShaderBuild &build);
		// What geometry rays trace against and the pictures traced with them, made on
		// first use; see raytrace/RayScene.hpp.
		std::shared_ptr<RayTraceState> Rays;
		// The device bodies of every world drawn; see bodies/BodyField.hpp.
		std::shared_ptr<BodyDevice> Bodies;
		// The points of `InstanceGroup`s. See `groups/InstanceGroups.hpp`.
		std::shared_ptr<GroupDevice> Groups;
		// The plants of every world drawn; see foliage/FoliageDevice.hpp.
		std::shared_ptr<FoliageDevice> Foliage;
		// The smooth ground of every world drawn; see terrain/TerrainDevice.hpp.
		std::shared_ptr<TerrainDevice> Terrain;
		// The same of the water that was painted beside it.
		std::shared_ptr<TerrainDevice> PaintedWater;
		// The pictures far meshes end in; see impostor/ImpostorLibrary.hpp. Made
		// with the first thing that may want one.
		std::shared_ptr<ImpostorLibrary> Impostors;
		// The parts the view being drawn shows as impostors.
		std::shared_ptr<PartImpostors> PartImpostorDraws;
		// Starts them again after a command buffer they recorded into was dropped.
		void LoseRays();

		// Asks the texture table for the detail these views' drawn textures need, and
		// will need where their cameras are heading.
		void RequestTextureDetail(std::span<const View> views);
		// What one draw asks of one texture, as `TextureTable::RequestDetail` takes it.
		struct DetailAsk {
			TextureTable::StreamHandle Texture;
			float Texels, Worth, Soon;
		};
		// Where each camera was when it was last drawn, and how far it had come.
		struct EyeTrack {
			core::Vector3 Position;
			float Speed = 0;
			uint64_t Frame = 0;
			// The world it looked at, whose end is the end of this too.
			uint64_t World = 0;
			core::Name WorldName;
			// What a view that stands still asked, one for each texture, and all that it was
			// worked out from. A host may hand the same rows over from a ring of buffers, so a
			// few are kept, the oldest replaced first.
			struct Answer {
				std::vector<uint64_t> Basis;
				std::vector<DetailAsk> Asks;
			};
			std::array<Answer, 4> Answers;
			size_t Oldest = 0;
		};
		std::unordered_map<uint64_t, EyeTrack> EyeTracks;
		uint64_t DemandFrame = 0;
		// A texture that streams on one row of a draw list, and how much of it one world unit
		// covers there.
		struct DetailSheet {
			uint32_t Row;
			float PerUnit;
			TextureTable::StreamHandle Texture;
		};
		// The sheets of all rows in their order, and what they were worked out from. No camera is
		// in that, so one that moves over the same rows only weighs them again. A few lists are
		// kept, for several worlds in one frame.
		struct WornList {
			std::vector<uint64_t> Basis;
			std::vector<DetailSheet> Sheets;
			uint64_t Frame = 0;
		};
		std::array<WornList, 4> WornLists;
		// Draws the bakes `views` ask for that have not run at their revision.
		void RunSurfaceBakes(std::span<const View> views);
		// The array a `layers:` set names, each layer resolved within its own
		// owner; null until every layer is resident.
		SDL_GPUTexture *LayeredTexture(
			const core::Name &set, core::Name owner, const std::function<core::Name(core::Name)> &ownerOf
		);
		// The white single-layer array, made on first use.
		SDL_GPUTexture *EnsureFallbackArrayTexture();
		// A pipeline that fills a viewport of one `format` target through a fragment shader.
		SDL_GPUGraphicsPipeline *CreateImagePipeline(
			const char *fragment, uint32_t samplers, uint32_t uniformBuffers, SDL_GPUTextureFormat format
		);
		// `render::DrawTexture`.
		bool DrawTexture(SDL_GPUCommandBuffer *, SDL_GPUTexture *source, const TextureDrawTarget &);
		// One for each format drawn into.
		std::unordered_map<SDL_GPUTextureFormat, SDL_GPUGraphicsPipeline *> TextureDrawPipelines;

		SDL_GPUTexture *OverlayTexture = nullptr;
		SDL_GPUTransferBuffer *OverlayTransfer = nullptr;
		SDL_GPUSampler *OverlaySampler = nullptr;
		int OverlayWidth = 0;
		int OverlayHeight = 0;

		// Set when the overlay texture is created and cleared by the first
		// upload after it, which is made to cover the whole image rather than
		// only the region that changed.
		bool OverlayUninitialised = false;

		std::string Backend;

		// What this device takes, asked once at initialisation. Every shader
		// created below reads it rather than naming a format of its own.
		ShaderBinary Binary;

		SDL_GPUShader *LoadShader(
			std::string_view name,
			SDL_GPUShaderStage stage,
			uint32_t samplers,
			uint32_t uniformBuffers,
			uint32_t storageBuffers = 0
		) const;

		// A built-in compute pipeline from the same staged directory
		// `LoadShader` reads. The counts are the shader's declared bindings in
		// SDL's order; the thread counts must match its `local_size`.
		SDL_GPUComputePipeline *LoadComputePipeline(
			std::string_view name,
			uint32_t samplers,
			uint32_t readStorageBuffers,
			uint32_t writeStorageTextures,
			uint32_t writeStorageBuffers,
			uint32_t threadsX,
			uint32_t threadsY,
			uint32_t uniformBuffers = 1
		) const;
		SDL_GPUComputePipeline *LoadComputePipeline(const ComputeShape &shape) const;
		// As above, without a look at what was made ahead.
		SDL_GPUComputePipeline *MakeComputePipeline(const ComputeShape &shape) const;
		// Whether slow pipelines are made behind the frames that ask for them, on the tasks of `Ahead`.
		// They are for a host that has edited shaders behind too, see `ShaderEdits`. For any other
		// a frame waits, so that it is whole.
		bool MakesBehind() const;
		// Whether `LoadComputePipeline` answers a frame without a long wait. It does not for a slow
		// one that is on its way behind the frames.
		bool ComputeReady(const ComputeShape &shape) const {
			return !MakesBehind() || Ahead->Ready(shape);
		}

		// The slow pipelines that no start needs. For programs whose picture goes on, as an
		// unseen one has nobody who waits. `ReadyAhead` makes them ready to be made, once, and
		// `LookAhead` starts on them when no frame has waited for shaders for a while, which
		// `HoldAhead` tells it.
		void ReadyAhead();
		void LookAhead();
		void HoldAhead();
		void StartAhead();
		void EndAhead();
		std::unique_ptr<AheadPipelines> Ahead;
		// Null once a world with water has them. Its tasks are among those of `Ahead`.
		std::shared_ptr<WaterBuild> WaterAhead;
		bool AheadTried = false, AheadGoes = false, WaterTried = false;
		double AheadHeldAt = 0.0;

		// Non-owning, valid only within the joined startup compilation scope.
		StartupCompilation *Compilation = nullptr;
		std::vector<SDL_GPUShader *> *StartupShaders = nullptr;

		bool CreatePipelines(SDL_GPUTextureFormat swapchainFormat);

		// Binds a pipeline and records which family it belongs to.
		//
		// **Every opaque and transparent bind goes through this**, because
		// `DrawSlots` may substitute a variant for a run and has to know what to
		// put back. A pass that called `SDL_BindGPUGraphicsPipeline` directly
		// would leave the record saying something false, and the next run would
		// restore the wrong pipeline - a draw with somebody else's blend state,
		// which reads as a sorting bug.
		//
		// @param formats The formats of the pass, which pick the twin to bind.
		void BindPipeline(
			SDL_GPURenderPass *pass,
			const TargetPipeline &pipeline,
			PipelineFamily family,
			TargetFormats formats
		);

		// Frees a variant's pipelines.
		void ReleaseVariant(ShaderVariant &variant);

		// Describes the display and HDR pipelines a named fragment shader draws
		// through, for `ShaderBuild::RunAll` to build.
		//
		// @param variant  Where the pipelines go. Has to stay put until it is installed,
		//                 and so do the words.
		// @param name     What a material names it.
		// @param spirv    The module. Must declare the sampler and uniform slots
		//                 `opaque.frag` does - see `Renderer::AddShader`.
		// @param material Whether to admit its samplers by name too.
		// @return Nothing when the shader cannot be built at all.
		std::optional<ShaderBuild> DescribeVariant(
			ShaderVariant &variant,
			const core::Name &name,
			std::span<const uint32_t> spirv,
			std::span<const uint32_t> gbuffer,
			std::span<const std::vector<uint32_t>> vertex,
			bool material
		);

		// Replaces whatever is registered under the key with a build that has run.
		//
		// @return `false` when any of it was refused, and what was held stays.
		bool InstallVariant(Renderer &renderer, uint64_t key, ShaderVariant &variant, ShaderBuild &build);
		// Puts a built variant in place of the one the key has.
		void PutVariant(Renderer &renderer, uint64_t key, ShaderVariant variant);

		// Releases one variant's shader and pipelines.
		void DropShaderVariant(const core::Name &name, core::Name owner);

		// Releases every variant. Called from `Shutdown`.
		void ReleaseShaderVariants();

		// The variant a slot's shader means in the family currently bound.
		//
		// @return The pipeline, or null for no shader, an unknown one, or a
		//         family with no variants.
		TargetPipeline VariantFor(const core::Name &shader, core::Name owner) const;
		TargetPipeline PackedVariantFor(const core::Name &shader, core::Name owner) const;

		// `Direct` draws what the occlusion plan's phases step over: levels of detail and
		// surfaces of layers, whose draws their arguments do not describe.
		enum class SlotSelection : uint8_t {
			All,
			Direct,
		};

		// How many pixels a metre covers a metre from the eye in the view being recorded.
		float FocalPixels = 1024.0f;

		// The shells of the surface a slot wears, or null when it is drawn once.
		const scene::SurfaceShells *ShellsOf(uint32_t slot) const;

		// What parts that share a run share of their coat.
		struct CoatLook {
			const scene::SurfaceShells *Shells = nullptr;
			// Null for a coat with no style.
			const scene::StrandStyle *Style = nullptr;
			// Metres, and the most layers it takes.
			float Height = 0.0f, Most = 0.0f;
			// From so many metres on no piece of it is told apart, and the skin has their colour.
			// Infinite for a coat that is not made of pieces.
			float Far = std::numeric_limits<float>::infinity();
			// Whether a picture beside the style says how long it is and which way it lies.
			bool Pictured = false;
		};
		CoatLook CoatLookOf(const scene::SurfaceShells &shells, uint32_t slot);
		// How a part wears it.
		// @param pointed Whether the pass can draw the pieces by themselves.
		CoatSeen CoatSeenOf(const CoatLook &coat, uint32_t slot, const glm::vec3 &eye, bool pointed);

		// The coated parts of the pass being recorded, and the looks they have. Slots of one look
		// share all that a run shares, `SlotsShareRun`, but need not be neighbours.
		CoatDraws Coats;
		RowStream CoatRows;
		struct CoatedLook {
			uint32_t Slot = 0;
			CoatLook Coat;
			// Whether the pass can draw the pieces by themselves.
			bool Pointed = false;
			// The next look with the same hash, or none.
			uint32_t Next = std::numeric_limits<uint32_t>::max();
		};
		std::vector<CoatedLook> CoatedLooks;
		std::unordered_map<uint64_t, uint32_t> CoatedLookOf;
		// The number of the look a slot has in `CoatedLooks`, added if it is new.
		uint32_t CoatedLookFor(uint32_t slot, const scene::SurfaceShells &shells, bool pointed);
		// What of a slot's look a hash is worth taking of: enough to tell most looks apart.
		ContentHash LookHashOf(uint32_t slot) const;

		// Parts with levels of detail that chose the same level of the same look, gathered from the pass
		// being recorded as coats are.
		struct LodRun {
			// The first of them, and the level it draws.
			uint32_t Slot = 0;
			LodDrawLevel Level;
			bool SimpleShadow = false;
			uint32_t Count = 0;
			// The next run with the same hash, or none.
			uint32_t Next = std::numeric_limits<uint32_t>::max();
		};
		std::vector<LodRun> LodRuns;
		std::unordered_map<uint64_t, uint32_t> LodRunOf;
		// The run of each part, and its row in `Lod.Instances`.
		std::vector<std::array<uint32_t, 2>> LodParts;
		RowStream LodRows;
		// The rows of all pictures that `surface-capture` draws, one after another.
		RowStream CaptureRows;
		// Scratch: where each run starts, and the rows about to be sent.
		std::vector<uint32_t> LodStarts, GatheredRows;
		void GatherLod(uint32_t slot, const LodDrawLevel &level, bool simpleShadow);

		// Issues the draws for one contiguous run of instance-buffer slots.
		//
		// **The loop v0.9 exists to add.** Every draw used to be one call over
		// one cube; now a run may hold several meshes and each mesh several
		// material submeshes, so this splits the run wherever the mesh or the
		// instance's texture override changes and issues a call per resulting
		// piece. The instances themselves never move - the split is entirely in
		// `first_instance` and a count.
		//
		// **Consecutive-run splitting rather than grouping.** Sorting the run by
		// mesh would produce fewer draw calls and is exactly what the blended
		// pass may not have: that order is back-to-front from the eye and
		// reordering it is the transparency bug the sort exists to prevent. One
		// rule for both passes is worth more here than a draw call.
		//
		// @param command    The frame's command buffer, for the uniform pushes.
		// @param pass       The open render pass.
		// @param first      The first slot.
		// @param count      How many slots.
		// @param lighting   The pass's uniforms, or null for a depth-only pass
		//                   that binds no samplers and pushes nothing.
		// @param shadow     The shadow map to bind, or null.
		// @param shadowSampler   Its sampler.
		// @param surface    The surface texture to bind, or null.
		// @param surfaceSampler  Its sampler.
		// @param triangles  Incremented by what was actually drawn.
		// @return How many draw calls were issued.
		enum class VisibilityPass : uint8_t { Secondary, MainCamera };

		// One byte per packed slot: zero skips the slot in `DrawSlots`, and a
		// slot past its end is drawn. Empty draws every slot. Indirect phases ignore
		// it, because their argument buffers count every slot. A slot it skips ends a
		// run, so a pass that knows its slots before it opens uses `SecondarySlotPicks`.
		std::span<const uint8_t> SecondarySlotMask;
		// The slots the next `DrawSlots` draw, or null for all. Unlike the mask it
		// leaves runs whole; it must cover every slot asked for. Also what
		// `BindInstanceBuffers` binds. Indirect phases ignore it.
		const SlotPicks *SecondarySlotPicks = nullptr;

		uint32_t DrawSlots(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			uint32_t first,
			uint32_t count,
			const LightingUniforms *lighting,
			SDL_GPUTexture *shadow,
			SDL_GPUSampler *shadowSampler,
			SDL_GPUTexture *surface,
			SDL_GPUSampler *surfaceSampler,
			uint64_t tagFilter,
			uint64_t &triangles,
			const IndirectPhase *indirect = nullptr,
			SlotSelection selection = SlotSelection::All,
			VisibilityPass visibilityPass = VisibilityPass::Secondary,
			core::Name weatherPipeline = {}
		);

		// Notes that slots of the main view are drawn. It walks them, so ask once for neighbours.
		void RecordVisibilityDraw(uint32_t first, uint32_t count);
		void RecordVisibilityCandidate(uint32_t first, uint32_t count);
		void RecordVisibilityCandidates(std::span<const scene::DrawInstance> instances);

		// Binds mesh vertices plus the resident rows and one ordered index stream.
		void BindInstanceBuffers(
			SDL_GPURenderPass *pass,
			SDL_GPUBuffer *indices = nullptr,
			SDL_GPUBuffer *instances = nullptr,
			SDL_GPUBuffer *skinOffsets = nullptr
		);

		bool CreateGeometry();
		bool EnsureInstanceCapacity(
			uint32_t rows, uint32_t indices, bool &rowsReallocated, bool &indicesReallocated
		);
		// Makes a scene depth buffer of this size and format, keeping the one held
		// when it already is. See `SceneSlot::Depth` for why a viewport keeps its own.
		bool EnsureDepth(NamedTexture &image, uint32_t width, uint32_t height, SDL_GPUTextureFormat format);
		bool EnsureScene(uint32_t width, uint32_t height);
		bool EnsureWindowCapture(uint32_t width, uint32_t height);
		// @param timingSlot The timestamps of `command`, for the copy it records.
		bool RetainSceneFrame(
			SDL_GPUCommandBuffer *command, size_t slot, const FrameResult &result, uint32_t timingSlot
		);
		bool SubmitSceneCommand(SDL_GPUCommandBuffer *command);
		bool SubmitFrameBatchCommand(SDL_GPUCommandBuffer *command);
		void DropStagedSceneFrames();
		void QuarantineSpatialDepths();
		void PollSceneFrames();
		bool EnsureHistory(size_t slot, uint32_t width, uint32_t height);

		// Whether this renderer has a window at all.
		//
		// **Headless is a device with nothing claimed**, not a hidden window. A
		// hidden window still owns a swapchain, and whether one can be acquired
		// for a window nobody can see is a per-platform answer nobody should
		// have to know. With no window there is no swapchain and no question.
		bool Headless() const {
			return Window == nullptr;
		}

		// Headless frame pacing. A swapchain stops the CPU running more than
		// the allowed frames ahead of the GPU; headless has none, so without
		// this the CPU queues frames without limit, every queued frame holds
		// its resources, and GPU memory grows by gigabytes a second. After each
		// headless frame `ThrottleHeadlessFrames` submits an empty command
		// buffer with a fence, which on one queue signals when that frame is
		// done, and waits on the oldest once more than the allowed number are
		// outstanding.
		//@{
		std::deque<SDL_GPUFence *> HeadlessFrames;
		uint32_t AllowedFramesInFlight = 1;
		FramePace Pace;
		void ThrottleHeadlessFrames();
		void ReleaseHeadlessFrames();
		//@}

		// The colour format every pipeline and the scene target are built
		// against.
		//
		// **One answer, asked in five places.** Headless has no swapchain to
		// ask, so it takes a fixed format - and the format has to be the *same*
		// fixed one everywhere, or a pipeline is built for one target and bound
		// to another. That is the whole reason this is a function rather than a
		// call to SDL at each use.
		SDL_GPUTextureFormat ColourFormat() const {
			return Headless() ? SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM
							  : SDL_GetGPUSwapchainTextureFormat(Device, Window);
		}
		bool EnsureOverlay(int width, int height);

		// What an authored shader is drawn as, each with pipelines of its own shape.
		enum class ShaderFamily : uint8_t { Surface, Content, Lens, Grade, Pass, Count };
		// New text of a shader, while its pipelines are made on the pool. What was there draws
		// until all of these are and is then replaced in one go, so a material is never
		// without its glass or its mirrors.
		struct ShaderEdit;
		using ShaderEditTable = std::unordered_map<uint64_t, std::shared_ptr<ShaderEdit>>;
		std::array<ShaderEditTable, size_t(ShaderFamily::Count)> ShaderEditTables;
		ShaderEditTable &EditsOf(ShaderFamily family) {
			return ShaderEditTables[size_t(family)];
		}
		// The texts of a family that the device refused.
		std::unordered_map<uint64_t, assets::ContentHash> &RefusalsOf(ShaderFamily family);
		// Installs what the pool has finished for this shader and starts on `module` if
		// that is not what is drawn then. One text of a shader is made at a time.
		void MakeBehind(
			Renderer &renderer,
			ShaderFamily family,
			core::Name name,
			core::Name owner,
			const ShaderModule &module
		);
		// Describes the pipelines of an edit from its own copy of the words.
		std::optional<ShaderBuild>
		DescribeEdit(ShaderFamily family, ShaderEdit &edit, const core::Name &name);
		// Installs an edit that was tried, or notes that it was refused.
		void InstallEdit(Renderer &renderer, ShaderFamily family, uint64_t key, ShaderEdit &edit);
		// Gives the key the pipelines another owner has for the same words.
		bool ShareVariant(Renderer &renderer, ShaderFamily family, uint64_t key, const ShaderEdit &edit);
		// Below all that its tasks use. Made with the first edit, and ended with the variants.
		std::unique_ptr<parallel::TaskScope> ShaderTasks;
	};
}

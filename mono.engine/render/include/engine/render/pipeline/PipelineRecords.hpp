#pragma once

// The `render` hook family: what one renderer did, as owned records.
//
// Off until somebody asks. While it is on, every `Render` call appends a frame
// record per world, a view record per view, a record per graph node and timed
// pass, and one record per stage that did work. Copy them after the frame:
//
//     AskRenderHooks(renderer, core::HookConsumer::Panel, core::HookFamily::Render);
//     ...render a frame...
//     for (const RenderNodeRecord &node : RenderNodeRecords(renderer, last)) ...
//
// Device time arrives later, as `render.pass-gpu` records, once the timestamp
// queries of that frame complete. It needs `ProfilingTier::Full`, which also
// samples only some frames. Nothing here waits for the device.
//
// `PipelineReaders.hpp` sums and pairs records for a consumer that wants totals.
//
// @tier L12 · client

#include <engine/core/Hooks.hpp>
#include <engine/core/Name.hpp>
#include <engine/render/FrameResult.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <vector>

namespace engine::render {

	class Renderer;

	// Where in the pipeline a record was taken. Process-local numbers: the name
	// from `Describe` is what leaves the process.
	enum class RenderBoundary : uint8_t {
		Frame,
		View,
		Node,
		Pass,
		PassGpu,
		ScenePlan,
		Shadow,
		SurfaceCapture,
		Wormholes,
		Water,
		Weather,
		WeatherShadow,
		WeatherSimulation,
		Particles,
		Composite,
		Capture,
		ImageRelease,
	};

	// How many boundaries there are.
	inline constexpr size_t RENDER_BOUNDARY_COUNT = 17;

	// A boundary's hook name, as `docs/hooks.toml` lists it.
	constexpr std::string_view Describe(RenderBoundary boundary) {
		switch (boundary) {
		case RenderBoundary::Frame:
			return "render.frame";
		case RenderBoundary::View:
			return "render.view";
		case RenderBoundary::Node:
			return "render.node";
		case RenderBoundary::Pass:
			return "render.pass";
		case RenderBoundary::PassGpu:
			return "render.pass-gpu";
		case RenderBoundary::ScenePlan:
			return "render.scene-plan";
		case RenderBoundary::Shadow:
			return "render.shadow";
		case RenderBoundary::SurfaceCapture:
			return "render.surface-capture";
		case RenderBoundary::Wormholes:
			return "render.wormholes";
		case RenderBoundary::Water:
			return "render.water";
		case RenderBoundary::Weather:
			return "render.weather";
		case RenderBoundary::WeatherShadow:
			return "render.weather-shadow";
		case RenderBoundary::WeatherSimulation:
			return "render.weather-simulation";
		case RenderBoundary::Particles:
			return "render.particles";
		case RenderBoundary::Composite:
			return "render.composite";
		case RenderBoundary::Capture:
			return "render.capture";
		case RenderBoundary::ImageRelease:
			return "render.image-release";
		}
		return {};
	}

	// One kind of stage work. Grouped by the boundary whose records carry it, in
	// `RenderBoundary` order. `Describe` gives the `core::Metrics` counter that
	// reports the same number.
	enum class RenderCounter : uint8_t {
		// On `Frame` records.
		PipelineDeferredCreates,
		PipelineDeferredFailures,
		PipelineTargetCreates,
		InterfacePipelineCreates,
		SceneFrameRetentionSkipped,
		AuthoredPasses,
		InstancesFullUploadBytes,
		InstancesPrefixUploadBytes,
		InstancesRowUploadOperations,
		InstancesPrefixDispatches,
		MeshPackedUploadBytes,
		MeshDeformDispatches,
		SurfaceBakes,
		FoliagePlantsUploaded,
		FoliagePlantsTested,
		ImpostorBakes,
		PortalImportUploads,
		PortalImportUploadBytes,

		// On `Shadow` records.
		ShadowClears,

		// On `SurfaceCapture` records.
		SurfaceLookupProbes,
		// Captures seen through one mirror, then two, and so on, and the pixels
		// they covered. In depth order, so the first plus a level names one.
		SurfaceCapturesDepth1,
		SurfaceCapturesDepth2,
		SurfaceCapturesDepth3,
		SurfaceCapturesDepth4,
		SurfacePixelsDepth1,
		SurfacePixelsDepth2,
		SurfacePixelsDepth3,
		SurfacePixelsDepth4,

		// On `Wormholes` records.
		WormholeMouths,
		WormholeLensPixels,
		WormholeCubeTexels,
		WormholeFarFaces,
		WormholeClosedDoors,
		WormholeTableUploadBytes,
		// Marched mouths whose half-resolution exits were kept from an earlier
		// frame instead of marched again.
		WormholeExitsKept,
		// Maps of the sun about the far side of a mouth.
		WormholeSunMaps,

		// On `Water` records.
		WaterSurfaces,
		WaterTriangles,
		WaterUnderwaterViews,
		WaterUploadBytes,
		WaterCellSteps,

		// On `Weather` records.
		WeatherResidencyCacheHits,
		WeatherRefusedViewDemands,
		WeatherRefusedRefinements,
		WeatherPageUploads,
		WeatherPageUploadBytes,
		WeatherClockDispatches,
		WeatherClockAnchors,
		WeatherClockAdvances,
		WeatherClockCacheHits,
		WeatherClockUniformBytes,
		WeatherFieldDispatches,
		WeatherFieldCacheHits,
		WeatherCertifiedEmptyFieldSkips,
		WeatherGeneratedCells,
		WeatherGeneratedBytes,
		WeatherEmptyBindingInitializedBytes,
		WeatherSummaryDispatches,
		WeatherSummaryCacheHits,
		WeatherResidentBricks,
		WeatherRayDispatches,
		WeatherRayPixels,
		WeatherDetailDispatches,
		WeatherBakeDispatches,
		WeatherTemporalDispatches,
		WeatherReconstructDispatches,
		WeatherHistoryCopyBytes,
		WeatherHistorySamples,
		WeatherHistoryResets,
		WeatherProductRefusals,
		WeatherFragmentFallbacks,
		WeatherCaptureViews,
		WeatherCaptureCanonicalFallbacks,
		WeatherCaptureScratchImageCreations,
		RainMapDraws,
		WetnessUpdates,
		WetnessDropUploadBytes,
		WetnessReadbacks,
		WeatherGenerations,
		WeatherUnsettledGenerations,

		// On `WeatherShadow` records.
		WeatherShadowDispatches,
		WeatherShadowTexels,
		WeatherShadowRebuilds,
		WeatherShadowCacheHits,
		WeatherShadowStaggered,
		WeatherShadowBorrowed,
		WeatherShadowMissingFields,
		WeatherShadowRefusedDemands,
		WeatherShadowResourceRefusals,
		WeatherShadowPipelineRefusals,
		WeatherShadowAllocationRefusals,
		WeatherShadowRecordRefusals,

		// On `WeatherSimulation` records.
		WeatherStatefulDispatches,
		WeatherStatefulWorkgroups,
		WeatherStatefulQueueSubmissions,
		WeatherStatefulUploadBytes,
		WeatherStatefulReadbackBytes,
		WeatherStatefulPackedCopyBytes,
		WeatherStatefulAllocatedBytes,
		WeatherStatefulPublished,
		WeatherStatefulRefused,
		WeatherStatefulFallbacks,
		WeatherStatefulPhysicalOwners,

		// On `Particles` records.
		ParticlesEmissionDispatchLanes,
		ParticlesIntegrationDispatchLanes,
		ParticlesWorkUploadBytes,
		ParticlesEmitWorkUploadBytes,
		ParticlesParameterUploadBytes,
		ParticlesCurveUploadBytes,
		GpuParticleFieldSamplePrepareBytes,
		GpuParticleFieldSampleUploadBytes,
		MeshParticlesCut,
		MeshParticlesMadeFar,
		ParticlesThinned,

		// On `Composite` records.
		ColourClearCommands,
		ColourClearBytes,
		OcclusionClearCommands,
		OcclusionClearBytes,
		EmptyDepthClears,
		EmptyLightingClears,
		EmptyEnvironmentClears,
		IdentityForwardOutputs,
		IdentityBlitCommands,
		IdentityCopyCommands,
		IdentityCopyBytes,
		IdentityEnvironmentCopyCommands,
		IdentityEnvironmentCopyBytes,
		DepthPeelPixels,
		TransparentRasterPasses,
		TransparentLayerPasses,
		TransparentLayerPixels,
		TransparentLayerDepthBytes,
		TransparentLayerInterfaceBatches,
		RefractionGuardPixels,
		GridCompositeCommands,
		GridCompositePixels,
		GridCompositeInputBytes,
		GridCompositeWriteBytes,
		ReflectionsTraces,
		ReflectionsProbes,
		BouncedLightTraces,
		BouncedLightProbeVolumes,
		HighlightsStyles,
		DecalsDrawn,
		DecalsUploadBytes,
		DecalsReceiverClasses,
		DecalsRefusedReceivers,
		AdornmentsRecords,
		AdornmentsUploadBytes,
		AdornmentsDropped,
		AmbientOutputBytes,
		LightingBaselineOutputBytes,
		DirectionalResponseOutputBytes,
		ColourComposeOutputBytes,
		DepthComposeOutputBytes,
		EyeImageBlits,
		EyeImageOutputBytes,
		SpatialOverlayOutputBytes,

		// On `Capture` records.
		SceneCaptureDownloads,
		SceneCaptureDownloadBytes,
		DataCaptureReadbackResources,
	};

	// How many counters there are, and the most any one boundary carries.
	inline constexpr size_t RENDER_COUNTER_COUNT = 161;
	inline constexpr size_t RENDER_COUNTERS_PER_BOUNDARY = 44;

	// The `core::Metrics` name a counter reports under.
	std::string_view Describe(RenderCounter counter);

	// Which boundary's records carry a counter.
	RenderBoundary BoundaryOf(RenderCounter counter);

	// Whether a counter is a level: how much there is after the frame, not how
	// much work the stage did. Only records without a view carry levels.
	bool IsLevel(RenderCounter counter);

	// A group of record fields that is either measured or not.
	enum class RenderField : uint16_t {
		// `ViewSlot`.
		View = 1 << 0,
		// `BeginMilliseconds` and `CpuMilliseconds`.
		CpuTime = 1 << 1,
		// `GpuMilliseconds`.
		GpuTime = 1 << 2,
		// `Work`.
		Work = 1 << 3,
		// `Visible` and `Culled`.
		Instances = 1 << 4,
		// Every counter of the boundary except levels.
		Counters = 1 << 5,
		// `LiveBytes` and `PeakBytes`.
		Memory = 1 << 6,
		// `FramesInFlight` and `FrameLimit`.
		Flight = 1 << 7,
		// `Outcome`.
		Outcome = 1 << 8,
	};

	// The measured fields of one record. An absent field reads as zero, and that
	// zero means nothing.
	class RenderFields {
	  public:
		constexpr RenderFields() = default;
		constexpr RenderFields(std::initializer_list<RenderField> fields) {
			for (const RenderField field : fields)
				Set(field);
		}
		constexpr void Set(RenderField field) {
			Bits = static_cast<uint16_t>(Bits | static_cast<uint16_t>(field));
		}
		constexpr bool Has(RenderField field) const {
			return (Bits & static_cast<uint16_t>(field)) != 0;
		}

	  private:
		uint16_t Bits = 0;
	};

	// Commands recorded and bytes moved between two points of a frame.
	struct RenderWork {
		uint32_t DrawCalls = 0;
		uint32_t Dispatches = 0;
		uint64_t Triangles = 0;
		// Bytes the tracked transfer wrappers copied each way.
		//@{
		uint64_t UploadedBytes = 0;
		uint64_t DownloadedBytes = 0;
		//@}
		// Payload bytes the tracked resource wrappers created and released.
		//@{
		uint64_t AllocatedBytes = 0;
		uint64_t ReleasedBytes = 0;
		//@}

		RenderWork &operator+=(const RenderWork &more) {
			DrawCalls += more.DrawCalls;
			Dispatches += more.Dispatches;
			Triangles += more.Triangles;
			UploadedBytes += more.UploadedBytes;
			DownloadedBytes += more.DownloadedBytes;
			AllocatedBytes += more.AllocatedBytes;
			ReleasedBytes += more.ReleasedBytes;
			return *this;
		}
		bool operator==(const RenderWork &) const = default;
	};

	// Which world, view and frame a record belongs to.
	struct RenderRecordSource {
		// Grows by one per record of a renderer, over every world and type.
		uint64_t Sequence = 0;
		// Which recorded `Render` call. Not the renderer's own frame number, which
		// repeats after a failed batch and restarts with a new device.
		uint64_t Frame = 0;
		uint64_t World = 0;
		core::Name WorldName;
		size_t ViewSlot = 0;
		core::Name Pipeline{};
	};

	// One `render.node`, `render.pass` or `render.pass-gpu`.
	struct RenderNodeRecord {
		RenderBoundary Boundary = RenderBoundary::Node;
		RenderFields Available{};
		// Whether the node's handler accepted it. Passes are always accepted.
		bool Accepted = true;
		RenderRecordSource Source{};
		// The authored node name, or the pass name a node entered.
		core::Name Name;
		// Start, from the beginning of the frame it ran in, and CPU recording time.
		//@{
		double BeginMilliseconds = 0.0;
		double CpuMilliseconds = 0.0;
		//@}
		double GpuMilliseconds = 0.0;
		RenderWork Work{};
	};

	// How one `Render` call ended.
	enum class RenderOutcome : uint8_t {
		// No command buffer was acquired, so nothing was recorded.
		Skipped,
		Submitted,
		// Submitted to release the device, after a view failed to record.
		SubmittedAfterViewFailure,
		// The command buffer never reached the device.
		Aborted,
	};

	// One `render.frame`, `render.view` or stage record.
	struct RenderStageRecord {
		RenderBoundary Boundary = RenderBoundary::Frame;
		RenderFields Available{};
		RenderOutcome Outcome = RenderOutcome::Skipped;
		RenderRecordSource Source{};
		double BeginMilliseconds = 0.0;
		// CPU time of the stage. A frame's covers the whole `Render` call.
		double CpuMilliseconds = 0.0;
		RenderWork Work{};
		// Mesh instances that reached the camera passes, and those rejected.
		//@{
		uint32_t Visible = 0;
		uint32_t Culled = 0;
		//@}
		// Headless frames the device still owns, and how many it may.
		//@{
		uint32_t FramesInFlight = 0;
		uint32_t FrameLimit = 0;
		//@}
		// Renderer payload bytes after the frame, and the most ever held.
		//@{
		uint64_t LiveBytes = 0;
		uint64_t PeakBytes = 0;
		//@}
		// Which slots of `Counts` were measured.
		uint64_t Counted = 0;
		// The boundary's counters, in `RenderCounter` order. Read with `Count`.
		std::array<uint64_t, RENDER_COUNTERS_PER_BOUNDARY> Counts{};

		// A counter's value, or nothing when this record did not measure it.
		std::optional<uint64_t> Count(RenderCounter counter) const;
	};

	// Which renderer image left the renderer, and how.
	enum class RenderRelease : uint8_t {
		CancelResourceImage,
		DropPortalImage,
		ReplacePortalImage,
		ReleasePortalImport,
		DropCaptureTree,
	};

	// A release's stable name in tools.
	std::string_view Describe(RenderRelease release);

	// One `render.image-release`: a request to let go of a resident or imported
	// image. Not tied to a frame.
	struct RenderReleaseRecord {
		uint64_t Sequence = 0;
		RenderRelease Release = RenderRelease::CancelResourceImage;
		// The token or handle the request named.
		uint64_t Token = 0;
		// Whether it named something still held. A repeated release does not.
		bool Applied = false;
	};

	// Replaces the hook families one consumer reads from this renderer. An empty
	// mask is how that consumer leaves; the last one out frees the records.
	void AskRenderHooks(Renderer &renderer, core::HookConsumer consumer, core::HookMask families);

	// Which families record on this renderer.
	const core::HookSwitch &RenderHooks(const Renderer &renderer);

	// Copies the records newer than `after`, oldest first, over every world.
	//
	// @param after The last `Sequence` this consumer read, or zero for all.
	//@{
	std::vector<RenderNodeRecord> RenderNodeRecords(const Renderer &renderer, uint64_t after = 0);
	std::vector<RenderStageRecord> RenderStageRecords(const Renderer &renderer, uint64_t after = 0);
	std::vector<RenderReleaseRecord> RenderReleaseRecords(const Renderer &renderer, uint64_t after = 0);
	//@}

	// The newest record's sequence, so a consumer can start reading from now.
	uint64_t LatestRenderRecord(const Renderer &renderer);

	// How many records were replaced before the ring's oldest survivor.
	uint64_t OverwrittenRenderRecords(const Renderer &renderer);
}

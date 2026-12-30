// What a scene pass is, wherever it is opened - and the rest of the operations
// every node family shares.
//
// They are members of `ViewRecording`, so every node family can call them from
// its own translation unit.
//
// The three capture passes stay separate on purpose - a mirror reflects its
// viewer through one plane and a hole carries it onto a second pane, and the
// two panes read their pictures back by different lookups. What was never a
// difference between them is how a scene pass is *opened* and what the world's
// own draws look like once it is, and those were written out twice side by side
// before v0.15, so every bug in one was available to the other.

#include "DisplayColour.hpp"
#include "FogRange.hpp"
#include "SceneDepth.hpp"
#include "SsaoSettings.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "foliage/FoliageDevice.hpp"
#include "pipeline/GraphHistory.hpp"
#include "pipeline/RenderCounters.hpp"
#include "terrain/TerrainDevice.hpp"
#include "weather/DomeCloudShadows.hpp"
#include "weather/WeatherFallback.hpp"
#include "weather/WeatherShadows.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <utility>
#include <vector>

namespace engine::render {

	const graph::Node *ViewRecording::GraphNode(core::Name kind) const {
		return Prepared.Pipeline->NodeLookup.Enabled(Prepared.Pipeline->Graph, kind);
	}

	namespace {
		// The feature a kind of node exists for, and which a view may refuse, or none.
		uint32_t FeatureOf(core::Name kind) {
			using enum scene::RenderFeature;
			static const std::array<std::pair<core::Name, scene::RenderFeature>, 9> OWNED{{
				{core::Name("shadow"), Shadows},
				{core::Name("local-shadows"), Shadows},
				{core::Name("weather-shadow-map"), Shadows},
				{core::Name("screen-space-reflections"), Reflections},
				{core::Name("bloom"), PostProcessing},
				{core::Name("dof"), PostProcessing},
				{core::Name("god-rays"), PostProcessing},
				{core::Name("shader-lenses"), PostProcessing},
				{core::Name("authored-passes"), PostProcessing},
			}};
			for (const auto &[owned, feature] : OWNED)
				if (owned == kind) return scene::FeatureBit(feature);
			return 0;
		}
	}

	bool ViewRecording::GraphEnabled(core::Name kind) const {
		if (Prepared.RefusedFeatures != 0 && (FeatureOf(kind) & Prepared.RefusedFeatures) != 0) return false;
		return GraphNode(kind) != nullptr;
	}

	const graph::ScheduledNode *ViewRecording::ScheduledFor(graph::NodeId id) const {

		for (const graph::ExecutionWave &wave : Prepared.Pipeline->Schedule.Waves) {
			for (const graph::ScheduledNode &scheduled : wave.Nodes) {
				if (scheduled.Node == id) {
					return &scheduled;
				}
			}
		}
		return nullptr;
	}

	bool ViewRecording::ReserveSpatialDepth() {
		const View &view = *Input.Source;
		if (!view.CaptureSpatialDepth || !view.SpatialStoreIdentity || !view.SpatialSnapshotSequence ||
			!State->SpatialRendererIdentity || !State->NextSpatialFrame || !Prepared.SceneWidth ||
			!Prepared.SceneHeight || Live.SpatialDepth.Frame)
			return false;
		auto &slot = State->SlotAt(Input.TargetSlot);
		if (!slot.SpatialDepth)
			slot.SpatialDepth =
				std::make_unique<SpatialDepthFrames>(State->SpatialDepthMemory, State->SpatialDepthReads);
		auto *frames = slot.SpatialDepth.get();
		const SpatialDepthFrameKey key{
			State->SpatialRendererIdentity,
			view.SpatialStoreIdentity,
			Input.TargetSlot,
			State->NextSpatialFrame++
		};
		if (!frames->AcceptsDomain(key)) {
			if (!frames->CancelAll()) return false;
			frames->Reap(State->Device);
			if (!frames->Shutdown(State->Device)) return false;
		}
		if (!frames->Reserve(
				State->Device,
				key,
				Prepared.SceneWidth,
				Prepared.SceneHeight,
				Prepared.Pipeline->Formats.Depth
			))
			return false;
		SpatialDepthFrameInfo info;
		info.Key = key;
		info.SnapshotSequence = view.SpatialSnapshotSequence;
		info.ViewProjection = Prepared.Matrices.ViewProjection;
		info.CameraFrame = Input.CameraFrame;
		info.GeometryFrame = Input.VisibilityCameraFrame;
		info.Width = Prepared.SceneWidth;
		info.Height = Prepared.SceneHeight;
		if (!frames->SetInfo(key, info)) {
			(void)frames->Abort(State->Device, key);
			return false;
		}
		try {
			State->GraphResources.StagedSpatialDepths.push_back({Input.TargetSlot, key, false});
		} catch (...) {
			(void)frames->Abort(State->Device, key);
			throw;
		}
		Live.SpatialDepth = key;
		Live.SpatialDepthProjection = info;
		return true;
	}

	bool ViewRecording::RecordSpatialDepth(SDL_GPUTexture *source) {
		if (!Live.SpatialDepth.Frame || Input.TargetSlot >= State->SceneSlots.size()) return false;
		auto &slot = State->SceneSlots[Input.TargetSlot];
		Live.SpatialDepthRecorded =
			slot.SpatialDepth && slot.SpatialDepth->Record(Live.Command, Live.SpatialDepth, source);
		return Live.SpatialDepthRecorded;
	}

	void ViewRecording::EndIncompleteView() {

		if (State->BatchActive) {
			// The batch owner settles downloads and visibility with its outcome.
			State->BatchFailed = true;
		} else {
			const bool submitted = SDL_SubmitGPUCommandBuffer(Live.Command);
			if (submitted) {
				State->CommitPendingGraphHistoryWrites(Live.Command);
				State->ClearSubmittedGraphHistoryWrites();
			} else {
				State->DiscardPendingGraphHistoryWrites(Live.Command);
				State->ClearSubmittedGraphHistoryWrites();
			}
			State->CompleteResidentUploads(submitted);
			if (!submitted) State->ForgetSunMaps();
			// The submission has no fence here; retain these reservations until teardown.
			State->QuarantineSpatialDepths();
			State->DropDownloads();
			State->VisibilityWorking.Invalidate();
			State->VisibilityCompleted = {};
		}
	}

	bool ViewRecording::ProfileEnabled(const graph::RunContext &context) const {
		const graph::Node *node =
			Prepared.Pipeline != nullptr ? Prepared.Pipeline->Graph.Find(context.Node) : nullptr;
		const std::string *profile = node != nullptr ? node->Parameter(core::Name("profile")) : nullptr;
		return profile == nullptr || *profile != "false";
	}

	void ViewRecording::BeginNodeProfile(const graph::RunContext &) {
		ClosePass();
		Live.NodeProfileActive = true;
		Live.DroppedNodeMarks = 0;
	}

	size_t ViewRecording::EndNodeProfile(const graph::RunContext &) {
		ClosePass();
		Live.NodeProfileActive = false;
		return Live.DroppedNodeMarks;
	}

	void ViewRecording::ClosePass() {
		const uint32_t timingSlot = Live.TimingSlot;
		SDL_GPUCommandBuffer *const timedCommand = Live.TimedCommand;
		const uint32_t openedMark = Live.OpenedMark;

		State->Recorder.EndPass();
		if (!Live.TimedName.IsValid()) {
			return;
		}
		if (State->PassMarksWanted() && timingSlot < VulkanTimestamps::SLOTS) {
			const uint32_t closedMark = State->Timestamps.Mark(timedCommand);
			if (openedMark < VulkanTimestamps::MARKS && closedMark < VulkanTimestamps::MARKS) {
				State->PendingMarks[timingSlot].push_back(
					{Live.TimedName, openedMark, closedMark, State->Recorder.Source()}
				);
			}
			if (closedMark >= VulkanTimestamps::MARKS) {
				Live.DroppedNodeMarks++;
			}
		}
		Live.TimedName = {};
	}

	void ViewRecording::EnterNamedPass(core::Name name, SDL_GPUCommandBuffer *recordedCommand) {
		const uint32_t timingSlot = Live.TimingSlot;

		ClosePass();
		const graph::Node *node = nullptr;
		const graph::ScheduledNode *scheduled = nullptr;
		for (const graph::ExecutionWave &wave : Prepared.Pipeline->Schedule.Waves) {
			for (const graph::ScheduledNode &candidate : wave.Nodes) {
				const graph::Node *candidateNode = Prepared.Pipeline->Graph.Find(candidate.Node);
				if (candidateNode != nullptr && candidateNode->Name == name) {
					node = candidateNode;
					scheduled = &candidate;
					break;
				}
			}
			if (scheduled != nullptr) {
				break;
			}
		}
		if (scheduled != nullptr &&
			(scheduled->Queue == graph::ExecutionQueue::Graphics ||
			 scheduled->Queue == graph::ExecutionQueue::Transfer) &&
			node->Kind != core::Name("mesh-residency") && node->Kind != core::Name("delta-upload")) {
			Live.MainGpuWorkRecorded = true;
		}
		if (std::find(Result.Nodes.begin(), Result.Nodes.end(), name) == Result.Nodes.end()) {
			Result.Nodes.push_back(name);
		}
		State->Recorder.BeginPass(name);
		if (!Live.NodeProfileActive) {
			return;
		}
		Live.TimedName = name;
		Live.TimedCommand = recordedCommand != nullptr ? recordedCommand : Live.Command;
		Live.OpenedMark = State->PassMarksWanted() && timingSlot < VulkanTimestamps::SLOTS
							  ? State->Timestamps.Mark(Live.TimedCommand)
							  : VulkanTimestamps::MARKS;
		if (State->PassMarksWanted() && timingSlot < VulkanTimestamps::SLOTS &&
			Live.OpenedMark >= VulkanTimestamps::MARKS) {
			Live.DroppedNodeMarks++;
		}
	}

	bool ViewRecording::FinishCpuNode(const graph::RunContext &context) {

		ClosePass();
		if (std::find(Result.Nodes.begin(), Result.Nodes.end(), context.Name) == Result.Nodes.end()) {
			Result.Nodes.push_back(context.Name);
		}
		if (const auto found = Live.CpuNodeWall.find(context.Name.Id()); found != Live.CpuNodeWall.end())
			State->Recorder.AddNodeTime(found->second / 1000.0);
		return true;
	}

	bool ViewRecording::RecordWorldResidency(bool allowInstancePrefixes) {
		if (State == nullptr || Live.Command == nullptr) return false;

		Impl::SceneSlot &target = State->SlotAt(State->ActiveSlot);
		const bool uploadInstances =
			Prepared.HaveInstances && (State->ActiveInstanceWorld == nullptr ||
									   State->ActiveInstanceWorld->Instances.DirtyCount() > 0 ||
									   target.ResidentIndices.DirtyCount() > 0);
		const bool uploadSkinOffsets = Prepared.HaveInstances && target.SkinOffsetsDirty;
		const bool uploadJointWords = Prepared.HaveInstances && target.JointWordsDirty;
		if (!uploadInstances && !uploadSkinOffsets && !uploadJointWords) return true;

		ENGINE_PROFILE_CAT("record world residency", core::ProfileCategory::Render);
		Impl::InstanceWorld *const world = State->ActiveInstanceWorld;
		if (uploadInstances && world == nullptr) return false;
		const uint32_t dirtyRows = world != nullptr ? world->Instances.DirtyCount() : 0;
		const uint32_t prefixBytes =
			dirtyRows * static_cast<uint32_t>(InstanceResidency::PREFIX_RECORD_BYTES);
		const bool uploadPrefixes = dirtyRows > 0 && allowInstancePrefixes && State->Caps.HasCompute &&
									State->ParticleScatter != nullptr && world->Instances.PrefixesOnly() &&
									State->EnsureInstancePrefixCapacity(prefixBytes);
		if (dirtyRows > 0) {
			ENGINE_PROFILE_CAT("stage resident instances", core::ProfileCategory::Render);
			// arch-waiver delta-name: only rows written since the last upload are walked
			ENGINE_DELTA_ROWS("render.instances.rows.upload", dirtyRows, dirtyRows);
			void *mapped = SDL_MapGPUTransferBuffer(State->Device, State->InstanceTransfer, true);
			if (mapped == nullptr) {
				ENGINE_ERROR("resident instances: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
				return false;
			}
			const std::span<const GpuInstance> packed = world->Instances.PackedRows();
			if (uploadPrefixes) {
				auto *record = static_cast<uint32_t *>(mapped);
				for (const InstanceUploadRange &range : world->Instances.DirtyRanges()) {
					for (uint32_t slot = range.First; slot < range.First + range.Count; slot++) {
						*record++ = slot;
						std::memcpy(
							record, &packed[slot], InstanceResidency::PREFIX_WORDS * sizeof(uint32_t)
						);
						record += InstanceResidency::PREFIX_WORDS;
					}
				}
			} else {
				auto *rows = static_cast<GpuInstance *>(mapped);
				for (const InstanceUploadRange &range : world->Instances.DirtyRanges()) {
					std::memcpy(
						rows + range.First, packed.data() + range.First, range.Count * sizeof(GpuInstance)
					);
				}
			}
			SDL_UnmapGPUTransferBuffer(State->Device, State->InstanceTransfer);
		}
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Live.Command);
		if (copy == nullptr) {
			ENGINE_ERROR("upload world residency: SDL_BeginGPUCopyPass: {}", SDL_GetError());
			return false;
		}

		uint64_t uploadedBytes = 0;
		if (uploadInstances) {
			Impl::InstanceWorld *const world = State->ActiveInstanceWorld;
			if (world == nullptr) {
				SDL_EndGPUCopyPass(copy);
				return false;
			}
			if (uploadPrefixes) {
				const SDL_GPUTransferBufferLocation source{State->InstanceTransfer, 0};
				const SDL_GPUBufferRegion destination{State->InstancePrefixBuffer, 0, prefixBytes};
				gpu::UploadBuffer(copy, &source, &destination, true, "instance prefixes");
				uploadedBytes += prefixBytes;
				Count(RenderCounter::InstancesPrefixUploadBytes, prefixBytes);
				Count(RenderCounter::InstancesRowUploadOperations, 1);
			} else {
				for (const InstanceUploadRange &range : world->Instances.DirtyRanges()) {
					const uint32_t offset = range.First * static_cast<uint32_t>(sizeof(GpuInstance));
					const SDL_GPUTransferBufferLocation source{State->InstanceTransfer, offset};
					const SDL_GPUBufferRegion destination{
						State->InstanceBuffer,
						offset,
						range.Count * static_cast<uint32_t>(sizeof(GpuInstance)),
					};
					// Queue order protects unchanged resident rows. Cycling here would
					// select fresh storage and discard every row this partial copy omits.
					gpu::UploadBuffer(copy, &source, &destination, false, "instance rows");
					uploadedBytes += destination.size;
					Count(RenderCounter::InstancesFullUploadBytes, destination.size);
					Count(RenderCounter::InstancesRowUploadOperations, 1);
				}
			}

			for (const InstanceUploadRange &range : target.ResidentIndices.DirtyRanges()) {
				const uint32_t offset = range.First * static_cast<uint32_t>(sizeof(uint32_t));
				const SDL_GPUTransferBufferLocation source{State->InstanceIndexTransfer, offset};
				const SDL_GPUBufferRegion destination{
					State->InstanceIndexBuffer,
					offset,
					range.Count * static_cast<uint32_t>(sizeof(uint32_t)),
				};
				gpu::UploadBuffer(copy, &source, &destination, false, "instance indices");
				uploadedBytes += destination.size;
			}
		}

		if (uploadSkinOffsets) {
			const SDL_GPUTransferBufferLocation source{State->SkinOffsetTransfer, 0};
			const SDL_GPUBufferRegion destination{
				State->SkinOffsetBuffer,
				0,
				static_cast<uint32_t>(target.SkinOffsets.size() * sizeof(uint32_t)),
			};
			gpu::UploadBuffer(copy, &source, &destination, true, "skin offsets");
			uploadedBytes += destination.size;
		}

		if (uploadJointWords) {
			const SDL_GPUTransferBufferLocation source{State->JointTransfer, 0};
			const SDL_GPUBufferRegion destination{
				State->JointBuffer,
				0,
				static_cast<uint32_t>(target.JointWords.size() * sizeof(uint32_t)),
			};
			gpu::UploadBuffer(copy, &source, &destination, true, "joint words");
			uploadedBytes += destination.size;
		}

		SDL_EndGPUCopyPass(copy);
		Result.UploadedBytes += uploadedBytes;
		if (uploadPrefixes) {
			ENGINE_PROFILE_CAT("scatter instance prefixes", core::ProfileCategory::Render);
			SDL_GPUStorageBufferReadWriteBinding output{};
			output.buffer = State->InstanceBuffer;
			// The shared world pool retains every tail and every row omitted by this update.
			output.cycle = false;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Live.Command, nullptr, 0, &output, 1);
			if (pass == nullptr) {
				ENGINE_ERROR("instance prefixes: SDL_BeginGPUComputePass: {}", SDL_GetError());
				world->Instances.MarkAllDirty();
				return false;
			}
			SDL_BindGPUComputePipeline(pass, State->ParticleScatter);
			SDL_GPUBuffer *const reads[1] = {State->InstancePrefixBuffer};
			SDL_BindGPUComputeStorageBuffers(pass, 0, reads, 1);
			const uint32_t counts[4] = {
				dirtyRows,
				static_cast<uint32_t>(InstanceResidency::PREFIX_WORDS),
				world->Capacity,
				static_cast<uint32_t>(GPU_INSTANCE_WORDS)
			};
			SDL_PushGPUComputeUniformData(Live.Command, 0, counts, sizeof(counts));
			SDL_DispatchGPUCompute(pass, (dirtyRows + 63) / 64, 1, 1);
			SDL_EndGPUComputePass(pass);
			Live.MainGpuWorkRecorded = true;
			Result.ComputeDispatches++;
			Count(RenderCounter::InstancesPrefixDispatches, 1);
		}
		if (uploadInstances && State->ActiveInstanceWorld != nullptr &&
			State->ActiveInstanceWorld->Instances.DirtyCount() > 0) {
			State->TrackInstanceUpload(*State->ActiveInstanceWorld);
			State->ActiveInstanceWorld->Instances.AcknowledgeDirty();
		}
		if (uploadInstances && target.ResidentIndices.DirtyCount() > 0) {
			target.ResidentIndices.Acknowledge();
		}
		if (uploadSkinOffsets) target.SkinOffsetsDirty = false;
		if (uploadJointWords) target.JointWordsDirty = false;
		return true;
	}

	bool ViewRecording::RecordUploads(bool allowInstancePrefixes) {
		OverlayImage &overlay = *Input.Overlay;

		if (Live.UploadsRecorded) {
			return true;
		}
		if (!RecordWorldResidency(allowInstancePrefixes)) return false;

		const bool uploadOcclusion = Prepared.HaveInstances && State->OcclusionFrame.Active;
		const bool uploadLod = Prepared.HaveInstances && !State->LodFrame.Selections.empty();
		if (!uploadOcclusion && !uploadLod && !Prepared.UploadOverlay && Prepared.ParticleCount == 0 &&
			Prepared.RibbonCount == 0) {
			Live.UploadsRecorded = true;
			return true;
		}

		// **Past the early-out, so it names work rather than a null check.**
		// Multiple `SDL_UploadToGPUBuffer` calls and a transfer-buffer map all
		// live inside whichever graph node first needs them, so keep the whole
		// record phase visible rather than timing only overlay staging.
		ENGINE_PROFILE_CAT("record uploads", core::ProfileCategory::Render);

		OverlayImage::Region overlayRegion;
		if (Prepared.UploadOverlay) {
			ENGINE_PROFILE_CAT("stage overlay", core::ProfileCategory::Render);
			overlayRegion = State->OverlayUninitialised
								? OverlayImage::Region{0, 0, overlay.GetWidth(), overlay.GetHeight()}
								: overlay.UploadRegion();
			const auto rowBytes = static_cast<size_t>(overlayRegion.Width) * OverlayImage::BYTES_PER_PIXEL;
			void *mapped = SDL_MapGPUTransferBuffer(State->Device, State->OverlayTransfer, true);
			if (mapped == nullptr) {
				ENGINE_ERROR("upload overlay: SDL_MapGPUTransferBuffer: {}", SDL_GetError());
				return false;
			}

			auto *destination = static_cast<uint8_t *>(mapped);
			const uint8_t *pixels = overlay.GetPixels();
			const auto stride = static_cast<size_t>(overlay.GetWidth()) * OverlayImage::BYTES_PER_PIXEL;
			for (int row = 0; row < overlayRegion.Height; row++) {
				const size_t offset = static_cast<size_t>(overlayRegion.Y + row) * stride +
									  static_cast<size_t>(overlayRegion.X) * OverlayImage::BYTES_PER_PIXEL;
				std::memcpy(destination + static_cast<size_t>(row) * rowBytes, pixels + offset, rowBytes);
			}
			SDL_UnmapGPUTransferBuffer(State->Device, State->OverlayTransfer);
		}

		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Live.Command);
		if (copy == nullptr) {
			ENGINE_ERROR("upload instances: SDL_BeginGPUCopyPass: {}", SDL_GetError());
			return false;
		}

		uint64_t uploadedBytes = 0;
		if (uploadLod) {
			const LodPlan &lod = State->LodFrame;
			const LodTransferLayout layout = TransferLayoutOf(lod);
			const auto stage = [&](SDL_GPUBuffer *buffer, uint32_t sourceOffset, uint32_t bytes) {
				const SDL_GPUTransferBufferLocation source{State->Lod.Transfer, sourceOffset};
				const SDL_GPUBufferRegion destination{buffer, 0, bytes};
				gpu::UploadBuffer(copy, &source, &destination, true, "lod plan");
				uploadedBytes += bytes;
			};
			stage(
				State->Lod.Selections,
				layout.Selections,
				static_cast<uint32_t>(lod.Selections.size() * sizeof(GpuLodSelection))
			);
			stage(
				State->Lod.Clusters,
				layout.Clusters,
				static_cast<uint32_t>(lod.Clusters.size() * sizeof(GpuLodCluster))
			);
			stage(
				State->Lod.Instances,
				layout.Instances,
				static_cast<uint32_t>(lod.Instances.size() * sizeof(GpuInstance))
			);
			stage(
				State->Lod.Indices,
				layout.Indices,
				static_cast<uint32_t>(lod.Indices.size() * sizeof(uint32_t))
			);
			stage(
				State->Lod.SkinOffsets,
				layout.SkinOffsets,
				static_cast<uint32_t>(lod.SkinOffsets.size() * sizeof(uint32_t))
			);
			stage(
				State->Lod.Arguments,
				layout.Arguments,
				static_cast<uint32_t>(lod.Commands.size() * sizeof(SDL_GPUIndexedIndirectDrawCommand))
			);
		}

		// The occlusion plan's five buffers, in the order its staging wrote
		// them. Cycled like the instances: this copy is each buffer's first
		// touch of the frame, so a later view gets a fresh version while
		// the previous view's dispatches keep the one they bound. The cull
		// pass itself must *not* cycle `Counts` again - its atomics count
		// up from the zeros this copy delivers.
		if (uploadOcclusion) {
			const Impl::OcclusionPlan &occlusionPlan = State->OcclusionFrame;
			uint32_t offset = 0;
			const auto stage = [&](SDL_GPUBuffer *buffer, uint32_t bytes) {
				const SDL_GPUTransferBufferLocation source{State->Occlusion.Transfer, offset};
				const SDL_GPUBufferRegion destination{buffer, 0, bytes};
				gpu::UploadBuffer(copy, &source, &destination, true, "occlusion plan");
				offset += bytes;
				uploadedBytes += bytes;
			};
			stage(
				State->Occlusion.Arguments,
				occlusionPlan.ArgCount * 2 * static_cast<uint32_t>(sizeof(SDL_GPUIndexedIndirectDrawCommand))
			);
			stage(
				State->Occlusion.Candidates,
				occlusionPlan.CandidateCount * 2 * static_cast<uint32_t>(sizeof(glm::vec4))
			);
			stage(State->Occlusion.RunTable, occlusionPlan.RunCount * sizeof(uint32_t));
			stage(State->Occlusion.ArgRuns, occlusionPlan.ArgCount * sizeof(uint32_t));
			stage(State->Occlusion.Counts, occlusionPlan.RunCount * sizeof(uint32_t));
		}

		if (Prepared.RibbonCount > 0) uploadedBytes += State->UploadRibbons(copy, "ribbon vertices");

		// **No particle instance upload here.** The instance stream is not host
		// data that has to cross: `PrepareParticles` recorded changed block data
		// and `particle-step.comp` into this command before the graph passes.
		// Queue order makes this later draw see the generated rows.

		if (Prepared.UploadOverlay) {
			SDL_GPUTextureTransferInfo source{};
			source.transfer_buffer = State->OverlayTransfer;
			source.pixels_per_row = static_cast<uint32_t>(overlayRegion.Width);
			source.rows_per_layer = static_cast<uint32_t>(overlayRegion.Height);

			SDL_GPUTextureRegion destination{};
			destination.texture = State->OverlayTexture;
			destination.x = static_cast<uint32_t>(overlayRegion.X);
			destination.y = static_cast<uint32_t>(overlayRegion.Y);
			destination.w = static_cast<uint32_t>(overlayRegion.Width);
			destination.h = static_cast<uint32_t>(overlayRegion.Height);
			destination.d = 1;

			// Keep the texture allocation because a partial upload must preserve
			// every pixel outside the dirty rectangle.
			gpu::UploadTexture(
				copy,
				&source,
				&destination,
				false,
				static_cast<uint64_t>(overlayRegion.Width) * overlayRegion.Height *
					OverlayImage::BYTES_PER_PIXEL,
				"debug overlay"
			);
			uploadedBytes += static_cast<uint64_t>(overlayRegion.Width) * overlayRegion.Height *
							 OverlayImage::BYTES_PER_PIXEL;
		}

		SDL_EndGPUCopyPass(copy);
		// The copy is in the frame's main command buffer, before every draw that
		// reads it. This keeps a render batch one submission and makes the graph's
		// GPU timestamps measure the transfer rather than two adjacent marks in a
		// different command buffer. Resource cycling still gives each later view
		// a fresh target-local index stream.
		if (Prepared.UploadOverlay) {
			State->OverlayUninitialised = false;
			overlay.MarkUploaded();
		}
		Result.UploadedBytes += uploadedBytes;
		Live.UploadsRecorded = true;
		return true;
	}

	bool ViewRecording::RecordMeshResidency(bool allowInstancePrefixes) {
		if (State == nullptr || Live.Command == nullptr) return false;
		if (!State->MeshResidencyRecorded) {
			if (!State->Meshes.Record(Live.Command)) return false;
			State->MeshResidencyRecorded = true;
		}
		return RecordWorldResidency(allowInstancePrefixes);
	}

	LightingUniforms ViewRecording::LightingFrom(
		const scene::WorldLighting &worldLighting,
		const scene::Viewer &viewer,
		float surfaceMode,
		float imageOpacity
	) const {

		LightingUniforms lighting;
		lighting.Direction = glm::vec4{
			worldLighting.Direction.X,
			worldLighting.Direction.Y,
			worldLighting.Direction.Z,
			0.0f,
		};
		lighting.Ambient = glm::vec4{
			worldLighting.Ambient.R,
			worldLighting.Ambient.G,
			worldLighting.Ambient.B,
			1.0f,
		};
		lighting.Direct = glm::vec4{
			worldLighting.Direct.R,
			worldLighting.Direct.G,
			worldLighting.Direct.B,
			1.0f,
		};
		lighting.Flags = glm::vec4{
			Prepared.HaveShadow ? 1.0f : 0.0f,
			1.0f / static_cast<float>(SHADOW_RESOLUTION),
			surfaceMode,
			imageOpacity,
		};
		lighting.OutdoorAmbient = glm::vec4{
			worldLighting.OutdoorAmbient.R,
			worldLighting.OutdoorAmbient.G,
			worldLighting.OutdoorAmbient.B,
			1.0f,
		};
		// Forward and blended surfaces blend toward the same working-space fog
		// as the deferred pass, so a far pane fogs to the authored display colour.
		lighting.FogColour = glm::vec4{
			WorkingFromDisplay(worldLighting.FogColor.R),
			WorkingFromDisplay(worldLighting.FogColor.G),
			WorkingFromDisplay(worldLighting.FogColor.B),
			1.0f,
		};
		lighting.Fog = glm::vec4{
			FogRangeOf(worldLighting.FogStart, worldLighting.FogEnd, worldLighting.HazeDistance, viewer.Back),
			0.0f,
			0.0f
		};
		lighting.Eye = glm::vec4{viewer.Position.X, viewer.Position.Y, viewer.Position.Z, 0.0f};
		lighting.RenderFeatures = glm::uvec4{
			SupportedRenderFeatures(State->Caps),
			scene::ApplyRenderFeaturePolicy(scene::ALL_RENDER_FEATURES, worldLighting.RenderFeatures),
			Prepared.DrawCamera.RenderFeatures.Enable & scene::ALL_RENDER_FEATURES,
			Prepared.DrawCamera.RenderFeatures.Disable & scene::ALL_RENDER_FEATURES,
		};
		const auto &environment = worldLighting.EnvironmentState;
		if (CloudCastsShadow(environment) && GraphEnabled(core::Name("weather-shadow-map"))) {
			// A later world producer may publish the map after these view controls were built.
			lighting.CloudShadow.Receiver.w = -1;
			const auto generation = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
			if (generation != nullptr)
				if (const auto *cloudShadow = generation->Shadows.LightingFor(Live.Command))
					lighting.CloudShadow = *cloudShadow;
		}
		return lighting;
	}

	LightingUniforms
	ViewRecording::LightingAt(const scene::Viewer &viewer, float surfaceMode, float imageOpacity) const {
		return LightingFrom(Prepared.CurrentLighting, viewer, surfaceMode, imageOpacity);
	}

	ShadowBinding ViewRecording::ShadowBindings() const {

		return ShadowBinding{
			State->ShadowTexture != nullptr ? State->ShadowTexture : State->FallbackTexture,
			State->ShadowSampler != nullptr ? State->ShadowSampler : State->SurfaceSampler,
		};
	}

	SDL_GPURenderPass *ViewRecording::OpenScenePass(
		SDL_GPUTexture *colour,
		SDL_GPUTexture *depth,
		TargetFormats formats,
		bool cycle,
		const SDL_GPUViewport *viewport,
		const LightUniforms &passLights,
		const SDL_FColor *clearColour,
		WorldColourTarget target,
		bool storeDepth,
		bool loadColour,
		bool loadDepth
	) {

		SDL_GPUColorTargetInfo colourInfo{};
		colourInfo.texture = colour;
		colourInfo.clear_color = clearColour != nullptr ? *clearColour
														: SDL_FColor{
															  State->FogColour.r,
															  State->FogColour.g,
															  State->FogColour.b,
															  1.0f,
														  };
		colourInfo.load_op = loadColour ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
		colourInfo.store_op = SDL_GPU_STOREOP_STORE;
		colourInfo.cycle = cycle;

		SDL_GPUDepthStencilTargetInfo depthInfo{};
		depthInfo.texture = depth;
		depthInfo.clear_depth = SceneDepth::EMPTY;
		depthInfo.load_op = loadDepth ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_CLEAR;
		depthInfo.store_op = storeDepth ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
		depthInfo.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		depthInfo.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		depthInfo.cycle = cycle;

		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &colourInfo, 1, &depthInfo);

		if (viewport != nullptr) {
			SDL_SetGPUViewport(pass, viewport);

			const SDL_Rect scissor{
				static_cast<int>(viewport->x),
				static_cast<int>(viewport->y),
				static_cast<int>(viewport->w),
				static_cast<int>(viewport->h)
			};
			SDL_SetGPUScissor(pass, &scissor);
		}

		PrimeScenePass(pass, passLights, target, formats);
		return pass;
	}

	void ViewRecording::PrimeScenePass(
		SDL_GPURenderPass *pass,
		const LightUniforms &passLights,
		WorldColourTarget target,
		TargetFormats formats
	) {

		// **The light set, pushed once for the whole pass.** Uniform state
		// on a command buffer persists until it is replaced, so one push
		// before the draws serves every one of them - which is the whole
		// reason this is a second buffer rather than fields on the per-draw
		// `LightingUniforms`.
		SDL_PushGPUFragmentUniformData(Live.Command, 1, &passLights, sizeof(passLights));

		// **The beams, beside the lights and for the same reason.** Which
		// holes carry a shadow is a fact about the frame, so it is pushed
		// once per pass rather than per draw - and it is pushed even when
		// there are none, because a stale block from a previous frame would
		// shadow through a hole that is no longer there.
		SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
		const bool hdr = target == WorldColourTarget::Hdr;
		State->BindPipeline(
			pass,
			hdr ? State->HdrOpaquePipeline : State->OpaquePipeline,
			hdr ? Impl::PipelineFamily::HdrOpaque : Impl::PipelineFamily::Opaque,
			formats
		);

		State->BindInstanceBuffers(pass);

		const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
		SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
	}

	namespace {
		// Where the ground grid fades from, and how far it must reach. A picture with
		// parallel rays has no near and far on the ground, so the grid fades from the
		// middle of the picture and reaches past its corners.
		std::pair<core::Vector3, float>
		GridFade(const glm::mat4 &viewProjection, const core::CFrame &camera) {
			if (viewProjection[0][3] != 0.0f || viewProjection[1][3] != 0.0f || viewProjection[2][3] != 0.0f)
				return {camera.Position, 0.0f};
			const glm::mat4 inverse = glm::inverse(viewProjection);
			const auto ground = [&](float x, float y) {
				const glm::vec4 from = inverse * glm::vec4(x, y, 0.0f, 1.0f);
				const glm::vec4 along = inverse[2];
				const float step = std::abs(along.y) > 1e-6f ? -from.y / along.y : 0.0f;
				return core::Vector3{from.x + along.x * step, 0.0f, from.z + along.z * step};
			};
			const core::Vector3 centre = ground(0.0f, 0.0f);
			const float corner = std::max(
				(ground(1.0f, 1.0f) - centre).Magnitude(), (ground(1.0f, -1.0f) - centre).Magnitude()
			);
			return {centre, corner * 2.0f};
		}
	}

	bool ViewRecording::ComposeGroundGrid(
		core::Name name, const Impl::NamedTexture &source, const Impl::NamedTexture &target
	) {
		if (!source.IsValid() || !target.IsValid() || source.Texture == target.Texture ||
			source.Width != target.Width || source.Height != target.Height ||
			target.Width != Prepared.SceneWidth || target.Height != Prepared.SceneHeight)
			return false;
		// Normalized attachments clamp source colour and blend factors before
		// blending. Keep their hardware path for authored values outside 0..1.
		if (!HoldsLight(source.Format) || !HoldsLight(target.Format)) return false;
		const TargetPipeline &pipeline = State->HdrGridCompositePipeline;
		if (pipeline == nullptr || !State->EnsureSurfaceSampler()) return false;
		const auto &grid = Input.Source->Grid;
		if (!grid.Enabled || grid.Strength == 0.0f) return false;
		GridUniforms uniforms;
		uniforms.ViewProjection = PassClip::OfScene(Prepared.Matrices.ViewProjection);
		uniforms.InverseViewProjection = PassUnclip::OfScene(Prepared.Matrices.ViewProjection);
		const auto [centre, reach] = GridFade(Prepared.Matrices.ViewProjection, Input.VisibilityCameraFrame);
		uniforms.Eye = {centre.X, centre.Y, centre.Z, 0};
		uniforms.Params = {grid.Step, grid.Major, std::max(grid.Reach, reach), grid.Strength};
		uniforms.Offset = {grid.Offset.X, grid.Offset.Z, 0, 0};
		uniforms.Colour = {grid.Colour.R, grid.Colour.G, grid.Colour.B, grid.Alpha};
		uniforms.AxisX = {grid.AxisX.R, grid.AxisX.G, grid.AxisX.B, grid.AxisAlpha};
		uniforms.AxisZ = {grid.AxisZ.R, grid.AxisZ.G, grid.AxisZ.B, grid.AxisAlpha};
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{source.Texture, State->SurfaceSampler},
		};
		EnterNamedPass(name);
		SDL_GPUColorTargetInfo attachment{};
		attachment.texture = target.Texture;
		attachment.load_op = SDL_GPU_LOADOP_DONT_CARE;
		attachment.store_op = SDL_GPU_STOREOP_STORE;
		attachment.cycle = State->CyclesTargets();
		auto *pass = SDL_BeginGPURenderPass(Live.Command, &attachment, 1, nullptr);
		if (pass == nullptr) return false;
		State->Graphics.Bind(pass, pipeline, PackTargetFormats(target.Format));
		SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(bindings.size()));
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		const SDL_GPUViewport viewport{
			0, 0, static_cast<float>(target.Width), static_cast<float>(target.Height), 0, 1
		};
		const SDL_Rect scissor{0, 0, static_cast<int>(target.Width), static_cast<int>(target.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		State->ActivePipeline = {};
		Count(RenderCounter::GridCompositeCommands, 1);
		Count(RenderCounter::TransparentRasterPasses, 1);
		Count(RenderCounter::GridCompositePixels, uint64_t(target.Width) * target.Height);
		const uint64_t colourBytes =
			SDL_CalculateGPUTextureFormatSize(target.Format, target.Width, target.Height, 1);
		// Logical input payload, not a measurement of device memory traffic.
		Count(RenderCounter::GridCompositeInputBytes, colourBytes);
		Count(RenderCounter::GridCompositeWriteBytes, colourBytes);
		return true;
	}

	void ViewRecording::DrawGroundGrid(
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const core::CFrame &cameraFrame,
		WorldColourTarget target,
		TargetFormats formats
	) {
		const auto &grid = Input.Source->Grid;
		if (!grid.Enabled || grid.Strength == 0.0f) return;
		const TargetPipeline &pipeline =
			target == WorldColourTarget::Hdr ? State->HdrGridPipeline : State->GridPipeline;
		if (pipeline == nullptr) return;
		ENGINE_PROFILE_CAT("ground grid", core::ProfileCategory::Render);
		GridUniforms uniforms;
		uniforms.ViewProjection = PassClip::OfScene(viewProjection);
		uniforms.InverseViewProjection = PassUnclip::OfScene(viewProjection);
		const auto [centre, reach] = GridFade(viewProjection, cameraFrame);
		uniforms.Eye = {centre.X, centre.Y, centre.Z, 0};
		uniforms.Params = {grid.Step, grid.Major, std::max(grid.Reach, reach), grid.Strength};
		uniforms.Offset = {grid.Offset.X, grid.Offset.Z, 0, 0};
		uniforms.Colour = {grid.Colour.R, grid.Colour.G, grid.Colour.B, grid.Alpha};
		uniforms.AxisX = {grid.AxisX.R, grid.AxisX.G, grid.AxisX.B, grid.AxisAlpha};
		uniforms.AxisZ = {grid.AxisZ.R, grid.AxisZ.G, grid.AxisZ.B, grid.AxisAlpha};
		State->Graphics.Bind(pass, pipeline, formats);
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		++Result.DrawCalls;
		// Fullscreen state must not become the pipeline DrawSlots restores after a material variant.
		State->ActivePipeline = {};
	}

	void ViewRecording::DrawWorldInto(
		SDL_GPURenderPass *pass, const LightingUniforms &plainLighting, uint32_t filter
	) {

		if (Prepared.SceneReflected > 0) {
			const ShadowBinding shadow = ShadowBindings();
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				0,
				Prepared.SceneReflected,
				&plainLighting,
				shadow.Texture,
				shadow.Sampler,
				nullptr,
				State->SurfaceSampler,
				filter,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::Secondary,
				Prepared.Pipeline->Name
			);
		}
	}

	void ViewRecording::Fullscreen(
		core::Name name,
		const TargetPipeline &pipeline,
		const Impl::NamedTexture &target,
		std::span<const SDL_GPUTextureSamplerBinding> bindings,
		const PbrUniforms *passUniforms,
		const LightUniforms *passLights,
		SDL_FColor clear,
		const void *rawUniforms,
		size_t rawUniformBytes,
		const BeamUniforms *passBeams,
		SDL_GPUBuffer *fragmentStorage,
		const WeatherShadowLightingUniforms *weatherShadows,
		float depth
	) {

		EnterNamedPass(name);
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.clear_color = clear;
		colour.load_op = SDL_GPU_LOADOP_CLEAR;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		colour.cycle = State->CyclesTargets();
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		State->Graphics.Bind(pass, pipeline, PackTargetFormats(target.Format));
		if (fragmentStorage != nullptr) SDL_BindGPUFragmentStorageBuffers(pass, 0, &fragmentStorage, 1);
		if (!bindings.empty()) {
			SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(bindings.size()));
		}
		if (rawUniforms != nullptr && rawUniformBytes > 0) {
			SDL_PushGPUFragmentUniformData(
				Live.Command, 0, rawUniforms, static_cast<uint32_t>(rawUniformBytes)
			);
		} else if (passUniforms != nullptr) {
			SDL_PushGPUFragmentUniformData(Live.Command, 0, passUniforms, sizeof(*passUniforms));
		}
		if (passLights != nullptr) {
			SDL_PushGPUFragmentUniformData(Live.Command, 1, passLights, sizeof(*passLights));
		}
		if (passBeams != nullptr) {
			SDL_PushGPUFragmentUniformData(Live.Command, 2, passBeams, sizeof(*passBeams));
		}
		if (weatherShadows != nullptr) {
			SDL_PushGPUFragmentUniformData(Live.Command, 3, weatherShadows, sizeof(*weatherShadows));
		}
		const SDL_GPUViewport viewport{
			0.0f, 0.0f, static_cast<float>(target.Width), static_cast<float>(target.Height), depth, 1.0f
		};
		const SDL_Rect scissor{0, 0, static_cast<int>(target.Width), static_cast<int>(target.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls++;
	}

	Renderer::Impl::NamedTexture ViewRecording::FixedTexture(core::Name resource, size_t slot) const {
		static const core::Name WEATHER_CLOUD_HISTORY("weather-cloud-history");
		static const core::Name WEATHER_DEPTH_HISTORY("weather-depth-history");
		if (resource == WEATHER_CLOUD_HISTORY || resource == WEATHER_DEPTH_HISTORY) {
			for (const auto &target : State->WeatherTemporalTargets) {
				if (target.Slot != slot || target.World != Input.World || !target.History.Ready ||
					(Prepared.Pipeline && target.Pipeline != Prepared.Pipeline->Name))
					continue;
				return {
					resource == WEATHER_CLOUD_HISTORY ? target.History.Clouds : target.History.Depth,
					target.History.Width,
					target.History.Height,
					SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
				};
			}
			return {};
		}

		Impl::NamedTexture texture;
		const Impl::ResourceRole role = State->RoleFor(resource);
		if (role == Impl::ResourceRole::PreviousFrame) {
			if (slot < State->SceneSlots.size()) {
				const Impl::SceneSlot &history = State->SceneSlots[slot];
				return Impl::NamedTexture{
					history.HistoryReady ? history.History : nullptr,
					history.HistoryWidth,
					history.HistoryHeight,
					State->ColourFormat(),
				};
			}
			return texture;
		}
		if (role == Impl::ResourceRole::Scene) {
			if (slot == Input.TargetSlot) {
				return Impl::NamedTexture{
					Prepared.ViewTarget, Prepared.OutputWidth, Prepared.OutputHeight, State->ColourFormat()
				};
			}
			if (slot < State->SceneSlots.size()) {
				const Impl::SceneSlot &scene = State->SceneSlots[slot];
				return Impl::NamedTexture{
					scene.Texture, scene.DrawnWidth, scene.DrawnHeight, State->ColourFormat()
				};
			}
			return texture;
		}
		if (role == Impl::ResourceRole::Depth) {
			if (slot == Input.TargetSlot) {
				return Impl::NamedTexture{
					Live.DepthTarget.texture, Prepared.SceneWidth, Prepared.SceneHeight, Live.DepthFormat
				};
			}
			if (slot < State->SceneSlots.size()) {
				return State->SceneSlots[slot].Depth;
			}
			return texture;
		}
		if (role == Impl::ResourceRole::Shadow) {
			return Impl::NamedTexture{
				State->ShadowTexture,
				SHADOW_RESOLUTION,
				SHADOW_RESOLUTION,
				State->ShadowFormat,
			};
		}
		if (role == Impl::ResourceRole::LocalShadows) return State->LocalShadowAtlas;
		if (const Impl::SurfaceBank *bank = State->FindSurfaces(slot);
			role == Impl::ResourceRole::Surface && bank != nullptr) {
			const Impl::SurfaceSlotState &surface = bank->Surfaces[0];
			return Impl::NamedTexture{
				surface.Ready ? surface.Texture : nullptr,
				surface.Width,
				surface.Height,
				bank->Format,
			};
		}
		if (slot >= State->PbrSlots.size()) {
			return texture;
		}
		const Impl::PbrSlot &slotPbr = State->PbrSlots[slot];
		if (const Impl::NamedTexture *image = slotPbr.Image(role)) return *image;
		return texture;
	}

	Renderer::Impl::NamedTexture ViewRecording::ResourceTexture(
		graph::ResourceId resource, size_t selectedSlot, bool make, SDL_GPUCommandBuffer *readCommand
	) {
		SDL_GPUTexture *const swapchain = Live.Swapchain;

		SDL_GPUCommandBuffer *const selectedCommand = readCommand != nullptr ? readCommand : Live.Command;
		const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
		if (desc == nullptr) {
			return Impl::NamedTexture{};
		}
		if (selectedSlot == Input.TargetSlot && resource.Value <= Live.ForwardedTextures.size()) {
			auto &forwarded = Live.ForwardedTextures[resource.Value - 1];
			if (make)
				forwarded = {};
			else if (forwarded.IsValid())
				return forwarded;
		} else if (!make && selectedSlot < State->SceneSlots.size()) {
			const auto forwarded =
				State->ForwardedTexture(*Prepared.Pipeline, desc->Name, selectedSlot, selectedCommand);
			if (forwarded.IsValid()) return forwarded;
		}
		Impl::NamedTexture fixed = FixedTexture(desc->Name, selectedSlot);
		if (fixed.IsValid()) {
			return fixed;
		}
		const graph::NodeScope scope = State->ResourceScope(*Prepared.Pipeline, resource);
		const uint64_t owner = GraphHistoryOwner(scope, selectedSlot, Input.World);
		if (GraphHistoryReadNeedsValidation(*desc, make)) {
			const Impl::NamedTexture current = State->FindCurrentGraphHistoryWrite(
				*Prepared.Pipeline, selectedCommand, desc->Name, scope, owner
			);
			const GraphHistoryReadSource source = SelectGraphHistoryRead(current.IsValid(), Prepared.Damage);
			if (source == GraphHistoryReadSource::CurrentProducer) {
				return current;
			}
			if (source == GraphHistoryReadSource::Unavailable) {
				return {};
			}
			return State->FindGraphHistoryForRead(
				*Prepared.Pipeline,
				desc->Name,
				scope,
				owner,
				GraphHistorySignature(
					Prepared.ContentSignature,
					Prepared.OutputMatrices,
					Prepared.OutputWidth,
					Prepared.OutputHeight
				)
			);
		}
		if (desc->External) {
			if (desc->Name == core::Name("window")) {
				return Impl::NamedTexture{swapchain, Prepared.Width, Prepared.Height, State->ColourFormat()};
			}
			if (!make) {
				return State->FindGraphTarget(*Prepared.Pipeline, desc->Name, scope, owner);
			}
		}

		if (make) {
			if (scope == graph::NodeScope::World) {
				State->GraphResources.WorldNames[owner] = Input.Source->WorldName;
			}
			// Graph images ultimately feed this view's output target. Using the
			// Studio swapchain here makes an offscreen interface draw in one
			// coordinate space while its pixel scissors are applied in another.
			const glm::uvec2 whole = Prepared.ExtentFor(*desc);
			return State->EnsureGraphTarget(*Prepared.Pipeline, resource, owner, whole.x, whole.y);
		}
		return State->FindGraphTarget(*Prepared.Pipeline, desc->Name, scope, owner);
	}

	bool ViewRecording::WritesLight(
		std::span<const graph::ResourceId> writes, const Impl::NamedTexture &target
	) const {
		return HoldsLight(target.Format) && !writes.empty() &&
			   !Prepared.Pipeline->Images[writes.front().Value - 1].Encoded;
	}

	SDL_GPUBuffer *ViewRecording::ResourceBuffer(
		graph::ResourceId resource, size_t selectedSlot, bool make, uint64_t actualBytes
	) {
		const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
		if (desc == nullptr || desc->Kind != graph::ResourceKind::Buffer) return nullptr;
		const graph::NodeScope scope = State->ResourceScope(*Prepared.Pipeline, resource);
		const uint64_t owner = GraphHistoryOwner(scope, selectedSlot, Input.World);
		if (make && scope == graph::NodeScope::World) {
			State->GraphResources.WorldNames[owner] = Input.Source->WorldName;
		}
		const glm::uvec2 whole = Prepared.ExtentFor(*desc);
		return make ? State->EnsureGraphBuffer(
						  *Prepared.Pipeline, resource, owner, whole.x, whole.y, actualBytes
					  )
					: State->FindGraphBuffer(*Prepared.Pipeline, desc->Name, scope, owner);
	}

	size_t ViewRecording::GraphTextureSlot(const graph::RunContext &context) const {
		const graph::Node *node = Prepared.Pipeline->Graph.Find(context.Node);
		const bool selectsView = context.View == graph::RunContext::WHOLE_FRAME && node != nullptr &&
								 node->Parameter(core::Name("view")) != nullptr;
		return selectsView ? node->Integer(core::Name("view"), 0) : Input.TargetSlot;
	}

	void ViewRecording::InvalidateBackgroundTexture(SDL_GPUTexture *texture, core::Name writerKind) {
		if (texture == nullptr) return;
		if (Prepared.Pbr != nullptr && texture == Prepared.Pbr->Normal.Texture)
			Live.EmptyGBufferNormals = false;
		if (texture == Live.EmptyHardwareDepth) Live.EmptyHardwareDepth = nullptr;
		if (texture == Live.FarLinearDepth) Live.FarLinearDepth = nullptr;
		if (texture == Live.OpaqueSkyTexture) Live.OpaqueSkyTexture = nullptr;
		if (texture == Live.BlackSkyLit) Live.BlackSkyLit = nullptr;
		if (texture == Live.ClearedInterfaceTexture) Live.ClearedInterfaceTexture = nullptr;
		for (auto &environment : State->Environments) {
			if (texture == environment.SkyTarget && writerKind != core::Name("skybox-compute"))
				environment.Sky = {};
			if (texture == environment.CloudTarget && writerKind != core::Name("clouds-compute"))
				environment.Cloud = {};
		}
	}

	Renderer::Impl::NamedTexture ViewRecording::GraphTexture(
		graph::ResourceId resource,
		const graph::RunContext &context,
		bool make,
		SDL_GPUCommandBuffer *readCommand
	) {
		const auto texture = ResourceTexture(resource, GraphTextureSlot(context), make, readCommand);
		if (make) {
			const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
			InvalidateBackgroundTexture(texture.Texture, node != nullptr ? node->Kind : core::Name{});
		}
		return texture;
	}

	void ViewRecording::StageHistoryWrites(const graph::RunContext &context, SDL_GPUCommandBuffer *command) {
		// Any history producer recorded in the main buffer is a dependency boundary:
		// a separate command submitted first could otherwise read unqueued pixels.
		if (command == Live.Command) Live.MainGpuWorkRecorded = true;
		for (const graph::ResourceId resource : context.Writes) {
			const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
			if (desc == nullptr || desc->Lifetime != graph::ResourceLifetime::History) {
				continue;
			}
			const graph::NodeScope scope = State->ResourceScope(*Prepared.Pipeline, resource);
			State->StageGraphHistoryWrite(
				*Prepared.Pipeline,
				command,
				desc->Name,
				scope,
				GraphHistoryOwner(scope, GraphTextureSlot(context), Input.World),
				GraphHistorySignature(
					Prepared.ContentSignature,
					Prepared.OutputMatrices,
					Prepared.OutputWidth,
					Prepared.OutputHeight
				)
			);
		}
	}

	SDL_GPUBuffer *ViewRecording::GraphBuffer(
		graph::ResourceId resource, const graph::RunContext &context, bool make, uint64_t actualBytes
	) {
		return ResourceBuffer(resource, GraphTextureSlot(context), make, actualBytes);
	}

	bool ViewRecording::IsSceneDepth(const graph::ResourceDesc &desc, const Impl::NamedTexture &image) const {
		return image.IsValid() && desc.Kind == graph::ResourceKind::Depth &&
			   image.Texture != State->ShadowTexture && image.Texture != State->LocalShadowAtlas.Texture;
	}

	Renderer::Impl::NamedTexture
	ViewRecording::AuthorDepth(const Impl::NamedTexture &depth, size_t index, SDL_GPUCommandBuffer *command) {
		constexpr SDL_GPUTextureFormat FORMAT = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		// All of the image and not only the picture in it, so that a place in one is the same
		// place in the other.
		const Impl::NamedTexture &own =
			Prepared.Offscreen ? State->SlotAt(Input.TargetSlot).Depth : State->WindowDepth;
		const Impl::NamedTexture &whole = own.Texture == depth.Texture ? own : depth;
		auto &images = Prepared.Pbr->AuthorDepths;
		if (images.size() <= index) images.resize(index + 1);
		Impl::NamedTexture &image = images[index];
		if (!State->EnsureFullscreen(
				State->AuthorDepthPipeline, "author-depth.frag", 1, 0, std::array{FORMAT}
			) ||
			!State->EnsureNodeImage(image, whole.Width, whole.Height, FORMAT))
			return {};
		SDL_GPUColorTargetInfo colour{};
		colour.texture = image.Texture;
		colour.load_op = SDL_GPU_LOADOP_DONT_CARE;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		// The node before may have been given the same image.
		colour.cycle = true;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &colour, 1, nullptr);
		if (pass == nullptr) return {};
		State->Graphics.Bind(pass, State->AuthorDepthPipeline, PackTargetFormats(FORMAT));
		const SDL_GPUTextureSamplerBinding binding{depth.Texture, State->Textures.PixelSampler()};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		return {image.Texture, depth.Width, depth.Height, FORMAT};
	}

	std::vector<SDL_GPUTextureSamplerBinding>
	ViewRecording::TextureBindings(const graph::RunContext &context, SDL_GPUCommandBuffer *readCommand) {

		std::vector<SDL_GPUTextureSamplerBinding> bindings;
		size_t depths = 0;
		for (const graph::ResourceId resource : context.Reads) {
			const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
			if (desc == nullptr || desc->Kind == graph::ResourceKind::Buffer ||
				desc->Kind == graph::ResourceKind::Camera || desc->Kind == graph::ResourceKind::Entities) {
				continue;
			}
			if (State->SurfaceSampler == nullptr && !State->EnsureSurfaceSampler()) {
				bindings.clear();
				return bindings;
			}
			Impl::NamedTexture source = GraphTexture(resource, context, false, readCommand);
			if (IsSceneDepth(*desc, source))
				source = AuthorDepth(source, depths++, readCommand != nullptr ? readCommand : Live.Command);
			bindings.push_back(
				SDL_GPUTextureSamplerBinding{
					source.IsValid() ? source.Texture : State->FallbackTexture,
					State->SurfaceSampler,
				}
			);
		}
		return bindings;
	}

	namespace {
		void SetImageTargetArea(SDL_GPURenderPass *pass, const ViewRecording::Impl::NamedTexture &target) {
			// A scene target keeps a larger backing texture while a panel shrinks.
			// Fullscreen triangles must cover the logical image or they stretch it
			// across that stale allocation until the shrink threshold reallocates.
			const SDL_GPUViewport viewport{
				0.0f,
				0.0f,
				static_cast<float>(target.Width),
				static_cast<float>(target.Height),
				0.0f,
				1.0f,
			};
			const SDL_Rect scissor{0, 0, static_cast<int>(target.Width), static_cast<int>(target.Height)};
			SDL_SetGPUViewport(pass, &viewport);
			SDL_SetGPUScissor(pass, &scissor);
		}
	}

	Renderer::Impl::NamedTexture ViewRecording::ReadPort(const graph::RunContext &context, core::Name port) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr) return {};
		const auto found = std::find(node->ReadPorts.begin(), node->ReadPorts.end(), port);
		return found == node->ReadPorts.end()
				   ? Impl::NamedTexture{}
				   : GraphTexture(context.Reads[found - node->ReadPorts.begin()], context, false);
	}

	bool ViewRecording::DrawsOverInput(core::Name kind) {
		static const core::Name HIGHLIGHTS("highlights");
		static const core::Name REFLECTIONS("screen-space-reflections");
		static const core::Name PASSES("authored-passes");
		static const core::Name WATER("water-surface");
		static const core::Name UNDERWATER("water-underwater");
		static const core::Name DECALS("decals");
		static const core::Name BOUNCED("bounced-light");
		return kind == HIGHLIGHTS || kind == REFLECTIONS || kind == BOUNCED || kind == PASSES ||
			   kind == WATER || kind == UNDERWATER || kind == DECALS;
	}

	scene::PassStage ViewRecording::StageOf(const graph::Node &node) {
		const std::string *stage = node.Parameter(core::Name("stage"));
		return stage != nullptr && *stage == "transparent" ? scene::PassStage::Transparent
														   : scene::PassStage::Lighting;
	}

	bool ViewRecording::OverpaintIdle(const graph::Node &node) {
		static const core::Name REFLECTIONS("screen-space-reflections");
		static const core::Name PASSES("authored-passes");
		static const core::Name WATER("water-surface");
		static const core::Name UNDERWATER("water-underwater");
		static const core::Name FOLIAGE("foliage");
		if (node.Kind == FOLIAGE)
			return State->Foliage == nullptr || !State->Foliage->Draws(FoliageEye::Camera);
		static const core::Name TERRAIN("terrain");
		if (node.Kind == TERRAIN)
			return State->Terrain == nullptr || !State->Terrain->Draws(TerrainEye::Camera);
		static const core::Name IMPOSTORS("impostors");
		if (node.Kind == IMPOSTORS) return ImpostorsIdle();
		static const core::Name PARTICLE_MESHES("particle-meshes");
		if (node.Kind == PARTICLE_MESHES)
			return Prepared.ParticleCount == 0 || !State->HasMeshParticles(false);
		static const core::Name DECALS("decals");
		if (!DrawsOverInput(node.Kind)) return false;
		if (node.Kind == PASSES) {
			if (Prepared.Refuses(scene::RenderFeature::PostProcessing)) return true;
			const scene::PassStage stage = StageOf(node);
			const auto &lighting = Prepared.CurrentLighting;
			const size_t count = std::min(lighting.PassCount, lighting.Passes.size());
			return std::none_of(
					   lighting.Passes.begin(),
					   lighting.Passes.begin() + static_cast<std::ptrdiff_t>(count),
					   [&](const scene::ResolvedPass &pass) { return pass.Stage == stage; }
				   ) ||
				   (stage == scene::PassStage::Lighting && OverEmptyScene(node));
		}
		if (node.Kind == REFLECTIONS)
			return Prepared.Refuses(scene::RenderFeature::Reflections) ||
				   State->ScreenSpaceReflections == scene::ScreenSpaceReflectionsQuality::Off ||
				   !State->Caps.HasCompute || OverEmptyScene(node);
		static const core::Name BOUNCED("bounced-light");
		if (node.Kind == BOUNCED) return BouncedLightIdle() || OverEmptyScene(node);
		if (node.Kind == WATER) return !WaterInSight();
		if (node.Kind == UNDERWATER) return !EyeInWater();
		if (node.Kind == DECALS) return !Live.Activity.Decals || OverEmptyScene(node);
		return !Live.Activity.Highlights;
	}

	bool ViewRecording::OverEmptyScene(const graph::Node &node) {
		// `decals` takes the hardware depth as well, and names the linear one apart.
		auto depth = std::find(node.ReadPorts.begin(), node.ReadPorts.end(), core::Name("linear-depth"));
		if (depth == node.ReadPorts.end())
			depth = std::find(node.ReadPorts.begin(), node.ReadPorts.end(), core::Name("depth"));
		return Live.FarLinearDepth != nullptr && depth != node.ReadPorts.end() &&
			   ResourceTexture(node.Reads[depth - node.ReadPorts.begin()], Input.TargetSlot, false).Texture ==
				   Live.FarLinearDepth;
	}

	bool ViewRecording::IdentityWriterInactive(core::Name kind) const {
		// Interned once: `ForwardImage` asks this for every node after each
		// inactive one, and a name built from text is a registry lookup.
		static const core::Name SKY("sky");
		static const core::Name WEATHER_RECONSTRUCT("weather-reconstruct");
		static const core::Name FOG("fog");
		static const core::Name SHADER_LENSES("shader-lenses");
		static const core::Name WORMHOLES("wormholes");
		static const core::Name DOF("dof");
		static const core::Name GOD_RAYS("god-rays");
		static const core::Name MIRROR_OVERLAY("mirror-overlay");
		static const core::Name TRANSPARENT("transparent");
		// A sky node can read an authored environment different from the first sky.
		if (kind == SKY) return false;
		if (kind == WEATHER_RECONSTRUCT)
			return !VisibleWeatherMedium(Prepared.CurrentLighting.EnvironmentState);
		if (kind == FOG) return !Live.Activity.Fog;
		if (kind == SHADER_LENSES) return Prepared.LensGroupCount == 0;
		if (kind == WORMHOLES) return Prepared.CurrentLighting.WormholeCount == 0;
		if (kind == DOF) return !Live.Activity.DepthOfField;
		if (kind == GOD_RAYS) return !Live.Activity.GodRays;
		if (kind == MIRROR_OVERLAY) return !Live.Activity.MirrorOverlay;
		if (kind == TRANSPARENT) return !Live.Activity.Transparent;
		return false;
	}

	bool ViewRecording::ForwardImage(
		const graph::RunContext &context, graph::ResourceId source, graph::ResourceId target
	) {
		const auto contract = std::find_if(
			Prepared.Pipeline->Identities.begin(),
			Prepared.Pipeline->Identities.end(),
			[&](const auto &candidate) {
				return candidate.Node == context.Node && candidate.Source == source &&
					   candidate.Target == target;
			}
		);
		if (contract == Prepared.Pipeline->Identities.end() ||
			GraphTextureSlot(context) != Input.TargetSlot || target.Value > Live.ForwardedTextures.size())
			return false;
		const auto image = GraphTexture(source, context, false);
		if (!image.IsValid()) return false;
		const auto *desc = Prepared.Pipeline->Graph.FindResourceDesc(target);
		uint32_t width = 0, height = 0;
		const glm::uvec2 whole = Prepared.ExtentFor(*desc);
		desc->Resolve(whole.x, whole.y, width, height);
		const SDL_GPUTextureFormat declared = DeviceFormat(desc->Format, State->DepthFormat);
		if (image.Width != width || image.Height != height ||
			(image.Format != declared && !(HoldsLight(image.Format) && HoldsLight(declared))))
			return false;

		const auto fixedOutput = FixedTexture(desc->Name, Input.TargetSlot);
		if (fixedOutput.IsValid() && fixedOutput.Texture != image.Texture) {
			const auto aliasesOutput = [&](graph::ResourceId read) {
				const auto *input = Prepared.Pipeline->Graph.FindResourceDesc(read);
				return input && FixedTexture(input->Name, Input.TargetSlot).Texture == fixedOutput.Texture;
			};
			// Fog shares Lit with deferred lighting. Later branches and inspection
			// observe that fixed publication even when they name the earlier output.
			if (detail::IdentityAliasReadAfter(
					Prepared.Pipeline->Graph,
					Prepared.Pipeline->Compiled.PerView,
					context.Node,
					target,
					aliasesOutput
				) ||
				detail::IdentityAliasReadAfter(
					Prepared.Pipeline->Graph, Prepared.Pipeline->Compiled.Final, {}, target, aliasesOutput
				) ||
				(State->Inspected.IsValid() && State->Inspected != desc->Name &&
				 (State->InspectedSlot == Renderer::ANY_VIEWPORT ||
				  State->InspectedSlot == Input.TargetSlot) &&
				 FixedTexture(State->Inspected, Input.TargetSlot).Texture == fixedOutput.Texture))
				return false;
		}

		// Fixed PBR roles may share a texture even though the graph ids differ.
		// Follow inactive identity outputs so intervening weather cannot hide a
		// later writer consuming this binding unchanged.
		bool after = false;
		bool outputRewritten = false;
		auto binding = target;
		for (const auto id : Prepared.Pipeline->Compiled.PerView) {
			if (id == context.Node) {
				after = true;
				continue;
			}
			const auto *node = Prepared.Pipeline->Graph.Find(id);
			if (!node) continue;
			if (!after || OverpaintIdle(*node)) continue;
			const auto next = std::find_if(
				Prepared.Pipeline->Identities.begin(),
				Prepared.Pipeline->Identities.end(),
				[&](const auto &identity) { return identity.Node == id && identity.Source == binding; }
			);
			const bool sameBinding = !outputRewritten && IdentityWriterInactive(node->Kind) &&
									 next != Prepared.Pipeline->Identities.end();
			for (const auto written : node->Writes) {
				const auto *output = Prepared.Pipeline->Graph.FindResourceDesc(written);
				if ((!sameBinding || written != next->Target) && output &&
					FixedTexture(output->Name, Input.TargetSlot).Texture == image.Texture)
					return false;
			}
			if (sameBinding)
				binding = next->Target;
			else
				outputRewritten |=
					std::find(node->Writes.begin(), node->Writes.end(), binding) != node->Writes.end();
		}
		for (const auto id : Prepared.Pipeline->Compiled.Final) {
			const auto *node = Prepared.Pipeline->Graph.Find(id);
			if (!node) continue;
			for (const auto written : node->Writes) {
				const auto *output = Prepared.Pipeline->Graph.FindResourceDesc(written);
				if (output && FixedTexture(output->Name, Input.TargetSlot).Texture == image.Texture)
					return false;
			}
		}
		Live.ForwardedTextures[target.Value - 1] = image;
		Count(RenderCounter::IdentityForwardOutputs, 1);
		return true;
	}

	bool ViewRecording::PublishIdentity(
		const graph::RunContext &context, graph::ResourceId source, graph::ResourceId target
	) {
		if (ForwardImage(context, source, target)) return true;
		const auto input = GraphTexture(source, context, false);
		const auto output = GraphTexture(target, context, true);
		if (!input.IsValid() || !output.IsValid()) return false;
		bool published = false;
		if (input.Format == output.Format) {
			if (input.Width == output.Width && input.Height == output.Height)
				published = CopyImage(context.Name, input, output);
			else {
				EnterNamedPass(context.Name);
				SDL_GPUBlitInfo blit{};
				blit.source.texture = input.Texture;
				blit.source.w = input.Width;
				blit.source.h = input.Height;
				blit.destination.texture = output.Texture;
				blit.destination.w = output.Width;
				blit.destination.h = output.Height;
				blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
				blit.filter = SDL_GPU_FILTER_NEAREST;
				blit.cycle = State->CyclesTargets();
				SDL_BlitGPUTexture(Live.Command, &blit);
				Count(RenderCounter::IdentityBlitCommands, 1);
				published = true;
			}
		} else if (!HoldsDepth(output.Format)) {
			EnterNamedPass(context.Name);
			published = DrawImage(input, output, SDL_GPU_LOADOP_CLEAR);
		}
		if (published) {
			auto history = context;
			history.Writes = std::span<const graph::ResourceId>(&target, 1);
			StageHistoryWrites(history, Live.Command);
		}
		return published;
	}

	bool ViewRecording::CopyImage(
		core::Name name, const Impl::NamedTexture &source, const Impl::NamedTexture &target
	) {
		if (!source.IsValid() || !target.IsValid() || source.Format != target.Format ||
			source.Width != target.Width || source.Height != target.Height)
			return false;
		if (source.Texture == target.Texture) return true;
		EnterNamedPass(name);
		auto *copy = SDL_BeginGPUCopyPass(Live.Command);
		if (copy == nullptr) return false;
		SDL_GPUTextureLocation from{}, to{};
		from.texture = source.Texture;
		to.texture = target.Texture;
		SDL_CopyGPUTextureToTexture(copy, &from, &to, target.Width, target.Height, 1, State->CyclesTargets());
		SDL_EndGPUCopyPass(copy);
		Count(RenderCounter::IdentityCopyCommands, 1);
		Count(RenderCounter::IdentityCopyBytes, target.Bytes());
		return true;
	}

	bool ViewRecording::ClearImage(core::Name name, const Impl::NamedTexture &target, SDL_FColor colour) {
		if (!target.IsValid()) return false;
		EnterNamedPass(name);
		SDL_GPUColorTargetInfo attachment{};
		attachment.texture = target.Texture;
		attachment.clear_color = colour;
		attachment.load_op = SDL_GPU_LOADOP_CLEAR;
		attachment.store_op = SDL_GPU_STOREOP_STORE;
		attachment.cycle = State->CyclesTargets();
		auto *pass = SDL_BeginGPURenderPass(Live.Command, &attachment, 1, nullptr);
		if (pass == nullptr) return false;
		SDL_EndGPURenderPass(pass);
		Count(RenderCounter::ColourClearCommands, 1);
		Count(RenderCounter::ColourClearBytes, target.Bytes());
		return true;
	}

	bool ViewRecording::DrawImage(
		const Impl::NamedTexture &source,
		const Impl::NamedTexture &target,
		SDL_GPULoadOp load,
		bool reverseSpectrum,
		float depthShare
	) {

		if (!source.IsValid() || !target.IsValid()) {
			return false;
		}
		if (!State->EnsureSurfaceSampler()) return false;
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
		colour.load_op = load;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		colour.cycle = load == SDL_GPU_LOADOP_CLEAR && State->CyclesTargets();
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		if (pass == nullptr) return false;
		State->BindPipeline(
			pass, State->ImagePipeline, Impl::PipelineFamily::Other, PackTargetFormats(target.Format)
		);
		SetImageTargetArea(pass, target);
		const SDL_GPUTextureSamplerBinding binding{source.Texture, State->SurfaceSampler};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		const ImageUniformMode mode = ImageMode(HoldsOneChannel(source.Format), reverseSpectrum, depthShare);
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &mode, sizeof(mode));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls++;
		return true;
	}

	bool ViewRecording::DrawOverlayImage(
		SDL_GPUTexture *source, const Impl::NamedTexture &target, SDL_GPULoadOp load
	) {

		if (source == nullptr || !target.IsValid()) {
			return false;
		}
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.load_op = load;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		State->BindPipeline(
			pass, State->OverlayPipeline, Impl::PipelineFamily::Other, PackTargetFormats(target.Format)
		);
		SetImageTargetArea(pass, target);
		const SDL_GPUTextureSamplerBinding binding{source, State->OverlaySampler};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls++;
		return true;
	}

	void ViewRecording::ClearOcclusion(AmbientOcclusionSourceState sourceState, bool enabled) {
		Impl::PbrSlot &pbr = *Prepared.Pbr;

		SDL_GPUColorTargetInfo clearAo{};
		clearAo.texture = pbr.Occlusion.Texture;
		clearAo.clear_color = SDL_FColor{1.0f, 1.0f, 1.0f, 1.0f};
		clearAo.load_op = SDL_GPU_LOADOP_CLEAR;
		clearAo.store_op = SDL_GPU_STOREOP_STORE;
		clearAo.cycle = State->CyclesTargets();
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &clearAo, 1, nullptr);
		SDL_EndGPURenderPass(pass);
		Count(RenderCounter::OcclusionClearCommands, 1);
		Count(RenderCounter::OcclusionClearBytes, pbr.Occlusion.Bytes());

		pbr.OcclusionProvenance = {
			.SourceState = sourceState,
			.ProducerFrame = sourceState == AmbientOcclusionSourceState::ClearedDisabled ||
									 sourceState == AmbientOcclusionSourceState::ClearedNoPass
								 ? std::optional<uint64_t>(State->FrameCounter)
								 : std::nullopt,
			.Enabled = enabled,
			.SampleCount = sourceState == AmbientOcclusionSourceState::ClearedDisabled
							   ? std::optional<uint32_t>(SSAO_SAMPLE_COUNT)
							   : std::nullopt,
			.RadiusWorldUnits = sourceState == AmbientOcclusionSourceState::ClearedDisabled
									? std::optional<float>(SSAO_RADIUS_WORLD_UNITS)
									: std::nullopt,
			.Denoiser = sourceState == AmbientOcclusionSourceState::ClearedDisabled
							? std::optional<AmbientOcclusionDenoiser>(AmbientOcclusionDenoiser::None)
							: std::nullopt,
			.TemporalHistory = sourceState == AmbientOcclusionSourceState::ClearedDisabled
								   ? std::optional<AmbientOcclusionTemporalHistory>(
										 AmbientOcclusionTemporalHistory::Disabled
									 )
								   : std::nullopt,
			.BackgroundValue = 1.0f,
			.BackgroundClassification = AmbientOcclusionBackgroundClassification::Unavailable
		};
	}
}

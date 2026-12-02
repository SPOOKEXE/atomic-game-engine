// What a scene pass is, wherever it is opened - and the rest of the operations
// every node family shares.
//
// **These were lambdas inside `Renderer::RenderView`, which is the whole reason
// the passes had to live there too.** A handler that needed `openScenePass` had
// to be written in the same function as it. As member functions they are
// callable from any of the node families, and the families are separate
// translation units, which is what took the module off one compile.
//
// The three capture passes stay separate on purpose - a mirror reflects its
// viewer through one plane and a hole carries it onto a second pane, and the
// two panes read their pictures back by different lookups. What was never a
// difference between them is how a scene pass is *opened* and what the world's
// own draws look like once it is, and those were written out twice side by side
// before v0.15, so every bug in one was available to the other.

#include "DisplayColour.hpp"
#include "SsaoSettings.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/GraphHistory.hpp"
#include "weather/WeatherFallback.hpp"
#include "weather/WeatherShadows.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace engine::render {

	bool ViewRecording::AdmitSurfaceCapture(uint32_t width, uint32_t height, uint32_t depth) {
		if (Request.Source == nullptr || !Request.Source->SurfaceBudget) {
			return true;
		}
		const auto &budget = *Request.Source->SurfaceBudget;
		const uint64_t pixels = uint64_t(width) * height;
		if (depth > budget.Depth || SurfacePixelsUsed > budget.Pixels ||
			pixels > budget.Pixels - SurfacePixelsUsed) {
			Result.SurfaceBudgetExceeded = true;
			return false;
		}
		SurfacePixelsUsed += pixels;
		return true;
	}

	const graph::Node *ViewRecording::GraphNode(core::Name kind) const {
		const Impl::InstalledPipeline *const selectedPipeline = Pipeline;
		return selectedPipeline->NodeLookup.Enabled(selectedPipeline->Graph, kind);
	}

	bool ViewRecording::GraphEnabled(core::Name kind) const {
		return GraphNode(kind) != nullptr;
	}

	const graph::ScheduledNode *ViewRecording::ScheduledFor(graph::NodeId id) const {
		const Impl::InstalledPipeline *const selectedPipeline = Pipeline;

		for (const graph::ExecutionWave &wave : selectedPipeline->Schedule.Waves) {
			for (const graph::ScheduledNode &scheduled : wave.Nodes) {
				if (scheduled.Node == id) {
					return &scheduled;
				}
			}
		}
		return nullptr;
	}

	bool ViewRecording::ReserveSpatialDepth() {
		const View &view = *Request.Source;
		if (!view.CaptureSpatialDepth || !view.SpatialStoreIdentity || !view.SpatialSnapshotSequence ||
			!State->SpatialRendererIdentity || !State->NextSpatialFrame || !SceneWidth || !SceneHeight ||
			SpatialDepth.Frame)
			return false;
		const size_t viewport = Request.TargetSlot;
		auto &slot = State->SlotAt(viewport);
		if (!slot.SpatialDepth)
			slot.SpatialDepth =
				std::make_unique<SpatialDepthFrames>(State->SpatialDepthMemory, State->SpatialDepthReads);
		auto *frames = slot.SpatialDepth.get();
		const SpatialDepthFrameKey key{
			State->SpatialRendererIdentity, view.SpatialStoreIdentity, viewport, State->NextSpatialFrame++
		};
		if (!frames->AcceptsDomain(key)) {
			if (!frames->CancelAll()) return false;
			frames->Reap(State->Device);
			if (!frames->Shutdown(State->Device)) return false;
		}
		if (!frames->Reserve(State->Device, key, SceneWidth, SceneHeight)) return false;
		SpatialDepthFrameInfo info;
		info.Key = key;
		info.SnapshotSequence = view.SpatialSnapshotSequence;
		info.ViewProjection = Matrices.ViewProjection;
		info.CameraFrame = Request.CameraFrame;
		info.GeometryFrame = Request.VisibilityCameraFrame;
		info.Width = SceneWidth;
		info.Height = SceneHeight;
		if (!frames->SetInfo(key, info)) {
			(void)frames->Abort(State->Device, key);
			return false;
		}
		try {
			State->GraphResources.StagedSpatialDepths.push_back({viewport, key, false});
		} catch (...) {
			(void)frames->Abort(State->Device, key);
			throw;
		}
		SpatialDepth = key;
		SpatialDepthProjection = info;
		return true;
	}

	bool ViewRecording::RecordSpatialDepth(SDL_GPUTexture *source) {
		if (!SpatialDepth.Frame || Request.TargetSlot >= State->SceneSlots.size()) return false;
		auto &slot = State->SceneSlots[Request.TargetSlot];
		SpatialDepthRecorded = slot.SpatialDepth && slot.SpatialDepth->Record(Command, SpatialDepth, source);
		return SpatialDepthRecorded;
	}

	void ViewRecording::EndIncompleteView() {
		Impl *const State = this->State;
		SDL_GPUCommandBuffer *const command = Command;

		if (State->BatchActive) {
			// The batch owner settles downloads and visibility with its outcome.
			State->BatchFailed = true;
		} else {
			const bool submitted = SDL_SubmitGPUCommandBuffer(command);
			if (submitted) {
				State->CommitPendingGraphHistoryWrites(command);
				State->ClearSubmittedGraphHistoryWrites();
			} else {
				State->DiscardPendingGraphHistoryWrites(command);
				State->ClearSubmittedGraphHistoryWrites();
			}
			State->CompleteResidentUploads(submitted);
			// The submission has no fence here; retain these reservations until teardown.
			State->QuarantineSpatialDepths();
			State->DropDownloads();
			State->VisibilityWorking.Invalidate();
			State->VisibilityCompleted = {};
		}
	}

	bool ViewRecording::ProfileEnabled(const graph::RunContext &context) const {
		const graph::Node *node = Pipeline != nullptr ? Pipeline->Graph.Find(context.Node) : nullptr;
		const std::string *profile = node != nullptr ? node->Parameter(core::Name("profile")) : nullptr;
		return profile == nullptr || *profile != "false";
	}

	void ViewRecording::BeginNodeProfile(const graph::RunContext &) {
		ClosePass();
		NodeProfileActive = true;
		DroppedNodeMarks = 0;
	}

	size_t ViewRecording::EndNodeProfile(const graph::RunContext &) {
		ClosePass();
		NodeProfileActive = false;
		return DroppedNodeMarks;
	}

	void ViewRecording::ClosePass() {
		Impl *const State = this->State;
		core::Name &timedName = TimedName;
		const uint32_t timingSlot = TimingSlot;
		SDL_GPUCommandBuffer *const timedCommand = TimedCommand;
		const uint32_t openedMark = OpenedMark;
		const auto openedWall = OpenedWall;

		if (!timedName.IsValid()) {
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		State->WallTimings[timedName.Id()] +=
			std::chrono::duration<double, std::micro>(now - openedWall).count();
		if (State->ProfileTier == ProfilingTier::Full && timingSlot < VulkanTimestamps::SLOTS) {
			const uint32_t closedMark = State->Timestamps.Mark(timedCommand);
			if (openedMark < VulkanTimestamps::MARKS && closedMark < VulkanTimestamps::MARKS) {
				State->PendingMarks[timingSlot].push_back({timedName, openedMark, closedMark});
			}
			if (closedMark >= VulkanTimestamps::MARKS) {
				DroppedNodeMarks++;
			}
		}
		timedName = {};
	}

	void ViewRecording::EnterNamedPass(core::Name name, SDL_GPUCommandBuffer *recordedCommand) {
		Impl *const State = this->State;
		FrameResult &result = Result;
		const Impl::InstalledPipeline *const selectedPipeline = Pipeline;
		SDL_GPUCommandBuffer *const command = Command;
		core::Name &timedName = TimedName;
		const uint32_t timingSlot = TimingSlot;
		SDL_GPUCommandBuffer *&timedCommand = TimedCommand;
		uint32_t &openedMark = OpenedMark;
		auto &openedWall = OpenedWall;
		bool &mainGpuWorkRecorded = MainGpuWorkRecorded;

		ClosePass();
		const graph::Node *node = nullptr;
		const graph::ScheduledNode *scheduled = nullptr;
		for (const graph::ExecutionWave &wave : selectedPipeline->Schedule.Waves) {
			for (const graph::ScheduledNode &candidate : wave.Nodes) {
				const graph::Node *candidateNode = selectedPipeline->Graph.Find(candidate.Node);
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
			mainGpuWorkRecorded = true;
		}
		if (std::find(result.Nodes.begin(), result.Nodes.end(), name) == result.Nodes.end()) {
			result.Nodes.push_back(name);
		}
		if (!NodeProfileActive) {
			return;
		}
		timedName = name;
		timedCommand = recordedCommand != nullptr ? recordedCommand : command;
		openedWall = std::chrono::steady_clock::now();
		openedMark = State->ProfileTier == ProfilingTier::Full && timingSlot < VulkanTimestamps::SLOTS
						 ? State->Timestamps.Mark(timedCommand)
						 : VulkanTimestamps::MARKS;
		if (State->ProfileTier == ProfilingTier::Full && timingSlot < VulkanTimestamps::SLOTS &&
			openedMark >= VulkanTimestamps::MARKS) {
			DroppedNodeMarks++;
		}
	}

	bool ViewRecording::FinishCpuNode(const graph::RunContext &context) {
		Impl *const State = this->State;
		FrameResult &result = Result;
		const auto &cpuNodeWall = CpuNodeWall;

		ClosePass();
		if (std::find(result.Nodes.begin(), result.Nodes.end(), context.Name) == result.Nodes.end()) {
			result.Nodes.push_back(context.Name);
		}
		if (State->ProfileTier != ProfilingTier::Off && ProfileEnabled(context)) {
			const auto found = cpuNodeWall.find(context.Name.Id());
			if (found != cpuNodeWall.end()) {
				State->WallTimings[context.Name.Id()] += found->second;
			}
		}
		return true;
	}

	bool ViewRecording::RecordWorldResidency(bool allowInstancePrefixes) {
		Impl *const State = this->State;
		FrameResult &result = Result;
		if (State == nullptr || Command == nullptr) return false;

		Impl::SceneSlot &target = State->SlotAt(State->ActiveSlot);
		const bool uploadInstances =
			HaveInstances && (State->ActiveInstanceWorld == nullptr ||
							  State->ActiveInstanceWorld->Instances.DirtyCount() > 0 ||
							  target.ResidentIndices.DirtyCount() > 0);
		const bool uploadSkinOffsets = HaveInstances && target.SkinOffsetsDirty;
		const bool uploadJointWords = HaveInstances && target.JointWordsDirty;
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
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Command);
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
				SDL_UploadToGPUBuffer(copy, &source, &destination, true);
				uploadedBytes += prefixBytes;
				core::Metrics::Count("render.instances.prefix_upload_bytes", prefixBytes);
				core::Metrics::Count("render.instances.row_upload_operations", 1);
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
					SDL_UploadToGPUBuffer(copy, &source, &destination, false);
					uploadedBytes += destination.size;
					core::Metrics::Count("render.instances.full_upload_bytes", destination.size);
					core::Metrics::Count("render.instances.row_upload_operations", 1);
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
				SDL_UploadToGPUBuffer(copy, &source, &destination, false);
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
			SDL_UploadToGPUBuffer(copy, &source, &destination, true);
			uploadedBytes += destination.size;
		}

		if (uploadJointWords) {
			const SDL_GPUTransferBufferLocation source{State->JointTransfer, 0};
			const SDL_GPUBufferRegion destination{
				State->JointBuffer,
				0,
				static_cast<uint32_t>(target.JointWords.size() * sizeof(uint32_t)),
			};
			SDL_UploadToGPUBuffer(copy, &source, &destination, true);
			uploadedBytes += destination.size;
		}

		SDL_EndGPUCopyPass(copy);
		result.UploadedBytes += uploadedBytes;
		if (uploadPrefixes) {
			ENGINE_PROFILE_CAT("scatter instance prefixes", core::ProfileCategory::Render);
			SDL_GPUStorageBufferReadWriteBinding output{};
			output.buffer = State->InstanceBuffer;
			// The shared world pool retains every tail and every row omitted by this update.
			output.cycle = false;
			SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Command, nullptr, 0, &output, 1);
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
			SDL_PushGPUComputeUniformData(Command, 0, counts, sizeof(counts));
			SDL_DispatchGPUCompute(pass, (dirtyRows + 63) / 64, 1, 1);
			SDL_EndGPUComputePass(pass);
			MainGpuWorkRecorded = true;
			result.ComputeDispatches++;
			core::Metrics::Count("render.instances.prefix_dispatches", 1);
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
		Impl *const State = this->State;
		FrameResult &result = Result;
		OverlayImage &overlay = *Request.Overlay;
		const bool haveInstances = HaveInstances;
		const bool uploadOverlay = UploadOverlay;
		const uint32_t particleCount = ParticleCount;
		const uint32_t ribbonCount = RibbonCount;
		bool &uploadsRecorded = UploadsRecorded;

		if (uploadsRecorded) {
			return true;
		}
		if (!RecordWorldResidency(allowInstancePrefixes)) return false;

		const bool uploadOcclusion = haveInstances && State->OcclusionFrame.Active;
		const bool uploadLod = haveInstances && !State->LodFrame.Selections.empty();
		if (!uploadOcclusion && !uploadLod && !uploadOverlay && particleCount == 0 && ribbonCount == 0) {
			uploadsRecorded = true;
			return true;
		}

		// **Past the early-out, so it names work rather than a null check.**
		// Multiple `SDL_UploadToGPUBuffer` calls and a transfer-buffer map all
		// live inside whichever graph node first needs them, so keep the whole
		// record phase visible rather than timing only overlay staging.
		ENGINE_PROFILE_CAT("record uploads", core::ProfileCategory::Render);

		OverlayImage::Region overlayRegion;
		if (uploadOverlay) {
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

		SDL_GPUCommandBuffer *const uploadCommand = Command;
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(uploadCommand);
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
				SDL_UploadToGPUBuffer(copy, &source, &destination, true);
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
				SDL_UploadToGPUBuffer(copy, &source, &destination, true);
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

		if (ribbonCount > 0) {
			const SDL_GPUTransferBufferLocation source{State->RibbonTransfer, 0};
			const SDL_GPUBufferRegion destination{
				State->RibbonBuffer,
				0,
				ribbonCount * static_cast<uint32_t>(sizeof(effects::RibbonVertex)),
			};
			SDL_UploadToGPUBuffer(copy, &source, &destination, true);
			uploadedBytes += destination.size;
		}

		// **No particle instance upload here.** The instance stream is not host
		// data that has to cross: `PrepareParticles` recorded changed block data
		// and `particle-step.comp` into this command before the graph passes.
		// Queue order makes this later draw see the generated rows.

		if (uploadOverlay) {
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
			SDL_UploadToGPUTexture(copy, &source, &destination, false);
			uploadedBytes += static_cast<uint64_t>(overlayRegion.Width) * overlayRegion.Height *
							 OverlayImage::BYTES_PER_PIXEL;
		}

		SDL_EndGPUCopyPass(copy);
		// The copy is in the frame's main command buffer, before every draw that
		// reads it. This keeps a render batch one submission and makes the graph's
		// GPU timestamps measure the transfer rather than two adjacent marks in a
		// different command buffer. Resource cycling still gives each later view
		// a fresh target-local index stream.
		if (uploadOverlay) {
			State->OverlayUninitialised = false;
			overlay.MarkUploaded();
		}
		result.UploadedBytes += uploadedBytes;
		uploadsRecorded = true;
		return true;
	}

	bool ViewRecording::RecordMeshResidency(bool allowInstancePrefixes) {
		if (State == nullptr || Command == nullptr) return false;
		if (!State->MeshResidencyRecorded) {
			if (!State->Meshes.Record(Command)) return false;
			State->MeshResidencyRecorded = true;
		}
		return RecordWorldResidency(allowInstancePrefixes);
	}

	LightingUniforms ViewRecording::LightingFrom(
		const scene::WorldLighting &worldLighting,
		const core::Vector3 &eye,
		float surfaceMode,
		float imageOpacity
	) const {
		const bool haveShadow = HaveShadow;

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
			haveShadow ? 1.0f : 0.0f,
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
		lighting.Fog = glm::vec4{worldLighting.FogStart, worldLighting.FogEnd, 0.0f, 0.0f};
		lighting.Eye = glm::vec4{eye.X, eye.Y, eye.Z, 0.0f};
		lighting.RenderFeatures = glm::uvec4{
			SupportedRenderFeatures(State->Caps),
			scene::ApplyRenderFeaturePolicy(scene::ALL_RENDER_FEATURES, worldLighting.RenderFeatures),
			DrawCamera.RenderFeatures.Enable & scene::ALL_RENDER_FEATURES,
			DrawCamera.RenderFeatures.Disable & scene::ALL_RENDER_FEATURES,
		};
		const auto &environment = worldLighting.EnvironmentState;
		if (environment.HasWeatherCompute && environment.Weather.Enabled &&
			environment.Weather.ShadowsEnabled && GraphEnabled(core::Name("weather-shadow-map"))) {
			// A later world producer may publish the map after these view controls were built.
			lighting.CloudShadow.Receiver.w = -1;
			const auto generation = State->WeatherFieldOf(Request.World, Pipeline->Name);
			if (generation != nullptr)
				if (const auto *cloudShadow = generation->Shadows.LightingFor(Command))
					lighting.CloudShadow = *cloudShadow;
		}
		return lighting;
	}

	LightingUniforms
	ViewRecording::LightingAt(const core::Vector3 &eye, float surfaceMode, float imageOpacity) const {
		return LightingFrom(CurrentLighting, eye, surfaceMode, imageOpacity);
	}

	ShadowBinding ViewRecording::ShadowBindings() const {
		Impl *const State = this->State;

		return ShadowBinding{
			State->ShadowTexture != nullptr ? State->ShadowTexture : State->FallbackTexture,
			State->ShadowSampler != nullptr ? State->ShadowSampler : State->SurfaceSampler,
		};
	}

	ShadowBinding ViewRecording::CaptureShadowBindings() const {
		if (!CaptureShadowSplit || State->CaptureShadowTexture == nullptr) return ShadowBindings();
		return ShadowBinding{
			State->CaptureShadowTexture,
			State->ShadowSampler != nullptr ? State->ShadowSampler : State->SurfaceSampler,
		};
	}

	SDL_GPURenderPass *ViewRecording::OpenScenePass(
		SDL_GPUTexture *colour,
		SDL_GPUTexture *depth,
		bool cycle,
		const SDL_GPUViewport *viewport,
		const LightUniforms &passLights,
		const SDL_FColor *clearColour,
		WorldColourTarget target,
		bool storeDepth
	) {
		Impl *const State = this->State;
		SDL_GPUCommandBuffer *const command = Command;

		SDL_GPUColorTargetInfo colourInfo{};
		colourInfo.texture = colour;
		colourInfo.clear_color = clearColour != nullptr ? *clearColour
														: SDL_FColor{
															  State->FogColour.r,
															  State->FogColour.g,
															  State->FogColour.b,
															  1.0f,
														  };
		colourInfo.load_op = SDL_GPU_LOADOP_CLEAR;
		colourInfo.store_op = SDL_GPU_STOREOP_STORE;
		colourInfo.cycle = cycle;

		SDL_GPUDepthStencilTargetInfo depthInfo{};
		depthInfo.texture = depth;
		depthInfo.clear_depth = 1.0f;
		depthInfo.load_op = SDL_GPU_LOADOP_CLEAR;
		depthInfo.store_op = storeDepth ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
		depthInfo.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		depthInfo.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		depthInfo.cycle = cycle;

		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &colourInfo, 1, &depthInfo);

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

		// **The light set, pushed once for the whole pass.** Uniform state
		// on a command buffer persists until it is replaced, so one push
		// before the draws serves every one of them - which is the whole
		// reason this is a second buffer rather than fields on the per-draw
		// `LightingUniforms`.
		SDL_PushGPUFragmentUniformData(command, 1, &passLights, sizeof(passLights));

		// **The beams, beside the lights and for the same reason.** Which
		// holes carry a shadow is a fact about the frame, so it is pushed
		// once per pass rather than per draw - and it is pushed even when
		// there are none, because a stale block from a previous frame would
		// shadow through a hole that is no longer there.
		SDL_PushGPUFragmentUniformData(command, 2, &State->Beams, sizeof(State->Beams));
		State->BindPipeline(
			pass,
			target == WorldColourTarget::Hdr ? State->HdrOpaquePipeline : State->OpaquePipeline,
			target == WorldColourTarget::Hdr ? Impl::PipelineFamily::HdrOpaque : Impl::PipelineFamily::Opaque
		);

		State->BindInstanceBuffers(pass);

		const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
		SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

		return pass;
	}

	bool ViewRecording::ComposeGroundGrid(
		core::Name name, const Impl::NamedTexture &source, const Impl::NamedTexture &target
	) {
		if (!source.IsValid() || !target.IsValid() || source.Texture == target.Texture ||
			source.Format != target.Format || source.Width != target.Width ||
			source.Height != target.Height || target.Width != SceneWidth || target.Height != SceneHeight ||
			DepthTarget.texture == nullptr || DepthTarget.texture == source.Texture ||
			DepthTarget.texture == target.Texture)
			return false;
		// UNORM depth quantizes the written fragment depth before the hardware
		// comparison. Keep that path until an equally precise manual test exists.
		if (State->DepthFormat != SDL_GPU_TEXTUREFORMAT_D32_FLOAT) return false;
		uint32_t depthWidth = State->DepthWidth;
		uint32_t depthHeight = State->DepthHeight;
		SDL_GPUTexture *depth = State->DepthTexture;
		if (Offscreen) {
			if (Request.TargetSlot >= State->SceneSlots.size()) return false;
			const auto &slot = State->SceneSlots[Request.TargetSlot];
			depthWidth = slot.DepthWidth;
			depthHeight = slot.DepthHeight;
			depth = slot.Depth;
		}
		if (depth != DepthTarget.texture || depthWidth < target.Width || depthHeight < target.Height)
			return false;
		// Normalized attachments clamp source colour and blend factors before
		// blending. Keep their hardware path for authored values outside 0..1.
		if (target.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT) return false;
		auto *pipeline = State->HdrGridCompositePipeline;
		if (pipeline == nullptr || !State->EnsureSurfaceSampler()) return false;
		const auto &grid = Request.Source->Grid;
		if (!grid.Enabled || grid.Strength == 0.0f) return false;
		GridUniforms uniforms;
		uniforms.ViewProjection = Matrices.ViewProjection;
		uniforms.InverseViewProjection = glm::inverse(Matrices.ViewProjection);
		const auto &eye = Request.VisibilityCameraFrame.Position;
		uniforms.Eye = {eye.X, eye.Y, eye.Z, 0};
		uniforms.Params = {grid.Step, grid.Major, grid.Reach, grid.Strength};
		uniforms.Offset = {grid.Offset.X, grid.Offset.Z, 0, 0};
		uniforms.Colour = {grid.Colour.R, grid.Colour.G, grid.Colour.B, grid.Alpha};
		uniforms.AxisX = {grid.AxisX.R, grid.AxisX.G, grid.AxisX.B, grid.AxisAlpha};
		uniforms.AxisZ = {grid.AxisZ.R, grid.AxisZ.G, grid.AxisZ.B, grid.AxisAlpha};
		const std::array bindings{
			SDL_GPUTextureSamplerBinding{source.Texture, State->SurfaceSampler},
			SDL_GPUTextureSamplerBinding{DepthTarget.texture, State->SurfaceSampler},
		};
		EnterNamedPass(name);
		SDL_GPUColorTargetInfo attachment{};
		attachment.texture = target.Texture;
		attachment.load_op = SDL_GPU_LOADOP_DONT_CARE;
		attachment.store_op = SDL_GPU_STOREOP_STORE;
		attachment.cycle = true;
		auto *pass = SDL_BeginGPURenderPass(Command, &attachment, 1, nullptr);
		if (pass == nullptr) return false;
		SDL_BindGPUGraphicsPipeline(pass, pipeline);
		SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(bindings.size()));
		SDL_PushGPUFragmentUniformData(Command, 0, &uniforms, sizeof(uniforms));
		const SDL_GPUViewport viewport{
			0, 0, static_cast<float>(target.Width), static_cast<float>(target.Height), 0, 1
		};
		const SDL_Rect scissor{0, 0, static_cast<int>(target.Width), static_cast<int>(target.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		++Result.DrawCalls;
		State->ActivePipeline = nullptr;
		core::Metrics::Count("render.grid_composite.commands", 1);
		core::Metrics::Count("render.transparent.raster_passes", 1);
		core::Metrics::Count("render.grid_composite.pixels", uint64_t(target.Width) * target.Height);
		const uint64_t colourBytes =
			SDL_CalculateGPUTextureFormatSize(target.Format, target.Width, target.Height, 1);
		// Logical input payload, not a measurement of device memory traffic.
		core::Metrics::Count(
			"render.grid_composite.input_bytes", colourBytes + uint64_t(target.Width) * target.Height * 4
		);
		core::Metrics::Count("render.grid_composite.write_bytes", colourBytes);
		return true;
	}

	void ViewRecording::DrawGroundGrid(
		SDL_GPURenderPass *pass,
		const glm::mat4 &viewProjection,
		const core::CFrame &cameraFrame,
		WorldColourTarget target
	) {
		const auto &grid = Request.Source->Grid;
		if (!grid.Enabled || grid.Strength == 0.0f) return;
		auto *pipeline = target == WorldColourTarget::Hdr ? State->HdrGridPipeline : State->GridPipeline;
		if (pipeline == nullptr) return;
		ENGINE_PROFILE_CAT("ground grid", core::ProfileCategory::Render);
		GridUniforms uniforms;
		uniforms.ViewProjection = viewProjection;
		uniforms.InverseViewProjection = glm::inverse(viewProjection);
		uniforms.Eye = {cameraFrame.Position.X, cameraFrame.Position.Y, cameraFrame.Position.Z, 0};
		uniforms.Params = {grid.Step, grid.Major, grid.Reach, grid.Strength};
		uniforms.Offset = {grid.Offset.X, grid.Offset.Z, 0, 0};
		uniforms.Colour = {grid.Colour.R, grid.Colour.G, grid.Colour.B, grid.Alpha};
		uniforms.AxisX = {grid.AxisX.R, grid.AxisX.G, grid.AxisX.B, grid.AxisAlpha};
		uniforms.AxisZ = {grid.AxisZ.R, grid.AxisZ.G, grid.AxisZ.B, grid.AxisAlpha};
		SDL_BindGPUGraphicsPipeline(pass, pipeline);
		SDL_PushGPUFragmentUniformData(Command, 0, &uniforms, sizeof(uniforms));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		++Result.DrawCalls;
		// Fullscreen state must not become the pipeline DrawSlots restores after a material variant.
		State->ActivePipeline = nullptr;
	}

	void ViewRecording::DrawWorldInto(
		SDL_GPURenderPass *pass, const LightingUniforms &plainLighting, uint32_t filter, bool omitCharacters
	) {
		Impl *const State = this->State;
		FrameResult &result = Result;
		SDL_GPUCommandBuffer *const command = Command;
		const uint32_t sceneReflected = SceneReflected;

		if (sceneReflected > 0) {
			const ShadowBinding shadow = CaptureShadowBindings();
			result.DrawCalls += State->DrawSlots(
				command,
				pass,
				0,
				sceneReflected,
				&plainLighting,
				shadow.Texture,
				shadow.Sampler,
				nullptr,
				State->SurfaceSampler,
				filter,
				result.Triangles,
				nullptr,
				omitCharacters ? Impl::SlotSelection::CharacterFree : Impl::SlotSelection::All,
				Impl::VisibilityPass::Secondary,
				Pipeline->Name
			);
		}
	}

	void ViewRecording::DrawBlendedInto(
		SDL_GPURenderPass *pass,
		const FrameUniforms &frame,
		const LightingUniforms &plainLighting,
		uint32_t filter,
		bool panesFollow,
		WorldColourTarget target,
		bool omitCharacters
	) {
		Impl *const State = this->State;
		FrameResult &result = Result;
		SDL_GPUCommandBuffer *const command = Command;
		const scene::ScenePlan &plan = Plan;
		const size_t sceneOpaque = SceneOpaque;
		const uint32_t sceneTransparent = SceneTransparent;

		const uint32_t blendedPlain = sceneTransparent - plan.TransparentSurfaces;
		if (blendedPlain > 0 || (panesFollow && plan.TransparentSurfaces > 0)) {
			State->BindPipeline(
				pass,
				target == WorldColourTarget::Hdr ? State->HdrTransparentPipeline : State->TransparentPipeline,
				target == WorldColourTarget::Hdr ? Impl::PipelineFamily::HdrTransparent
												 : Impl::PipelineFamily::Transparent
			);
		}

		if (blendedPlain == 0) {
			return;
		}

		SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(FrameUniforms));

		const ShadowBinding shadow = CaptureShadowBindings();
		result.DrawCalls += State->DrawSlots(
			command,
			pass,
			static_cast<uint32_t>(sceneOpaque),
			blendedPlain,
			&plainLighting,
			shadow.Texture,
			shadow.Sampler,
			nullptr,
			State->SurfaceSampler,
			filter,
			result.Triangles,
			nullptr,
			omitCharacters ? Impl::SlotSelection::CharacterFree : Impl::SlotSelection::All,
			Impl::VisibilityPass::Secondary,
			Pipeline->Name
		);
	}

	void ViewRecording::Fullscreen(
		core::Name name,
		SDL_GPUGraphicsPipeline *pipeline,
		SDL_GPUTexture *target,
		uint32_t passWidth,
		uint32_t passHeight,
		std::span<const SDL_GPUTextureSamplerBinding> bindings,
		const PbrUniforms *passUniforms,
		const LightUniforms *passLights,
		SDL_FColor clear,
		const void *rawUniforms,
		size_t rawUniformBytes,
		const BeamUniforms *passBeams,
		SDL_GPUBuffer *fragmentStorage,
		const WeatherShadowLightingUniforms *weatherShadows
	) {
		FrameResult &result = Result;
		SDL_GPUCommandBuffer *const command = Command;

		EnterNamedPass(name);
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target;
		colour.clear_color = clear;
		colour.load_op = SDL_GPU_LOADOP_CLEAR;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		colour.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &colour, 1, nullptr);
		SDL_BindGPUGraphicsPipeline(pass, pipeline);
		if (fragmentStorage != nullptr) SDL_BindGPUFragmentStorageBuffers(pass, 0, &fragmentStorage, 1);
		if (!bindings.empty()) {
			SDL_BindGPUFragmentSamplers(pass, 0, bindings.data(), static_cast<uint32_t>(bindings.size()));
		}
		if (rawUniforms != nullptr && rawUniformBytes > 0) {
			SDL_PushGPUFragmentUniformData(command, 0, rawUniforms, static_cast<uint32_t>(rawUniformBytes));
		} else if (passUniforms != nullptr) {
			SDL_PushGPUFragmentUniformData(command, 0, passUniforms, sizeof(*passUniforms));
		}
		if (passLights != nullptr) {
			SDL_PushGPUFragmentUniformData(command, 1, passLights, sizeof(*passLights));
		}
		if (passBeams != nullptr) {
			SDL_PushGPUFragmentUniformData(command, 2, passBeams, sizeof(*passBeams));
		}
		if (weatherShadows != nullptr) {
			SDL_PushGPUFragmentUniformData(command, 3, weatherShadows, sizeof(*weatherShadows));
		}
		const SDL_GPUViewport viewport{
			0.0f, 0.0f, static_cast<float>(passWidth), static_cast<float>(passHeight), 0.0f, 1.0f
		};
		const SDL_Rect scissor{0, 0, static_cast<int>(passWidth), static_cast<int>(passHeight)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		result.DrawCalls++;
	}

	Renderer::Impl::NamedTexture ViewRecording::FixedTexture(core::Name resource, size_t slot) const {
		Impl *const State = this->State;
		static const core::Name WEATHER_CLOUD_HISTORY("weather-cloud-history");
		static const core::Name WEATHER_DEPTH_HISTORY("weather-depth-history");
		if (resource == WEATHER_CLOUD_HISTORY || resource == WEATHER_DEPTH_HISTORY) {
			for (const auto &target : State->WeatherTemporalTargets) {
				if (target.Slot != slot || target.World != Request.World || !target.History.Ready ||
					(Pipeline && target.Pipeline != Pipeline->Name))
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
		const size_t targetSlot = Request.TargetSlot;
		SDL_GPUTexture *const viewTarget = ViewTarget;
		const uint32_t sceneWidth = SceneWidth;
		const uint32_t sceneHeight = SceneHeight;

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
			if (slot == targetSlot) {
				return Impl::NamedTexture{viewTarget, sceneWidth, sceneHeight, State->ColourFormat()};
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
			if (slot == targetSlot) {
				return Impl::NamedTexture{DepthTarget.texture, sceneWidth, sceneHeight, State->DepthFormat};
			}
			if (slot < State->SceneSlots.size()) {
				const Impl::SceneSlot &scene = State->SceneSlots[slot];
				return Impl::NamedTexture{
					scene.Depth, scene.DepthWidth, scene.DepthHeight, State->DepthFormat
				};
			}
			return texture;
		}
		if (role == Impl::ResourceRole::Shadow) {
			return Impl::NamedTexture{
				State->ShadowTexture,
				SHADOW_RESOLUTION,
				SHADOW_RESOLUTION,
				State->DepthFormat,
			};
		}
		if (role == Impl::ResourceRole::Surface && slot < State->SurfaceBanks.size()) {
			const Impl::SurfaceSlotState &surface = State->SurfaceBanks[slot].Surfaces[0];
			return Impl::NamedTexture{
				surface.Ready ? surface.Texture[surface.Slot] : nullptr,
				surface.Width,
				surface.Height,
				surface.Format,
			};
		}
		if (role == Impl::ResourceRole::PortalImage && slot < State->SurfaceBanks.size()) {
			const std::vector<Impl::PortalLevel> &levels = State->SurfaceBanks[slot].Portals;
			for (auto level = levels.rbegin(); level != levels.rend(); ++level) {
				for (const Impl::PortalTarget &portal : level->Targets) {
					SDL_GPUTexture *texture = portal.Colour;
					if (texture == nullptr) {
						continue;
					}
					return Impl::NamedTexture{
						texture,
						portal.Width,
						portal.Height,
						SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
					};
				}
			}
		}
		if (role == Impl::ResourceRole::PortalDisplay && slot < State->SurfaceBanks.size()) {
			const std::vector<Impl::PortalLevel> &levels = State->SurfaceBanks[slot].Portals;
			for (auto level = levels.rbegin(); level != levels.rend(); ++level) {
				for (const Impl::PortalTarget &portal : level->Targets) {
					if (portal.Display == nullptr) {
						continue;
					}
					return Impl::NamedTexture{
						portal.Display,
						portal.Width,
						portal.Height,
						State->ColourFormat(),
					};
				}
			}
		}
		if (role == Impl::ResourceRole::PortalLight && slot < State->SurfaceBanks.size()) {
			for (const Impl::SeamLightTarget &seamLight : State->SurfaceBanks[slot].SeamLights) {
				if (seamLight.Ready && seamLight.Colour != nullptr) {
					return Impl::NamedTexture{
						seamLight.Colour,
						seamLight.Width,
						seamLight.Height,
						seamLight.Format,
					};
				}
			}
		}
		if (slot >= State->PbrSlots.size()) {
			return texture;
		}
		const Impl::PbrSlot &slotPbr = State->PbrSlots[slot];
		if (role == Impl::ResourceRole::Albedo) {
			return Impl::NamedTexture{
				slotPbr.Albedo,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
			};
		}
		if (role == Impl::ResourceRole::Normal) {
			return Impl::NamedTexture{
				slotPbr.Normal,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM,
			};
		}
		if (role == Impl::ResourceRole::Material) {
			return Impl::NamedTexture{
				slotPbr.Material,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
			};
		}
		if (role == Impl::ResourceRole::Emissive) {
			return Impl::NamedTexture{
				slotPbr.Emissive,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
			};
		}
		if (role == Impl::ResourceRole::MeshUv) {
			return Impl::NamedTexture{
				slotPbr.MeshUv,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT,
			};
		}
		if (role == Impl::ResourceRole::ObjectIds) {
			return Impl::NamedTexture{
				slotPbr.ObjectIds,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R32_UINT,
			};
		}
		if (role == Impl::ResourceRole::SemanticIds) {
			return Impl::NamedTexture{
				slotPbr.SemanticIds,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R32_UINT,
			};
		}
		if (role == Impl::ResourceRole::PartIds) {
			return Impl::NamedTexture{
				slotPbr.PartIds,
				slotPbr.Dimensions.TargetWidth,
				slotPbr.Dimensions.TargetHeight,
				SDL_GPU_TEXTUREFORMAT_R32_UINT,
			};
		}
		if (role == Impl::ResourceRole::LinearDepth) {
			return Impl::NamedTexture{
				slotPbr.LinearDepth,
				slotPbr.Dimensions.LinearWidth,
				slotPbr.Dimensions.LinearHeight,
				SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
			};
		}
		if (role == Impl::ResourceRole::FirstSurfaceValidity) {
			return Impl::NamedTexture{
				slotPbr.FirstSurfaceValidity,
				slotPbr.Dimensions.ViewWidth,
				slotPbr.Dimensions.ViewHeight,
				SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			};
		}
		if (role == Impl::ResourceRole::CameraMotionVectors) {
			return Impl::NamedTexture{
				slotPbr.CameraMotionVectors,
				slotPbr.Dimensions.ViewWidth,
				slotPbr.Dimensions.ViewHeight,
				SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT,
			};
		}
		if (role == Impl::ResourceRole::SecondSurfaceZ) {
			return Impl::NamedTexture{
				slotPbr.SecondSurfaceZ,
				slotPbr.Dimensions.ViewWidth,
				slotPbr.Dimensions.ViewHeight,
				State->DepthFormat,
			};
		}
		if (role == Impl::ResourceRole::SecondSurfaceDepth) {
			return Impl::NamedTexture{
				slotPbr.SecondSurfaceDepth,
				slotPbr.Dimensions.ViewWidth,
				slotPbr.Dimensions.ViewHeight,
				SDL_GPU_TEXTUREFORMAT_R32_FLOAT,
			};
		}
		if (role == Impl::ResourceRole::SecondSurfaceValidity) {
			return Impl::NamedTexture{
				slotPbr.SecondSurfaceValidity,
				slotPbr.Dimensions.ViewWidth,
				slotPbr.Dimensions.ViewHeight,
				SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			};
		}
		if (role == Impl::ResourceRole::Occlusion) {
			return Impl::NamedTexture{
				slotPbr.Occlusion,
				slotPbr.Dimensions.OcclusionWidth,
				slotPbr.Dimensions.OcclusionHeight,
				SDL_GPU_TEXTUREFORMAT_R8_UNORM,
			};
		}
		if (role == Impl::ResourceRole::Lit) {
			return Impl::NamedTexture{
				slotPbr.Lit,
				slotPbr.Dimensions.LitWidth,
				slotPbr.Dimensions.LitHeight,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
			};
		}
		if (role == Impl::ResourceRole::SkyLit) {
			return Impl::NamedTexture{
				slotPbr.SkyLit,
				slotPbr.Dimensions.LitWidth,
				slotPbr.Dimensions.LitHeight,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
			};
		}
		if (role == Impl::ResourceRole::VolumeLit) {
			return Impl::NamedTexture{
				slotPbr.Lit,
				slotPbr.Dimensions.LitWidth,
				slotPbr.Dimensions.LitHeight,
				SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
			};
		}
		return texture;
	}

	Renderer::Impl::NamedTexture ViewRecording::ResourceTexture(
		graph::ResourceId resource, size_t selectedSlot, bool make, SDL_GPUCommandBuffer *readCommand
	) {
		Impl *const State = this->State;
		const Impl::InstalledPipeline *const selectedPipeline = Pipeline;
		SDL_GPUTexture *const swapchain = Swapchain;
		const uint32_t width = Width;
		const uint32_t height = Height;
		const uint32_t sceneWidth = SceneWidth;
		const uint32_t sceneHeight = SceneHeight;
		const uint64_t world = Request.World;

		SDL_GPUCommandBuffer *const selectedCommand = readCommand != nullptr ? readCommand : Command;
		const graph::ResourceDesc *desc = selectedPipeline->Graph.FindResourceDesc(resource);
		if (desc == nullptr) {
			return Impl::NamedTexture{};
		}
		if (selectedSlot == Request.TargetSlot && resource.Value <= ForwardedTextures.size()) {
			auto &forwarded = ForwardedTextures[resource.Value - 1];
			if (make)
				forwarded = {};
			else if (forwarded.IsValid())
				return forwarded;
		} else if (!make && selectedSlot < State->SceneSlots.size()) {
			const auto forwarded =
				State->ForwardedTexture(*Pipeline, desc->Name, selectedSlot, selectedCommand);
			if (forwarded.IsValid()) return forwarded;
		}
		Impl::NamedTexture fixed = FixedTexture(desc->Name, selectedSlot);
		if (fixed.IsValid()) {
			return fixed;
		}
		const graph::NodeScope scope = State->ResourceScope(*selectedPipeline, resource);
		const uint64_t owner = GraphHistoryOwner(scope, selectedSlot, world);
		if (GraphHistoryReadNeedsValidation(*desc, make)) {
			const Impl::NamedTexture current = State->FindCurrentGraphHistoryWrite(
				*selectedPipeline, selectedCommand, desc->Name, scope, owner
			);
			const GraphHistoryReadSource source = SelectGraphHistoryRead(current.IsValid(), Request.Damage);
			if (source == GraphHistoryReadSource::CurrentProducer) {
				return current;
			}
			if (source == GraphHistoryReadSource::Unavailable) {
				return {};
			}
			return State->FindGraphHistoryForRead(
				*selectedPipeline,
				desc->Name,
				scope,
				owner,
				GraphHistorySignature(ContentSignature, Matrices, SceneWidth, SceneHeight)
			);
		}
		if (desc->External) {
			if (desc->Name == core::Name("window")) {
				return Impl::NamedTexture{swapchain, width, height, State->ColourFormat()};
			}
			if (!make) {
				return State->FindGraphTarget(*selectedPipeline, desc->Name, scope, owner);
			}
		}

		if (make) {
			if (scope == graph::NodeScope::World) {
				State->GraphResources.WorldNames[owner] = Request.Source->WorldName;
			}
			// Graph images ultimately feed this view's output target. Using the
			// Studio swapchain here makes an offscreen interface draw in one
			// coordinate space while its pixel scissors are applied in another.
			const uint32_t resourceWidth = sceneWidth;
			const uint32_t resourceHeight = sceneHeight;
			return State->EnsureGraphTarget(
				*selectedPipeline, resource, owner, resourceWidth, resourceHeight
			);
		}
		return State->FindGraphTarget(*selectedPipeline, desc->Name, scope, owner);
	}

	SDL_GPUBuffer *ViewRecording::ResourceBuffer(
		graph::ResourceId resource, size_t selectedSlot, bool make, uint64_t actualBytes
	) {
		const Impl::InstalledPipeline *const selectedPipeline = Pipeline;
		const graph::ResourceDesc *desc = selectedPipeline->Graph.FindResourceDesc(resource);
		if (desc == nullptr || desc->Kind != graph::ResourceKind::Buffer) return nullptr;
		const graph::NodeScope scope = State->ResourceScope(*selectedPipeline, resource);
		const uint64_t owner = GraphHistoryOwner(scope, selectedSlot, Request.World);
		if (make && scope == graph::NodeScope::World) {
			State->GraphResources.WorldNames[owner] = Request.Source->WorldName;
		}
		return make ? State->EnsureGraphBuffer(
						  *selectedPipeline, resource, owner, SceneWidth, SceneHeight, actualBytes
					  )
					: State->FindGraphBuffer(*selectedPipeline, desc->Name, scope, owner);
	}

	size_t ViewRecording::GraphTextureSlot(const graph::RunContext &context) const {
		const Impl::InstalledPipeline *const selectedPipeline = Pipeline;
		const graph::Node *node = selectedPipeline->Graph.Find(context.Node);
		const bool selectsView = context.View == graph::RunContext::WHOLE_FRAME && node != nullptr &&
								 node->Parameter(core::Name("view")) != nullptr;
		return selectsView ? node->Integer(core::Name("view"), 0) : Request.TargetSlot;
	}

	void ViewRecording::InvalidateBackgroundTexture(SDL_GPUTexture *texture, core::Name writerKind) {
		if (texture == nullptr) return;
		if (Pbr != nullptr && texture == Pbr->Normal) EmptyGBufferNormals = false;
		if (texture == EmptyHardwareDepth) EmptyHardwareDepth = nullptr;
		if (texture == FarLinearDepth) FarLinearDepth = nullptr;
		if (texture == OpaqueSkyTexture) OpaqueSkyTexture = nullptr;
		if (texture == BlackSkyLit) BlackSkyLit = nullptr;
		if (texture == ClearedInterfaceTexture) ClearedInterfaceTexture = nullptr;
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
			const auto *node = Pipeline->Graph.Find(context.Node);
			InvalidateBackgroundTexture(texture.Texture, node != nullptr ? node->Kind : core::Name{});
		}
		return texture;
	}

	void ViewRecording::StageHistoryWrites(const graph::RunContext &context, SDL_GPUCommandBuffer *command) {
		// Any history producer recorded in the main buffer is a dependency boundary:
		// a separate command submitted first could otherwise read unqueued pixels.
		if (command == Command) MainGpuWorkRecorded = true;
		for (const graph::ResourceId resource : context.Writes) {
			const graph::ResourceDesc *desc = Pipeline->Graph.FindResourceDesc(resource);
			if (desc == nullptr || desc->Lifetime != graph::ResourceLifetime::History) {
				continue;
			}
			const graph::NodeScope scope = State->ResourceScope(*Pipeline, resource);
			State->StageGraphHistoryWrite(
				*Pipeline,
				command,
				desc->Name,
				scope,
				GraphHistoryOwner(scope, GraphTextureSlot(context), Request.World),
				GraphHistorySignature(ContentSignature, Matrices, SceneWidth, SceneHeight)
			);
		}
	}

	SDL_GPUBuffer *ViewRecording::GraphBuffer(
		graph::ResourceId resource, const graph::RunContext &context, bool make, uint64_t actualBytes
	) {
		return ResourceBuffer(resource, GraphTextureSlot(context), make, actualBytes);
	}

	std::vector<SDL_GPUTextureSamplerBinding>
	ViewRecording::TextureBindings(const graph::RunContext &context, SDL_GPUCommandBuffer *readCommand) {
		Impl *const State = this->State;
		const Impl::InstalledPipeline *const selectedPipeline = Pipeline;

		std::vector<SDL_GPUTextureSamplerBinding> bindings;
		for (const graph::ResourceId resource : context.Reads) {
			const graph::ResourceDesc *desc = selectedPipeline->Graph.FindResourceDesc(resource);
			if (desc == nullptr || desc->Kind == graph::ResourceKind::Buffer ||
				desc->Kind == graph::ResourceKind::Camera || desc->Kind == graph::ResourceKind::Entities) {
				continue;
			}
			if (State->SurfaceSampler == nullptr && !State->EnsureSurfaceSampler()) {
				bindings.clear();
				return bindings;
			}
			Impl::NamedTexture source = GraphTexture(resource, context, false, readCommand);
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

		// Whether a texture holds one channel, which is what the image pipeline
		// needs to know to spread it across three rather than sampling green
		// and blue that are not there.
		//
		// @param source The image about to be drawn.
		// @return `true` for the single-channel and depth formats.
		bool singleChannel(const ViewRecording::Impl::NamedTexture &source) {
			switch (source.Format) {
			case SDL_GPU_TEXTUREFORMAT_R8_UNORM:
			case SDL_GPU_TEXTUREFORMAT_R32_FLOAT:
			case SDL_GPU_TEXTUREFORMAT_D16_UNORM:
			case SDL_GPU_TEXTUREFORMAT_D24_UNORM:
			case SDL_GPU_TEXTUREFORMAT_D32_FLOAT:
			case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT:
			case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT:
				return true;
			default:
				return false;
			}
		}
	}

	bool ViewRecording::IdentityWriterInactive(core::Name kind) const {
		// Interned once: `ForwardImage` asks this for every node after each
		// inactive one, and a name built from text is a registry lookup.
		static const core::Name SKY("sky");
		static const core::Name WEATHER_RECONSTRUCT("weather-reconstruct");
		static const core::Name FOG("fog");
		static const core::Name SHADER_LENSES("shader-lenses");
		static const core::Name DOF("dof");
		static const core::Name GOD_RAYS("god-rays");
		static const core::Name PORTAL_OVERLAY("portal-overlay");
		static const core::Name MIRROR_OVERLAY("mirror-overlay");
		static const core::Name TRANSPARENT("transparent");
		// A sky node can read an authored environment different from the first sky.
		if (kind == SKY) return false;
		if (kind == WEATHER_RECONSTRUCT) return !VisibleWeatherMedium(CurrentLighting.EnvironmentState);
		if (kind == FOG) return !Activity.Fog;
		if (kind == SHADER_LENSES) return LensGroupCount == 0;
		if (kind == DOF) return !Activity.DepthOfField;
		if (kind == GOD_RAYS) return !Activity.GodRays;
		if (kind == PORTAL_OVERLAY) return !Activity.PortalOverlay;
		if (kind == MIRROR_OVERLAY) return !Activity.MirrorOverlay;
		if (kind == TRANSPARENT) return !Activity.Transparent;
		return false;
	}

	bool ViewRecording::ForwardImage(
		const graph::RunContext &context, graph::ResourceId source, graph::ResourceId target
	) {
		const auto contract = std::find_if(
			Pipeline->Identities.begin(), Pipeline->Identities.end(), [&](const auto &candidate) {
				return candidate.Node == context.Node && candidate.Source == source &&
					   candidate.Target == target;
			}
		);
		if (contract == Pipeline->Identities.end() || GraphTextureSlot(context) != Request.TargetSlot ||
			target.Value > ForwardedTextures.size())
			return false;
		const auto image = GraphTexture(source, context, false);
		if (!image.IsValid()) return false;
		const auto *desc = Pipeline->Graph.FindResourceDesc(target);
		uint32_t width = 0, height = 0;
		desc->Resolve(SceneWidth, SceneHeight, width, height);
		if (image.Width != width || image.Height != height || image.Format != DeviceFormat(desc->Format))
			return false;

		const auto fixedOutput = FixedTexture(desc->Name, Request.TargetSlot);
		if (fixedOutput.IsValid() && fixedOutput.Texture != image.Texture) {
			const auto aliasesOutput = [&](graph::ResourceId read) {
				const auto *input = Pipeline->Graph.FindResourceDesc(read);
				return input && FixedTexture(input->Name, Request.TargetSlot).Texture == fixedOutput.Texture;
			};
			// Fog shares Lit with deferred lighting. Later branches and inspection
			// observe that fixed publication even when they name the earlier output.
			if (detail::IdentityAliasReadAfter(
					Pipeline->Graph, Pipeline->Compiled.PerView, context.Node, target, aliasesOutput
				) ||
				detail::IdentityAliasReadAfter(
					Pipeline->Graph, Pipeline->Compiled.Final, {}, target, aliasesOutput
				) ||
				(State->Inspected.IsValid() && State->Inspected != desc->Name &&
				 (State->InspectedSlot == Renderer::ANY_VIEWPORT ||
				  State->InspectedSlot == Request.TargetSlot) &&
				 FixedTexture(State->Inspected, Request.TargetSlot).Texture == fixedOutput.Texture))
				return false;
		}

		// Fixed PBR roles may share a texture even though the graph ids differ.
		// Follow inactive identity outputs so intervening weather cannot hide a
		// later writer consuming this binding unchanged.
		bool after = false;
		bool outputRewritten = false;
		auto binding = target;
		for (const auto id : Pipeline->Compiled.PerView) {
			if (id == context.Node) {
				after = true;
				continue;
			}
			const auto *node = Pipeline->Graph.Find(id);
			if (!node) continue;
			if (!after) continue;
			const auto next = std::find_if(
				Pipeline->Identities.begin(), Pipeline->Identities.end(), [&](const auto &identity) {
					return identity.Node == id && identity.Source == binding;
				}
			);
			const bool sameBinding =
				!outputRewritten && IdentityWriterInactive(node->Kind) && next != Pipeline->Identities.end();
			for (const auto written : node->Writes) {
				const auto *output = Pipeline->Graph.FindResourceDesc(written);
				if ((!sameBinding || written != next->Target) && output &&
					FixedTexture(output->Name, Request.TargetSlot).Texture == image.Texture)
					return false;
			}
			if (sameBinding)
				binding = next->Target;
			else
				outputRewritten |=
					std::find(node->Writes.begin(), node->Writes.end(), binding) != node->Writes.end();
		}
		for (const auto id : Pipeline->Compiled.Final) {
			const auto *node = Pipeline->Graph.Find(id);
			if (!node) continue;
			for (const auto written : node->Writes) {
				const auto *output = Pipeline->Graph.FindResourceDesc(written);
				if (output && FixedTexture(output->Name, Request.TargetSlot).Texture == image.Texture)
					return false;
			}
		}
		ForwardedTextures[target.Value - 1] = image;
		core::Metrics::Count("render.identity_forward.outputs", 1);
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
				blit.cycle = true;
				SDL_BlitGPUTexture(Command, &blit);
				core::Metrics::Count("render.identity_blit.commands", 1);
				published = true;
			}
		} else if (output.Format == State->ColourFormat()) {
			EnterNamedPass(context.Name);
			published = DrawImage(input, output, SDL_GPU_LOADOP_CLEAR);
		}
		if (published) {
			auto history = context;
			history.Writes = std::span<const graph::ResourceId>(&target, 1);
			StageHistoryWrites(history, Command);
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
		auto *copy = SDL_BeginGPUCopyPass(Command);
		if (copy == nullptr) return false;
		SDL_GPUTextureLocation from{}, to{};
		from.texture = source.Texture;
		to.texture = target.Texture;
		SDL_CopyGPUTextureToTexture(copy, &from, &to, target.Width, target.Height, 1, true);
		SDL_EndGPUCopyPass(copy);
		core::Metrics::Count("render.identity_copy.commands", 1);
		core::Metrics::Count(
			"render.identity_copy.bytes",
			SDL_CalculateGPUTextureFormatSize(target.Format, target.Width, target.Height, 1)
		);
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
		attachment.cycle = true;
		auto *pass = SDL_BeginGPURenderPass(Command, &attachment, 1, nullptr);
		if (pass == nullptr) return false;
		SDL_EndGPURenderPass(pass);
		core::Metrics::Count("render.colour_clear.commands", 1);
		core::Metrics::Count(
			"render.colour_clear.bytes",
			SDL_CalculateGPUTextureFormatSize(target.Format, target.Width, target.Height, 1)
		);
		return true;
	}

	bool ViewRecording::DrawImage(
		const Impl::NamedTexture &source,
		const Impl::NamedTexture &target,
		SDL_GPULoadOp load,
		bool reverseSpectrum
	) {
		Impl *const State = this->State;
		FrameResult &result = Result;
		SDL_GPUCommandBuffer *const command = Command;

		if (!source.IsValid() || !target.IsValid()) {
			return false;
		}
		if (!State->EnsureSurfaceSampler()) return false;
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
		colour.load_op = load;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		colour.cycle = load == SDL_GPU_LOADOP_CLEAR;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &colour, 1, nullptr);
		if (pass == nullptr) return false;
		State->BindPipeline(pass, State->ImagePipeline, Impl::PipelineFamily::Other);
		SetImageTargetArea(pass, target);
		const SDL_GPUTextureSamplerBinding binding{source.Texture, State->SurfaceSampler};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		const ImageUniformMode mode = ImageMode(singleChannel(source), reverseSpectrum);
		SDL_PushGPUFragmentUniformData(command, 0, &mode, sizeof(mode));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		result.DrawCalls++;
		return true;
	}

	bool ViewRecording::DrawOverlayImage(
		SDL_GPUTexture *source, const Impl::NamedTexture &target, SDL_GPULoadOp load
	) {
		Impl *const State = this->State;
		FrameResult &result = Result;
		SDL_GPUCommandBuffer *const command = Command;

		if (source == nullptr || !target.IsValid()) {
			return false;
		}
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.load_op = load;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &colour, 1, nullptr);
		State->BindPipeline(pass, State->OverlayPipeline, Impl::PipelineFamily::Other);
		SetImageTargetArea(pass, target);
		const SDL_GPUTextureSamplerBinding binding{source, State->OverlaySampler};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		result.DrawCalls++;
		return true;
	}

	void ViewRecording::ClearOcclusion(AmbientOcclusionSourceState sourceState, bool enabled) {
		Impl::PbrSlot &pbr = *Pbr;
		SDL_GPUCommandBuffer *const command = Command;

		SDL_GPUColorTargetInfo clearAo{};
		clearAo.texture = pbr.Occlusion;
		clearAo.clear_color = SDL_FColor{1.0f, 1.0f, 1.0f, 1.0f};
		clearAo.load_op = SDL_GPU_LOADOP_CLEAR;
		clearAo.store_op = SDL_GPU_STOREOP_STORE;
		clearAo.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &clearAo, 1, nullptr);
		SDL_EndGPURenderPass(pass);
		core::Metrics::Count("render.occlusion_clear.commands", 1);
		core::Metrics::Count(
			"render.occlusion_clear.bytes",
			uint64_t(PbrDimensions.OcclusionWidth) * PbrDimensions.OcclusionHeight
		);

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

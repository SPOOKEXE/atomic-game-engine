#include "presentation/FrameBatch.hpp"

#include "EnvironmentModes.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "portal/WormholeLens.hpp"
#include "presentation/FramePreparation.hpp"
#include "weather/DomeCloudShadows.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/ExecutionPlan.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>

#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {

	namespace {
		constexpr RenderOutcome OutcomeOf(FrameBatchOutcome outcome) {
			switch (outcome) {
			case FrameBatchOutcome::SkippedBeforeAcquisition:
				return RenderOutcome::Skipped;
			case FrameBatchOutcome::Submitted:
				return RenderOutcome::Submitted;
			case FrameBatchOutcome::SubmittedAfterViewFailure:
				return RenderOutcome::SubmittedAfterViewFailure;
			case FrameBatchOutcome::Aborted:
				return RenderOutcome::Aborted;
			}
			return RenderOutcome::Skipped;
		}

		// Keeps the frame's records open for one batch, and this thread's counts
		// pointed at them. A batch that leaves early ends as aborted.
		class FrameRecording {
		  public:
			FrameRecording(PipelineRecorder &recorder, SDL_GPUDevice *device, std::span<const View> views)
				: Recorder(recorder) {
				Recorder.BeginFrame(device, views);
				if (Recorder.Recording()) Counts.emplace(Recorder.Counts());
			}
			~FrameRecording() {
				End({.Outcome = RenderOutcome::Aborted});
			}
			FrameRecording(const FrameRecording &) = delete;
			FrameRecording &operator=(const FrameRecording &) = delete;

			bool Open() const {
				return Counts.has_value();
			}

			void End(const PipelineRecorder::FrameEnd &end) {
				if (!Open()) return;
				Recorder.EndFrame(end);
				Counts.reset();
			}

		  private:
			PipelineRecorder &Recorder;
			std::optional<CountScope> Counts;
		};

		// What each weather world still holds, for the frame's level counters.
		std::vector<PipelineRecorder::WorldLevels>
		WeatherLevels(std::span<const WeatherGpuGeneration> generations) {
			std::vector<PipelineRecorder::WorldLevels> worlds;
			for (const auto &generation : generations) {
				if (generation.Pages == nullptr) continue;
				auto found = std::find_if(worlds.begin(), worlds.end(), [&](const auto &world) {
					return world.World == generation.World;
				});
				if (found == worlds.end()) found = worlds.insert(worlds.end(), {.World = generation.World});
				++found->WeatherGenerations;
				const bool settled = !generation.Topology.WorkActive &&
									 !generation.Topology.ClassificationActive &&
									 generation.Topology.PreviousPageKeys.empty() &&
									 generation.PreviousPageCount == 0 && generation.TransitionAlpha == 1.0f;
				if (!settled) ++found->UnsettledWeatherGenerations;
			}
			return worlds;
		}
	}

	bool Renderer::Impl::SubmitFrameBatchCommand(SDL_GPUCommandBuffer *command) {
		if (GpuQueues.Active() && BatchPresentationCommand && command != BatchPresentationCommand) {
			GpuQueues.Refuse();
			GpuQueues.Complete(false, false);
			FinishPortalImports(command, false);
			DropStagedSceneFrames();
			return false;
		}
		if (test_support::FrameBatchSubmitFailure.Consume()) {
			if (test_support::FrameBatchSubmitFailure.Value() == test_support::LOST_DEVICE)
				NoteRefusal("vkQueueSubmit VK_ERROR_DEVICE_LOST");
			FinishPortalImports(command, false);
			DropStagedSceneFrames();
			if (GpuQueues.Active())
				GpuQueues.Abort();
			else if (BatchSwapchain != nullptr)
				SDL_SubmitGPUCommandBuffer(command);
			else
				SDL_CancelGPUCommandBuffer(command);
			return false;
		}
		bool recorded = false;
		try {
			recorded = GpuQueues.SubmitEarlier(command);
		} catch (const std::exception &error) {
			ENGINE_ERROR("GPU packet admission failed: {}", error.what());
		}
		if (!recorded) {
			FinishPortalImports(command, false);
			DropStagedSceneFrames();
			GpuQueues.Complete(false, false);
			return false;
		}
		const bool submitted = SubmitSceneCommand(command);
		return GpuQueues.Complete(submitted);
	}

	FrameBatchResult FrameBatch::Run(
		std::span<const View> views,
		OverlayImage &overlay,
		FrameOverlayHook *gameInterfaceHook,
		bool present,
		FrameOverlayHook *hostOverlayHook
	) {
		FrameResult frame;
		if (Render.State == nullptr) {
			return {.Frame = frame, .Outcome = FrameBatchOutcome::SkippedBeforeAcquisition};
		}
		const auto skip = [&]() -> FrameBatchResult {
			Render.State->VisibilityWorking.Invalidate();
			Render.State->VisibilityCompleted = {};
			return {.Frame = frame, .Outcome = FrameBatchOutcome::SkippedBeforeAcquisition};
		};
		if (Render.State->Device == nullptr || !Render.State->DeviceLoss.empty() || Render.State->BatchActive)
			return skip();
		FrameRecording recording(Render.State->Recorder, Render.State->Device, views);
		// Inside the record, so a frame reports this work. Streaming advances with
		// every call, also one without views.
		Render.State->RunSurfaceBakes(views);
		if (Render.State->MeshDeform) Render.State->MeshDeform->Run(views);
		Render.State->RequestTextureDetail(views);
		Render.State->Textures.UpdateStreaming();
		if (views.empty()) return skip();
		const auto finish = [&](FrameBatchOutcome outcome) -> FrameBatchResult {
			if (Render.State->Headless() && frame.Submitted) Render.State->ThrottleHeadlessFrames();
			if (recording.Open()) {
				const auto worlds = WeatherLevels(Render.State->WeatherGenerations);
				recording.End({
					.Outcome = OutcomeOf(outcome),
					.FramesInFlight = static_cast<uint32_t>(Render.State->HeadlessFrames.size()),
					.FrameLimit = Render.State->AllowedFramesInFlight,
					.WeatherOwners = Render.State->WeatherPhysicalOwners.size(),
					.Worlds = worlds,
				});
			}
			return {.Frame = frame, .Outcome = outcome};
		};
		Render.State->BatchCaptureTimingRequested = std::any_of(
			Render.State->GraphResources.Images.begin(),
			Render.State->GraphResources.Images.end(),
			[&](const Renderer::Impl::ResourceImageSlot &image) {
				if (image.Phase != Renderer::Impl::ResourceImagePhase::Queued || image.Cancelled ||
					image.Image.DataCaptureTimingId == 0) {
					return false;
				}
				return std::any_of(views.begin(), views.end(), [&](const View &view) {
					const Renderer::Impl::InstalledPipeline *const pipeline =
						Render.State->PipelineFor(view.Pipeline);
					const ResourceImageRequest &request = image.Image.Request;
					return pipeline != nullptr && pipeline->Name == request.Pipeline &&
						   view.Slot == request.ViewSlot &&
						   (request.ExpectedSnapshotId.empty() ||
							request.ExpectedSnapshotId == view.SnapshotId);
				});
			}
		);
		struct AbortQueuesOnExit {
			GpuQueueBatch &Queues;
			~AbortQueuesOnExit() {
				Queues.EndScope();
			}
		} abortQueues{Render.State->GpuQueues};
		// Admission checks precede both private recording and swapchain acquisition.
		Render.State->GpuQueues.EndScope();
		Render.State->BatchSubmit = {};
		Render.State->BatchSwapchain = nullptr;
		Render.State->BatchPresentationCommand = nullptr;
		Render.State->VisibilityCompleted = {};
		Render.State->VisibilityWorking.Invalidate();
		Render.State->PollSceneFrames();

		auto &scratch = Render.State->BatchScratch;
		scratch.Clear();
		struct ClearScratchOnExit {
			Renderer::Impl::FrameBatchScratch *Scratch;
			void Clear() {
				if (Scratch == nullptr) return;
				Scratch->Clear();
				Scratch = nullptr;
			}
			~ClearScratchOnExit() {
				Clear();
			}
		} clearScratch{&scratch};
		auto &identities = scratch.Identities;
		identities.reserve(views.size());
		for (const View &view : views) {
			identities.push_back({view.World, Render.State->PipelineFor(view.Pipeline)});
		}
		const auto groups = GroupFrameViews(identities, present, scratch.Groups);

		auto &order = scratch.Order;
		order.reserve(views.size());
		for (const FrameViewGroup &group : groups) {
			order.insert(order.end(), group.Views.begin(), group.Views.end());
		}
		if (present && !order.empty())
			Render.State->StageProbe.ObserveDisplay(
				views[order.back()].WorldName.Text(), views[order.back()].Slot
			);
		for (size_t position = 0; position + 1 < order.size(); position++) {
			const SceneTarget *target = views[order[position]].Target;
			if (target == nullptr || !target->IsValid()) {
				ENGINE_ERROR("render batch view {} has no offscreen target", order[position]);
				return finish(FrameBatchOutcome::SkippedBeforeAcquisition);
			}
		}
		if (test_support::FrameBatchAcquisitionFailure.Consume()) {
			return finish(FrameBatchOutcome::SkippedBeforeAcquisition);
		}

		const SceneTarget *finalTarget = views[order.back()].Target;
		std::string_view queueFallback;
		if (Render.State->GpuQueues.Api()) {
			if (Render.State->BatchCaptureTimingRequested)
				queueFallback = "capture timing requested";
			else if (present && (!finalTarget || !finalTarget->IsValid()))
				queueFallback = "direct-window target";
			const auto matchesSlot = [&](size_t slot) {
				return slot == Renderer::ANY_VIEWPORT ||
					   std::any_of(views.begin(), views.end(), [slot](const View &view) {
						   return view.Slot == slot;
					   });
			};
			if (queueFallback.empty() &&
				((Render.State->Inspected.IsValid() && matchesSlot(Render.State->InspectedSlot)) ||
				 (present && !Render.State->CapturePath.empty() && matchesSlot(Render.State->CaptureSlot)) ||
				 (present && hostOverlayHook != nullptr && !Render.State->WindowCapturePath.empty()) ||
				 std::any_of(
					 Render.State->SceneCaptures.begin(),
					 Render.State->SceneCaptures.end(),
					 [&](const auto &capture) {
						 return capture.Result.Token != 0 && !capture.Complete &&
								matchesSlot(capture.Request.ViewSlot);
					 }
				 ) ||
				 Render.State->DownloadCommand))
				queueFallback = "download requested";

			for (const auto &group : groups) {
				if (!queueFallback.empty()) break;
				const auto *pipeline =
					static_cast<const Renderer::Impl::InstalledPipeline *>(group.Identity.Pipeline);
				if (!pipeline) continue;
				const auto inspectNodes = [&](std::span<const graph::NodeId> nodes,
											  bool final) -> std::string_view {
					for (const auto id : nodes) {
						const auto *node = pipeline->Graph.Find(id);
						if (!node || !node->Enabled) continue;
						if (present && !final) {
							for (const auto resources :
								 {std::span<const graph::ResourceId>(node->Reads),
								  std::span<const graph::ResourceId>(node->Writes)}) {
								for (const auto resource : resources) {
									const auto *desc = pipeline->Graph.FindResourceDesc(resource);
									if (desc && desc->External && desc->Name == core::Name("window"))
										return "non-final swapchain access";
								}
							}
						}
						if (node->Reads.empty()) continue;
						if (node->Kind == core::Name("viewer")) return "download requested";
						if (node->Kind != core::Name("capture")) continue;
						const auto *path = node->Parameter(core::Name("path"));
						if (!path || path->empty()) continue;
						const auto *mode = node->Parameter(core::Name("capture.mode"));
						if (mode && *mode == "every-frame") return "download requested";
						const bool completed = std::any_of(
							Render.State->GraphCaptureReceipts.begin(),
							Render.State->GraphCaptureReceipts.end(),
							[&](const Renderer::Impl::GraphCaptureReceipt &receipt) {
								return receipt.Node == node->Name && receipt.Path == *path;
							}
						);
						if (!completed) return "download requested";
					}
					return {};
				};
				queueFallback = inspectNodes(pipeline->Compiled.Shared, false);
				if (queueFallback.empty()) queueFallback = inspectNodes(pipeline->Compiled.PerView, false);
				if (queueFallback.empty() &&
					pipeline == Render.State->PipelineFor(views[order.back()].Pipeline))
					queueFallback = inspectNodes(pipeline->Compiled.Final, true);
			}
		}
		if (!present && queueFallback.empty())
			Render.State->GpuQueues.Begin(&Render.State->BatchSubmit.Command);
		else if (Render.State->GpuQueues.Api() && !queueFallback.empty())
			Render.State->GpuQueues.ReportPresentationFallback(queueFallback);
		SDL_GPUCommandBuffer *command = nullptr;
		SDL_GPUTexture *swapchain = nullptr;
		uint32_t width = 0;
		uint32_t height = 0;
		bool presentationPrepared = false;
		if (present) {
			if (!Render.State->BeginFrame()) {
				return finish(FrameBatchOutcome::SkippedBeforeAcquisition);
			}
			presentationPrepared = Render.State->PendingPresentationPrepared;
			Render.State->TakeFrame(command, swapchain, width, height);
		} else {
			// `BeginFrame` does this for a frame that is presented, and some hosts never
			// present one.
			gpu::AgeTargets(Render.State->Device);
			command = SDL_AcquireGPUCommandBuffer(Render.State->Device);
			if (command == nullptr) {
				ENGINE_ERROR("SDL_AcquireGPUCommandBuffer (view batch): {}", SDL_GetError());
				return finish(FrameBatchOutcome::SkippedBeforeAcquisition);
			}
		}
		Render.State->BatchSubmit = {command, Renderer::Impl::BatchSubmitStatus::NotAttempted};
		Render.State->BatchSwapchain = swapchain;
		if (swapchain != nullptr && Render.State->GpuQueues.Api() && queueFallback.empty() &&
			!presentationPrepared)
			Render.State->GpuQueues.ReportPresentationFallback("maintenance not ready");
		if (swapchain != nullptr && presentationPrepared && queueFallback.empty()) {
			SDL_GPUCommandBuffer *const presentation = command;
			const auto started =
				Render.State->GpuQueues.BeginPresentation(&Render.State->BatchSubmit.Command, presentation);
			if (started == GpuQueueBatch::PresentationBegin::Active) {
				Render.State->BatchPresentationCommand = presentation;
				command = SDL_AcquireGPUCommandBuffer(Render.State->Device);
				Render.State->BatchSubmit.Command = command;
				if (command == nullptr) {
					Render.State->GpuQueues.Complete(false, false);
					Render.State->BatchSubmit = {};
					Render.State->BatchSwapchain = nullptr;
					Render.State->BatchPresentationCommand = nullptr;
					return finish(FrameBatchOutcome::Aborted);
				}
			} else if (started == GpuQueueBatch::PresentationBegin::Failed) {
				Render.State->BatchSubmit = {};
				Render.State->BatchSwapchain = nullptr;
				Render.State->BatchPresentationCommand = nullptr;
				return finish(FrameBatchOutcome::Aborted);
			} else if (Render.State->GpuQueues.Api()) {
				Render.State->GpuQueues.ReportPresentationFallback("backend admission refused");
			}
		}
		Render.PumpCompute();

		if (swapchain == nullptr && (finalTarget == nullptr || !finalTarget->IsValid())) {
			// A headless Studio has no swapchain and its viewport has no extent
			// until the first interface layout. That frame has nowhere to draw by
			// design. A windowed caller reaching the same state lost its target.
			if (!Render.State->Headless()) {
				ENGINE_ERROR("render batch final view has neither a swapchain nor an offscreen target");
			}
			const bool submitted = Render.State->SubmitFrameBatchCommand(command);
			Render.State->BatchSubmit.Status = submitted ? Renderer::Impl::BatchSubmitStatus::Submitted
														 : Renderer::Impl::BatchSubmitStatus::Failed;
			Render.State->BatchSubmit = {};
			Render.State->BatchSwapchain = nullptr;
			Render.State->BatchPresentationCommand = nullptr;
			return finish(submitted ? FrameBatchOutcome::Submitted : FrameBatchOutcome::Aborted);
		}

		const scene::WorldLighting previousLighting = Render.CurrentLighting();
		struct RestoreLightingOnExit {
			Renderer &Render;
			const scene::WorldLighting &Previous;
			~RestoreLightingOnExit() {
				ENGINE_PROFILE_CAT("FrameBatch::restore lighting", core::ProfileCategory::Render);
				Render.SetLighting(Previous);
			}
		} restoreLighting{Render, previousLighting};
		++Render.State->RenderGeneration;
		Render.State->BatchActive = true;
		Render.State->DiscardPendingGraphHistoryWrites();
		Render.State->DataCaptureSources.clear();
		Render.State->MeshResidencyRecorded = false;
		Render.State->PreparedScopes.Clear();
		Render.State->BatchSun.reset();
		Render.State->BatchFailed = false;
		Render.State->BatchWidth = width;
		Render.State->BatchHeight = height;
		// Plan world residency from every primary view before the first world node runs.
		// Recursive views add their own demand through the conservative planner fallback.
		Render.State->WeatherViews.clear();
		for (const View &view : views) {
			const auto &environment =
				view.OverrideLighting ? view.Lighting.EnvironmentState : previousLighting.EnvironmentState;
			if ((!environment.HasWeatherCompute || !environment.Weather.Enabled) &&
				!DomeCloudCastsShadow(environment) && !EnvironmentModesOf(environment).PlanetClouds)
				continue;
			const uint32_t viewHeight =
				view.Target && view.Target->IsValid() ? view.Target->Height : std::max(height, 1u);
			const float projection =
				view.Projection && (*view.Projection)[2][3] != 0.0f
					? std::abs((*view.Projection)[1][1])
					: 1.0f / std::tan(std::clamp(view.Camera.FieldOfViewRadians, 0.01f, 3.0f) * 0.5f);
			WeatherResidencyView demand;
			demand.View.Key = view.Slot;
			demand.View.CameraPositionMetres = view.VisibilityCameraFrame().Position;
			demand.ProjectionPixelsPerRadian = static_cast<float>(viewHeight) * 0.5f * projection;
			demand.View.PortalRevision = WeatherViewRevision(
				view.CameraCut ? view.CameraTemporalSequence : 0, demand.ProjectionPixelsPerRadian
			);
			demand.MaximumDistanceMetres = std::max(
				view.Camera.FarPlane,
				std::max(environment.Weather.ExtentMetres.X, environment.Weather.ExtentMetres.Z)
			);
			Render.State->WeatherViews.push_back({view.World, demand});
		}
		Render.State->BatchTimingSlot = VulkanTimestamps::NO_SLOT;
		Render.State->BatchDrawsWorld =
			std::ranges::any_of(views, [](const View &view) { return view.Damage.Scene; });

		auto &restorations = scratch.Restorations;
		size_t position = 0;
		for (size_t groupIndex = 0; groupIndex < groups.size() && !Render.State->BatchFailed; groupIndex++) {
			if (test_support::FrameBatchGroupFailure.ArmedWith(static_cast<int64_t>(groupIndex))) {
				// This is deliberately after acquisition and before a group transition,
				// where every batch-owned cleanup obligation is live.
				Render.State->BatchFailed = true;
				break;
			}
			const FrameViewGroup &group = groups[groupIndex];
			for (size_t member = 0; member < group.Views.size(); member++, position++) {
				const size_t viewIndex = group.Views[member];
				const View &source = views[viewIndex];
				const auto pipelineIdentity = Render.ResolvePipelineIdentity(source.Pipeline);
				const ViewMutationIdentity identity{
					.WorldName = std::string(source.WorldName.Text()),
					.SnapshotId = source.SnapshotId,
					.Pipeline = pipelineIdentity ? pipelineIdentity->Name : core::Name{},
					.PipelineRevision = pipelineIdentity ? pipelineIdentity->Revision : 0,
					.ViewSlot = source.Slot,
				};
				const View *active = &source;
				View mutated;
				if (Render.HookBind->HasViewMutation(identity)) {
					mutated = source;
					if (Render.HookBind->ConsumeViewMutation(identity, mutated)) active = &mutated;
				} else if (Render.HookBind->HasViewMutationRestore(identity)) {
					mutated = source;
					mutated.Damage.Scene = true;
					mutated.Damage.Viewport = true;
					mutated.Damage.Environment = true;
					mutated.Damage.Portals = true;
					active = &mutated;
					restorations.push_back(identity);
				}
				// An eye past the middle of a throat looks out of the other mouth.
				const scene::WorldLighting &lit =
					active->OverrideLighting ? active->Lighting : previousLighting;
				std::optional<View> turned;
				std::optional<scene::WormholeEyeState> riding;
				if (lit.WormholeEye.Inside && lit.WormholeEye.Pair < lit.WormholeCount) {
					scene::WormholeEyeState eye = lit.WormholeEye;
					if (const auto turn = TurnToOwnSide(lit.Wormholes[eye.Pair], eye)) {
						turned = *active;
						const auto apply = [&](core::CFrame &frame) {
							frame = core::CFrame(frame.Position, glm::normalize(*turn * frame.Rotation()));
						};
						apply(turned->CameraFrame);
						if (turned->VisibilityFrame) apply(*turned->VisibilityFrame);
						turned->Lighting.WormholeEye = eye;
						riding = eye;
						active = &*turned;
					}
				}
				const View &view = *active;
				Render.State->ActiveDataCaptureSource = {
					view.SnapshotId, view.WorldName, view.CameraFrame, view.Camera
				};
				Render.SetLighting(view.OverrideLighting ? view.Lighting : previousLighting);
				if (riding) Render.State->WormholeEye = *riding;

				Render.State->BatchFirst = position == 0;
				Render.State->BatchFinal = position + 1 == order.size();
				Render.State->BatchShared = member == 0;
				Render.State->BatchViewIndex = viewIndex;
				Render.State->BatchWorldIndex = groupIndex;

				frame.Accumulate(Render.RenderView(
					view.CameraFrame,
					view.Camera,
					view.Instances,
					overlay,
					view.Surfaces,
					gameInterfaceHook,
					Render.State->BatchFinal ? hostOverlayHook : nullptr,
					view.Target,
					view.Slot,
					view,
					view.Particles,
					view.RibbonVertices,
					view.RibbonRuns,
					view.Lights,
					Render.State->BatchFinal && present,
					view.Pipeline,
					view.World
				));
				if (Render.State->BatchFailed) {
					break;
				}
			}
		}
		const bool graphCompleted = frame.Submitted && !Render.State->BatchFailed;

		auto &plannedPipelines = scratch.PlannedPipelines;
		plannedPipelines.reserve(groups.size());
		{
			ENGINE_PROFILE_CAT("FrameBatch::plan pipelines", core::ProfileCategory::Render);
			for (const FrameViewGroup &group : groups) {
				const auto *named =
					static_cast<const Renderer::Impl::InstalledPipeline *>(group.Identity.Pipeline);
				if (named == nullptr || std::find(plannedPipelines.begin(), plannedPipelines.end(), named) !=
											plannedPipelines.end()) {
					continue;
				}
				plannedPipelines.push_back(named);
				uint32_t planWidth = width;
				uint32_t planHeight = height;
				auto &worlds = scratch.Worlds;
				worlds.clear();
				worlds.reserve(views.size());
				for (const View &view : views) {
					if (Render.State->PipelineFor(view.Pipeline) != named) {
						continue;
					}
					worlds.push_back(view.World);
					if (view.Target != nullptr && view.Target->IsValid()) {
						planWidth = std::max(planWidth, view.Target->Width);
						planHeight = std::max(planHeight, view.Target->Height);
					}
				}
				planWidth = std::max(planWidth, 1u);
				planHeight = std::max(planHeight, 1u);

				core::Name offender;
				const FramePlanDiagnosticResult diagnostics = ResolveFramePlanDiagnostics(
					named->Graph,
					named->Schedule,
					named->Revision,
					worlds,
					planWidth,
					planHeight,
					static_cast<uint32_t>(named->Buffers.size()),
					named->PlanDiagnostics,
					offender
				);
				if (diagnostics.Status == graph::ExecutionPlanStatus::Ok) {
					frame.ScheduledReadBytes += diagnostics.Totals.ReadBytes;
					frame.ScheduledWriteBytes += diagnostics.Totals.WriteBytes;
					frame.QueueTransferBytes += diagnostics.Totals.QueueTransferBytes;
					frame.ConcurrentWaves += diagnostics.Totals.ConcurrentWaves;
					frame.TrafficCommandBuffers += diagnostics.Totals.CommandBuffers;
				}
			}
		}

		{
			ENGINE_PROFILE_CAT("FrameBatch::submit command", core::ProfileCategory::Render);
			if (Render.State->BatchSubmit.OwnsCommand()) {
				// The partial command still submits to release its device ownership.
				// Its images retain their fences but cannot certify a completed graph.
				if (!graphCompleted) {
					for (Renderer::Impl::ResourceImageSlot &image : Render.State->GraphResources.Images) {
						if (image.Phase == Renderer::Impl::ResourceImagePhase::Recorded) {
							image.Image.Status = ResourceImageStatus::Failed;
						} else if (image.Phase == Renderer::Impl::ResourceImagePhase::Queued &&
								   std::any_of(views.begin(), views.end(), [&](const View &view) {
									   const auto *pipeline = Render.State->PipelineFor(view.Pipeline);
									   return pipeline && pipeline->Name == image.Image.Request.Pipeline &&
											  view.Slot == image.Image.Request.ViewSlot;
								   })) {
							// A failed earlier node may prevent capture from recording at all.
							// No device work owns this slot, so its failure is ready immediately.
							image.Image.Status = ResourceImageStatus::Failed;
							image.Phase = Renderer::Impl::ResourceImagePhase::Ready;
						}
					}
				}
				const bool submitted =
					Render.State->SubmitFrameBatchCommand(Render.State->BatchSubmit.Command);
				Render.State->BatchSubmit.Status = submitted ? Renderer::Impl::BatchSubmitStatus::Submitted
															 : Renderer::Impl::BatchSubmitStatus::Failed;
				frame.Submitted = submitted;
			}
		}

		bool submitted = false;
		FrameBatchOutcome outcome = FrameBatchOutcome::Aborted;
		{
			ENGINE_PROFILE_CAT("FrameBatch::settle", core::ProfileCategory::Render);
			submitted = Render.State->BatchSubmit.Status == Renderer::Impl::BatchSubmitStatus::Submitted;
			const bool completed = graphCompleted && submitted;
			SDL_GPUCommandBuffer *const terminalCommand = Render.State->BatchSubmit.Command;
			if (completed) {
				Render.State->VisibilityCompleted = Render.State->VisibilityWorking.Snapshot();
				Render.State->CommitPendingGraphHistoryWrites(terminalCommand);
				for (const ViewMutationIdentity &identity : restorations)
					Render.HookBind->CompleteViewMutationRestore(identity);
			} else {
				Render.State->VisibilityWorking.Invalidate();
				Render.State->VisibilityCompleted = {};
				Render.State->DiscardPendingGraphHistoryWrites(terminalCommand);
				Render.State->Timestamps.Abandon(Render.State->BatchTimingSlot);
				if (Render.State->BatchTimingSlot < VulkanTimestamps::SLOTS) {
					Render.State->PendingMarks[Render.State->BatchTimingSlot].clear();
					Render.State->AbandonCaptureTimings(Render.State->BatchTimingSlot);
				}
				Render.State->DropDownloads();
			}
			if (Render.State->BatchSubmit.Status == Renderer::Impl::BatchSubmitStatus::Failed) {
				Render.State->StageProbe.Clear(Render.State->Device);
				ENGINE_ERROR("SDL_SubmitGPUCommandBuffer (view batch): {}", SDL_GetError());
			}
			Render.State->ClearSubmittedGraphHistoryWrites();
			Render.State->CompleteResidentUploads(submitted);
			if (!submitted) Render.State->ForgetSunMaps();

			outcome = completed	  ? FrameBatchOutcome::Submitted
					  : submitted ? FrameBatchOutcome::SubmittedAfterViewFailure
								  : FrameBatchOutcome::Aborted;
			Render.State->StageProbe.Flush(Render.State->Device);
			Render.State->BatchActive = false;
			Render.State->BatchFirst = false;
			Render.State->BatchFinal = false;
			Render.State->BatchShared = false;
			Render.State->PreparedScopes.Clear();
			Render.State->BatchSun.reset();
			Render.State->BatchFailed = false;
			Render.State->BatchSwapchain = nullptr;
			Render.State->BatchPresentationCommand = nullptr;
			Render.State->BatchWidth = 0;
			Render.State->BatchHeight = 0;
			Render.State->BatchTimingSlot = VulkanTimestamps::NO_SLOT;
			Render.State->BatchCaptureTimingRequested = false;
			Render.State->BatchSubmit = {};
		}
		Render.State->GpuQueues.EndScope();
		// Completion callbacks may start another batch after BatchActive is cleared,
		// so this batch's scratch and records are finished with first.
		clearScratch.Clear();
		const FrameBatchResult result = finish(outcome);
		{
			ENGINE_PROFILE_CAT("FrameBatch::complete hooks", core::ProfileCategory::Render);
			if (gameInterfaceHook != nullptr) {
				gameInterfaceHook->CompleteFrame(frame.Submitted);
			}
			if (hostOverlayHook != nullptr && hostOverlayHook != gameInterfaceHook) {
				hostOverlayHook->CompleteFrame(frame.Submitted);
			}
		}
		return result;
	}
}

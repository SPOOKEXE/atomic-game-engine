// PortalImageProducer::Pump, which serves capture requests each frame.
#include "portal/PortalImageProducerState.hpp"

#include <engine/gui/Video.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>

namespace engine::render {
	PortalProducerProgress
	PortalImageProducer::Pump(float frameSeconds, float alpha, Time now, bool destinationPresented) {
		ENGINE_PROFILE_CAT("portal image producer", core::ProfileCategory::Portals);
		auto &state = *State;
		PortalProducerProgress progress;
		if (!Clock(state.LastTime, now) || !std::isfinite(frameSeconds) || frameSeconds < 0 ||
			!std::isfinite(alpha) || alpha < 0 || alpha > 1) {
			return progress;
		}
		if (state.Requests.Channel != PORTAL_REQUEST_CHANNEL ||
			(state.Resident != nullptr && !state.Render.OwnsResident(*state.Resident)) ||
			!Local(state.Universe, state.World, state.Requests)) {
			Clear();
			return progress;
		}
		std::erase_if(state.FailureReplies, [&](Impl::Capture &capture) {
			if (now >= capture.Deadline) {
				++progress.Refused;
				return true;
			}
			return state.Send(capture, progress) != world::PresentationStatus::Full;
		});
		std::erase_if(state.Captures, [&](Impl::Capture &capture) {
			if (capture.Token == 0 && now >= capture.Deadline) {
				state.Cancel(capture);
				++progress.Refused;
				return true;
			}
			if (capture.LayerTokens[0] != 0) {
				if (!state.CollectLayers(capture, now)) return false;
			} else if (capture.Token != 0) {
				auto image = state.Render.TakeResourceImage(capture.Token);
				if (!image && now < capture.Deadline) {
					return false;
				}
				if (image && image->Status == ResourceImageStatus::Ok) {
					capture.Reply.Status = PortalImageStatus::Ok;
					capture.Reply.Width = image->Width;
					capture.Reply.Height = image->Height;
					capture.Reply.RowStride = image->RowStride;
					capture.Reply.Pixels = std::move(image->Pixels);
					capture.Reply.PixelHash = assets::Hasher::Of(capture.Reply.Pixels);
					capture.Reply.Depth = std::move(image->Depth);
					if (!capture.Reply.Depth.empty())
						capture.Reply.DepthHash = assets::Hasher::Of(capture.Reply.Depth);
				} else {
					state.Render.CancelResourceImage(capture.Token);
					capture.Reply.Status = PortalImageStatus::Failed;
					capture.Reply.Diagnostic =
						image ? "destination graph capture failed" : "destination capture expired";
				}
				capture.Token = 0;
			}
			const auto status = state.Send(capture, progress);
			const bool retire = status != world::PresentationStatus::Full || now >= capture.Deadline;
			if (retire) state.Cancel(capture);
			return retire;
		});
		using Job = Impl::Job;
		std::vector<Job *> jobs;
		for (size_t slot = 0; slot < state.Pending.size(); ++slot) {
			auto &pending = state.Pending[slot];
			if (!pending.Work) continue;
			auto &job = *pending.Work;
			const bool expired = now >= job.Output.Deadline;
			const auto requester = state.Universe.LookupPresentation(
				state.Universe.Find(core::Name(job.Output.ReplyTo.World)), job.Output.ReplyTo.Channel
			);
			if (expired || requester != job.Output.ReplyTo) {
				job.Output.Reply.Status = PortalImageStatus::Unavailable;
				job.Output.Reply.Diagnostic =
					expired ? "destination capture expired" : "destination requester retired";
				if (state.EyeDiagnostic && state.EyeDiagnosticCount++ < 64)
					ENGINE_WARN(
						"portal eye producer job ended world={} reason={} reply_to={}/{}/{}/{} "
						"current={}/{}/{}/{}",
						state.Requests.World,
						expired ? "expired" : "requester-retired",
						job.Output.ReplyTo.World,
						job.Output.ReplyTo.Channel,
						job.Output.ReplyTo.Session,
						job.Output.ReplyTo.Generation,
						requester.World,
						requester.Channel,
						requester.Session,
						requester.Generation
					);
				state.SendFailure(job.Output, progress);
				state.Finish(slot);
				continue;
			}
			job.Waiting = false;
			jobs.push_back(&job);
		}
		for (auto &message : state.Universe.TakePresentation(state.Requests)) {
			++progress.Requests;
			PortalImageRequest request;
			std::string error;
			if (!ReplySlot(message.From.Channel) ||
				!DecodePortalImageRequest(message.Payload, request, error) ||
				request.Key.RequestId != message.Correlation) {
				if (state.EyeDiagnostic && state.EyeDiagnosticCount++ < 64)
					ENGINE_WARN(
						"portal eye producer decode refused world={} correlation={} from={} reason={}",
						state.Requests.World,
						message.Correlation,
						message.From.Channel,
						error
					);
				++progress.Refused;
				continue;
			}
			if (state.EyeDiagnostic && request.Key.PortalKey == "viewport-eye" &&
				state.EyeDiagnosticCount++ < 64)
				ENGINE_WARN(
					"portal eye producer received world={} request={} from={} eye_player={}",
					state.Requests.World,
					request.Key.RequestId,
					message.From.Channel,
					request.EyePlayer
				);
			Impl::Capture capture;
			capture.ReplyTo = std::move(message.From);
			capture.WorldProvenanceComplete = request.RecursionDepth == 0;
			if (request.Entrance && !request.Entrance->SourceWorld.empty())
				Impl::RetainWorld(capture, request.Entrance->SourceWorld);
			state.RetainContentWorlds(capture);
			capture.Reply.Key = request.Key;
			capture.Reply.Scope = request.Scope;
			capture.TransferEye = request.TransferEye;
			if (request.TransferEye) core::Metrics::Count("render.portal.transfer-eye.received", 1);
			capture.Deadline = now + CAPTURE_TIMEOUT;
			ENGINE_TRACE(
				"portal image producer received: {} {} request {}",
				capture.ReplyTo.Channel,
				state.Requests.World,
				request.Key.RequestId
			);
			View view;
			const auto published = PublishedEndpoint(state.EndpointBindings, Borrow(state.Requests));
			capture.Producer = {
				std::string(published.World),
				std::string(published.Channel),
				published.Session,
				published.Generation
			};
			if (request.OrderedLayers && request.RecursionDepth != 0 && state.EndpointBindings &&
				std::none_of(
					state.EndpointBindings->Exports.begin(),
					state.EndpointBindings->Exports.end(),
					[&](const auto &pair) { return pair.Local == state.Requests; }
				)) {
				capture.Reply.Status = PortalImageStatus::Unavailable;
				capture.Reply.Diagnostic = "delegated capture endpoint binding unavailable";
				state.SendFailure(capture, progress);
				continue;
			}
			if (request.RecursionDepth > MAX_PORTAL_DEPTH ||
				(request.Scope != PortalImageScope::CompleteWorld && !request.OrderedLayers &&
				 request.RecursionDepth != 0) ||
				!ResolvePortalCaptureCamera(
					{request.Position, request.Orientation, request.Frustum, request.ClipPlane},
					request.Projection,
					view
				)) {
				capture.Reply.Status = PortalImageStatus::Unsupported;
				capture.Reply.Diagnostic = "unsupported recursion depth or camera clip plane";
				state.SendFailure(capture, progress);
				continue;
			}
			const auto freeSlot =
				std::find_if(state.Pending.begin(), state.Pending.end(), [](const auto &slot) {
					return !slot.Work;
				});
			if (freeSlot == state.Pending.end()) {
				capture.Reply.Status = PortalImageStatus::BudgetExceeded;
				capture.Reply.Diagnostic = "destination capture queue is full";
				state.SendFailure(capture, progress);
				continue;
			}
			const size_t slot = size_t(freeSlot - state.Pending.begin());
			freeSlot->Work.emplace(Job{});
			auto &job = *freeSlot->Work;
			job.Request = std::move(request);
			job.Output = std::move(capture);
			job.Viewpoint = std::move(view);
			job.Slot = slot;
			if (job.Request.OrderedLayers && job.Request.RecursionDepth != 0) {
				job.Output.Tree.emplace();
				job.Output.Tree->Nodes.push_back(
					{{std::string(published.World),
					  std::string(published.Channel),
					  published.Session,
					  published.Generation},
					 {job.Request.Position,
					  job.Request.Orientation,
					  job.Request.Frustum,
					  job.Request.ClipPlane,
					  job.Request.Projection},
					 {}}
				);
			}
			jobs.push_back(&job);
		}
		if (jobs.empty()) {
			return progress;
		}
		for (auto *entry : jobs) {
			auto &job = *entry;
			const auto profile = CaptureProfile(job.Request);
			if (!state.PipelineReady[profile]) {
				state.PipelineReady[profile] =
					InstallCapture(state.Render, job.Request.Scope, job.Request.OrderedLayers);
			}
		}
		std::erase_if(jobs, [&](Job *entry) {
			auto &job = *entry;
			if (!job.Failure.empty()) {
				job.Output.Reply.Status = PortalImageStatus::Unavailable;
				job.Output.Reply.Diagnostic = job.Failure;
				state.SendFailure(job.Output, progress);
				state.Finish(job.Slot);
				return true;
			}
			if (state.PipelineReady[CaptureProfile(job.Request)]) {
				return false;
			}
			job.Output.Reply.Status = PortalImageStatus::Unavailable;
			job.Output.Reply.Diagnostic = "destination renderer capture pipeline unavailable";
			state.SendFailure(job.Output, progress);
			state.Finish(job.Slot);
			return true;
		});
		if (jobs.empty()) {
			return progress;
		}
		if (state.Shaders == nullptr) {
			state.OwnedShaders = std::make_unique<ShaderLibrary>();
			state.Shaders = state.OwnedShaders.get();
		}
		for (size_t index = 0; index < jobs.size(); ++index) {
			auto &frame = state.Frames[index];
			if ((jobs[index]->Request.Scope != PortalImageScope::CompleteWorld &&
				 !jobs[index]->Request.OrderedLayers) ||
				frame.InterfaceReady || !state.Render.HasDevice()) {
				continue;
			}
			frame.InterfaceReady = state.Render.InitialiseInterface(frame.Interface);
			frame.Interface.SetImageSource([&state, source = &frame](const core::Name &name) {
				const auto text = name.Text();
				const core::Name owner =
					text.starts_with("imagegraph-instance://") || text.starts_with("editable-image://") ||
							scene::IsRenderCameraContent(text) || text.starts_with(gui::VIDEO_TEXTURE_PREFIX)
						? state.OwnerName
						: state.ContentOwner;
				InterfaceImage image;
				image.Texture = state.Render.TextureHandle(name, owner);
				image.SampledSRGB = state.Render.RendererRef().TextureSamplesSRGB(name, owner);
				image.Cell = state.Render.TextureCell(name, source->PresentationSeconds, owner);
				state.Render.TextureSize(name, image.Width, image.Height, owner);
				return image;
			});
		}
		const world::Presentation presentation{state.World, frameSeconds, alpha};
		const bool presented =
			destinationPresented || state.Universe.PresentMany(std::span(&presentation, 1)) == 1;
		auto &instances = state.WorldFrame.Instances;
		auto &joints = state.WorldFrame.Joints;
		instances.clear();
		joints.clear();
		scene::WorldLighting lighting;
		uint64_t tick = 0, identity = 0;
		RegisterPresentationComponents();
		effects::RegisterEffectComponents();
		gui::RegisterGuiComponents();
		const bool copied = presented && state.Universe.Enter(state.World, [&](ecs::Store &store) {
			// Prepare once for this batch, before lookups and capture renewal compare resources.
			state.EditableImages.Refresh(store, state.Render.RendererRef(), state.OwnerName);
			state.EditableMeshes.Refresh(store, state.Render.RendererRef(), state.ContentOwner);
			PrepareWorldShaders(
				store,
				state.ContentOwner,
				*state.Shaders,
				state.Render.RendererRef(),
				nullptr,
				state.PostProcessing
			);
			gui::DemandedShaders(store, state.GuiShaders);
			state.GuiShaderSignature = 0;
			for (const auto name : state.GuiShaders) {
				state.GuiShaderSignature = scene::MixSignature(state.GuiShaderSignature, name.Id());
				const auto *module = state.Shaders->Find(name, state.ContentOwner);
				if (module == nullptr) continue;
				for (const auto byte : module->CodeHash.Digest)
					state.GuiShaderSignature = scene::MixSignature(state.GuiShaderSignature, byte);
			}
			for (size_t index = 0; index < jobs.size(); ++index) {
				auto &frame = state.Frames[index];
				if (frame.InterfaceReady)
					frame.Interface.RefreshShaders(state.GuiShaders, *state.Shaders, state.ContentOwner);
			}

			if (store.Resource<DrawList>() == nullptr) {
				store.SetResource(DrawList{});
			}
			// Replica presentation already sampled its received snapshots. Rebuilding
			// from ECS transforms here would replace that pose with the latest packet.
			if (!destinationPresented && !store.AdoptOnly()) {
				scene::SyncRendered(store);
				CollectInstances(store);
			}
			CollectWorldView(store, state.OwnerName, state.WorldFrame);
			lighting = state.WorldFrame.Lighting;
			tick = state.WorldFrame.Tick;
			identity = state.WorldFrame.Identity;

			for (size_t index = 0; index < jobs.size(); ++index) {
				auto &frame = state.Frames[index];
				auto &view = jobs[index]->Viewpoint;
				frame.PresentationSeconds = PortalPresentationSeconds(state.WorldFrame.Seconds, std::nullopt);
				auto &job = *jobs[index];
				job.ViewPrepared = false;
				view.World = state.World.Index;
				view.WorldName = state.OwnerName;
				view.ContentOwner = state.ContentOwner;
				view.ForeignContentOwners = state.ForeignContentOwners;
				view.EyePlayer.reset();
				if (!job.Request.EyePlayer.empty()) {
					int64_t player = 0;
					const auto &text = job.Request.EyePlayer;
					std::from_chars(text.data(), text.data() + text.size(), player);
					view.EyePlayer = player;
				}
				ResolveEyeBody(store, view);
				view.Instances = instances;
				view.JointFrames = joints;
				if (!job.Collected) {
					job.Collected = true;
					job.LocalPixels = job.Request.PixelBudget - uint64_t(job.Request.Width) *
																	job.Request.Height *
																	(job.Request.OrderedLayers ? 4 : 1);
				}

				CollectSurfaceViews(store, frame.Surfaces, &view, state.WorldFrame.Slots);
				if (job.Request.OrderedLayers && job.Request.RecursionDepth != 0 && !frame.Surfaces.empty()) {
					job.Failure = "ordered capture tree cannot represent local reflected surfaces";
					job.FailureStatus = PortalImageStatus::Unsupported;
				}
				if (!job.Failure.empty()) continue;
				job.ViewPrepared = true;
				core::Metrics::Count("render.portal_snapshot.prepared_views", 1);
				const core::Vector2 extent{
					float(jobs[index]->Request.Width), float(jobs[index]->Request.Height)
				};
				CollectWorldCamera(
					store, view, extent, frame.Camera, false, frame.Interface.FontPackageForCompile()
				);
			}
		}) == world::WorldStatus::Ok;
		size_t copiedBytes =
			instances.size() * sizeof(scene::DrawInstance) + joints.size() * sizeof(core::CFrame);
		for (size_t index = 0; index < jobs.size(); ++index) {
			const auto &frame = state.Frames[index];
			copiedBytes += frame.Surfaces.size() * sizeof(SurfaceView);
			if (jobs[index]->ViewPrepared)
				copiedBytes += frame.Camera.Lights.size() * sizeof(SceneLight) +
							   frame.Camera.Ribbons.Vertices.size() * sizeof(effects::RibbonVertex) +
							   frame.Camera.Ribbons.Runs.size() * sizeof(effects::RibbonRun) +
							   frame.Camera.SpatialCollectors.size() * sizeof(SpatialCollector);
		}
		copiedBytes += state.WorldFrame.Particles.Blocks.size() * sizeof(effects::EmitterBlock) +
					   state.WorldFrame.Particles.SpawnStates.size() * sizeof(effects::EmitterSpawnState) +
					   state.WorldFrame.Particles.RuntimeStates.size() * sizeof(effects::EmitterRuntime) +
					   state.WorldFrame.Decals.Instances.size() * sizeof(effects::DecalInstance);
		if (copied) {
			copiedBytes += sizeof(lighting);
		}
		core::Metrics::Count("render.portal_snapshot.bytes", copiedBytes);
		for (size_t index = 0; index < jobs.size(); ++index) {
			auto &job = *jobs[index];
			if (!copied) {
				job.Output.Reply.Status = PortalImageStatus::Unavailable;
				job.Output.Reply.Diagnostic = "destination world presentation unavailable";
				state.SendFailure(job.Output, progress);
				continue;
			}
			if (!job.Failure.empty()) {
				job.Waiting = false;
				job.Output.Reply.Status = job.FailureStatus;
				job.Output.Reply.Diagnostic = job.Failure;
				state.SendFailure(job.Output, progress);
				continue;
			}
			if (job.Waiting || state.Captures.size() >= MAX_CAPTURES || progress.Rendered >= MAX_CAPTURES) {
				job.Waiting = true;
				continue;
			}
			auto &view = job.Viewpoint;
			SceneTarget target{job.Request.Width, job.Request.Height};
			view.Target = &target;
			view.World = state.World.Index;
			view.WorldName = state.OwnerName;
			view.ContentOwner = state.ContentOwner;
			view.ForeignContentOwners = state.ForeignContentOwners;
			view.Pipeline = CapturePipeline(job.Request.Scope, job.Request.OrderedLayers);
			view.Instances = instances;
			view.JointFrames = joints;
			std::vector<scene::DrawInstance> joinedInstances;
			std::vector<core::CFrame> joinedJoints;
			PortalDrawSelection bodySelection{job.Request.EyePlayer, {}};
			view.EyeHiddenRows = {};
			if (!job.Request.Geometry.empty()) {
				PortalGeometry packet;
				std::string packetError;
				if (!DecodePortalGeometry(job.Request.Geometry, packet, packetError)) {
					job.Output.Reply.Status = PortalImageStatus::Failed;
					job.Output.Reply.Diagnostic = std::move(packetError);
					state.SendFailure(job.Output, progress);
					continue;
				}
				state.Frames[index].PresentationSeconds = PortalPresentationSeconds(
					state.Frames[index].PresentationSeconds, packet.PresentationSeconds
				);
				joinedInstances.assign(view.Instances.begin(), view.Instances.end());
				joinedJoints = joints;
				std::string error;
				bool appended = false;
				const auto entered = state.Universe.Enter(state.World, [&](ecs::Store &store) {
					appended = AppendPortalDraws(
						job.Request.Geometry,
						core::Name(job.Output.ReplyTo.World),
						joinedInstances,
						joinedJoints,
						error,
						&bodySelection,
						&store
					);
				});
				if (entered != world::WorldStatus::Ok || !appended) {
					if (error.empty()) error = "portal geometry destination unavailable";
					job.Output.Reply.Status = PortalImageStatus::Failed;
					job.Output.Reply.Diagnostic = std::move(error);
					state.SendFailure(job.Output, progress);
					continue;
				}
				view.Instances = joinedInstances;
				view.JointFrames = joinedJoints;
				view.EyeHiddenRows = bodySelection.Hidden;
				core::Metrics::Count("render.portal_geometry.bytes", job.Request.Geometry.size());
				core::Metrics::Count("render.portal_geometry.rows", bodySelection.Appended);
				core::Metrics::Count("render.portal_geometry.replaced", bodySelection.Replaced);
			}
			view.Lights = state.Frames[index].Camera.Lights;
			view.LensTimeSeconds = static_cast<float>(state.Frames[index].PresentationSeconds);
			view.Lighting = lighting;
			view.OverrideLighting = true;
			// Paint on surfaces, so every capture that has the surfaces has them.
			view.Decals = &state.WorldFrame.Decals;

			FrameOverlayHook *interface = nullptr;
			if (CaptureIncludesWorldEffects(job.Request.Scope, job.Request.OrderedLayers)) {
				view.Surfaces = state.Frames[index].Surfaces;
				view.Particles = state.WorldFrame.Particles.Batches;
				view.ParticleRevision = state.WorldFrame.Particles.Revision;
				view.ParticleLayoutRevision = state.WorldFrame.Particles.LayoutRevision;
				view.ParticleResidentRevision = state.WorldFrame.Particles.ResidentRevision;
				view.ParticleBlocks = state.WorldFrame.Particles.BlockCount;
				view.ParticlePool = state.WorldFrame.Particles.Pool;
				view.ParticleDelta = index == 0 ? frameSeconds : 0;
				view.ParticleOrigin = state.WorldFrame.Particles.Origin;
				view.ParticleBirths = state.WorldFrame.Particles.Births;
				view.RibbonVertices = state.Frames[index].Camera.Ribbons.Vertices;
				view.RibbonRuns = state.Frames[index].Camera.Ribbons.Runs;
				view.RibbonFaces = &state.Frames[index].Camera.Ribbons.Faces;
				view.SurfaceBudget = View::SurfaceCaptureBudget{job.Request.RecursionDepth, job.LocalPixels};
			}
			if (job.Request.Scope == PortalImageScope::CompleteWorld || job.Request.OrderedLayers) {
				auto &frame = state.Frames[index];
				if (!frame.Camera.SpatialCommands.Commands.empty()) {
					if (!frame.InterfaceReady) {
						job.Output.Reply.Status = PortalImageStatus::Unavailable;
						job.Output.Reply.Diagnostic = "destination spatial interface unavailable";
						state.SendFailure(job.Output, progress);
						continue;
					}
					const core::Vector2 extent{float(job.Request.Width), float(job.Request.Height)};
					frame.Interface.SetContentOwner(state.ContentOwner);
					frame.Interface.Submit(frame.Camera, extent, extent);
					interface = &frame.Interface;
				}
			}

			ScenePresentationState signatureState;
			signatureState.Lighting = lighting;
			signatureState.Resources = scene::MixSignature(identity, state.Render.ResourceRevision());
			if (job.Request.Scope == PortalImageScope::CompleteWorld || job.Request.OrderedLayers)
				signatureState.Resources =
					scene::MixSignature(signatureState.Resources, state.GuiShaderSignature);
			signatureState.Resources = scene::MixSignature(signatureState.Resources, state.ContentOwner.Id());
			for (const WorldContentOwner &binding : state.ForeignContentOwners) {
				signatureState.Resources = scene::MixSignature(signatureState.Resources, binding.World.Id());
				signatureState.Resources = scene::MixSignature(signatureState.Resources, binding.Owner.Id());
			}
			signatureState.Animation = scene::MixSignature(
				state.Frames[index].Camera.Compiled.Signature(),
				state.Render.TextureAnimationSignature(state.Frames[index].PresentationSeconds)
			);
			const bool shaderClock =
				lighting.ShaderLensCount != 0 ||
				state.Render.PostProcessShaderName(state.ContentOwner).IsValid() ||
				std::any_of(view.Instances.begin(), view.Instances.end(), [](const auto &row) {
					return row.Shader.IsValid();
				});
			if (shaderClock) {
				signatureState.Animation = scene::MixSignature(
					signatureState.Animation, std::bit_cast<uint64_t>(state.Frames[index].PresentationSeconds)
				);
			}
			job.Output.Reply.CaptureTick = tick;
			ENGINE_TRACE(
				"portal image prepared: world {} request {} channel {} tick {} rows {} native-rig rows {} "
				"eye {} camera "
				"{},{},{}",
				state.OwnerName.Text(),
				job.Request.Key.RequestId,
				job.Output.ReplyTo.Channel,
				tick,
				view.Instances.size(),
				std::count_if(
					view.Instances.begin(), view.Instances.end(), [](const auto &row) { return row.Rig != 0; }
				),
				job.Request.EyePlayer,
				view.CameraFrame.Position.X,
				view.CameraFrame.Position.Y,
				view.CameraFrame.Position.Z
			);
			job.Output.Reply.ContentRevision = ScenePresentationSignature(view, signatureState);
			// A complete capture can contain only spatial UI. The scene signature
			// excludes that layer, but its images still depend on residency and time.
			job.Output.Reply.ContentRevision =
				scene::MixSignature(job.Output.Reply.ContentRevision, signatureState.Resources);
			job.Output.Reply.ContentRevision =
				scene::MixSignature(job.Output.Reply.ContentRevision, signatureState.Animation);
			// These are process-local presentation signatures, not serialized ECS identities.
			// The outer endpoint incarnation scopes them to this producer.
			job.Output.Reply.LightingRevision =
				LightingPresentationSignature(lighting, state.Frames[index].Camera.Lights);
			job.Output.Reply.CaptureLighting = PortalCaptureLighting{
				{lighting.Direction.X, lighting.Direction.Y, lighting.Direction.Z},
				{lighting.Ambient.R, lighting.Ambient.G, lighting.Ambient.B},
				{lighting.OutdoorAmbient.R, lighting.OutdoorAmbient.G, lighting.OutdoorAmbient.B},
				{lighting.Direct.R, lighting.Direct.G, lighting.Direct.B}
			};
			static_assert(MAX_PORTAL_CAPTURE_LIGHTS == MAX_SCENE_LIGHTS);
			auto &capturedLighting = *job.Output.Reply.CaptureLighting;
			capturedLighting.FogColour = {lighting.FogColor.R, lighting.FogColor.G, lighting.FogColor.B};
			capturedLighting.FogStart = lighting.FogStart;
			capturedLighting.FogEnd = lighting.FogEnd;
			capturedLighting.HazeDistance = lighting.HazeDistance;
			capturedLighting.LightCount =
				static_cast<uint8_t>(std::min(view.Lights.size(), MAX_SCENE_LIGHTS));
			for (size_t lightIndex = 0; lightIndex < capturedLighting.LightCount; ++lightIndex) {
				const auto &light = view.Lights[lightIndex];
				capturedLighting.Lights[lightIndex] = {
					{light.Position.X, light.Position.Y, light.Position.Z},
					light.Range,
					{light.Colour.R, light.Colour.G, light.Colour.B},
					{light.Direction.X, light.Direction.Y, light.Direction.Z},
					light.ConeCosine
				};
			}
			if (!ResolvePortalCaptureLighting(capturedLighting, view, state.Frames[index].Camera.Lights)) {
				job.Output.Reply.Status = PortalImageStatus::Failed;
				job.Output.Reply.Diagnostic = "invalid destination capture lighting";
				state.SendFailure(job.Output, progress);
				continue;
			}
			if (job.Request.OrderedLayers && lighting.ShaderLensCount != 0) {
				static_assert(MAX_PORTAL_CAPTURE_LENSES == scene::MAX_SCENE_SHADER_LENSES);
				auto &capturedLenses = job.Output.Lenses;
				capturedLenses.TimeSeconds = static_cast<float>(state.Frames[index].PresentationSeconds);
				bool programsAvailable = true;
				size_t programBytes = 0;
				for (size_t lensIndex = 0; lensIndex < lighting.ShaderLensCount; ++lensIndex) {
					const auto &lens = lighting.ShaderLenses[lensIndex];
					const auto hash = state.Render.LensShaderHash(lens.Shader, state.ContentOwner);
					const auto *program = state.Shaders->FindLens(lens.Shader, state.ContentOwner);
					if (!program || hash.IsZero() || program->CodeHash != hash || program->SpirV.empty()) {
						programsAvailable = false;
						break;
					}
					const bool capturedProgram = std::any_of(
						capturedLenses.Programs.begin(),
						capturedLenses.Programs.end(),
						[&](const auto &entry) { return entry.Hash == hash; }
					);
					if (!capturedProgram) {
						if (program->SpirV.size() >
							(MAX_PORTAL_CAPTURE_LENS_PROGRAM_BYTES - programBytes) / sizeof(uint32_t)) {
							programsAvailable = false;
							break;
						}
						programBytes += program->SpirV.size() * sizeof(uint32_t);
						capturedLenses.Programs.push_back({hash, program->SpirV});
					}
					capturedLenses.Entries.push_back(
						PortalCaptureLens{
							.Position = {lens.Frame.Position.X, lens.Frame.Position.Y, lens.Frame.Position.Z},
							.Orientation =
								{lens.Frame.QuaternionX,
								 lens.Frame.QuaternionY,
								 lens.Frame.QuaternionZ,
								 lens.Frame.QuaternionW},
							.Shader = std::string(lens.Shader.Text()),
							.ProgramHash = hash,
							.Radius = lens.Radius,
							.InnerRadius = lens.InnerRadius,
							.Falloff = lens.Falloff,
							.Strength = lens.Strength,
							.Spin = lens.Spin,
							.Priority = lens.Priority,
							.Shape = static_cast<uint8_t>(lens.Shape),
							.Colour = {lens.Colour.R, lens.Colour.G, lens.Colour.B}
						}
					);
				}
				if (!programsAvailable || !ValidPortalCaptureLenses(capturedLenses)) {
					job.Output.Reply.Status = PortalImageStatus::Unavailable;
					job.Output.Reply.Diagnostic = "destination lens program or parameters unavailable";
					state.SendFailure(job.Output, progress);
					continue;
				}
			}
			state.RetainContentWorlds(job.Output);
			if (!job.Output.Tree) job.Output.WorldProvenanceComplete = true;
			if (job.Request.KnownImage &&
				job.Request.KnownImage->ContentRevision == job.Output.Reply.ContentRevision &&
				job.Request.KnownImage->LightingRevision == job.Output.Reply.LightingRevision) {
				const PortalResidentReceipt receipt{
					job.Request.Key,
					job.Request.Scope,
					tick,
					job.Output.Reply.ContentRevision,
					job.Output.Reply.LightingRevision,
					job.Request.Width,
					job.Request.Height,
					job.Output.Reply.CaptureLighting
				};
				std::string error;
				if (EncodePortalImageRenewal(receipt, job.Output.Wire, error)) {
					++progress.Reused;
					core::Metrics::Count("render.portal_images.renewed", 1);
					const auto sent = state.Send(job.Output, progress);
					if (sent == world::PresentationStatus::Full)
						state.Captures.push_back(std::move(job.Output));
					continue;
				}
			}
			const bool resident =
				!job.Request.OrderedLayers && state.Resident != nullptr &&
				state.Resident->Contains(job.Output.ReplyTo, state.Requests, job.Request, now);
			if (job.Request.OrderedLayers) {
				std::array nodes{
					CaptureNode(),
					LayerCaptureNode(0),
					LayerCaptureNode(1),
					LayerCaptureNode(2),
					core::Name("portal-overlay-export")
				};
				const bool overlay = interface && interface->HasWorldOverlay();
				const size_t colourCount = overlay ? 5 : 4;
				const size_t count = colourCount;
				const uint64_t chargedPixels = uint64_t(job.Request.Width) * job.Request.Height * colourCount;
				if (chargedPixels > job.Request.PixelBudget) {
					job.Output.Reply.Status = PortalImageStatus::BudgetExceeded;
					job.Output.Reply.Diagnostic = "destination spatial overlay exceeds capture pixel budget";
					state.SendFailure(job.Output, progress);
					continue;
				}
				std::array<uint64_t, 5> tokens{};
				if (state.Render.QueueResourceImages(
						view.Pipeline,
						std::span(nodes).first(count),
						view.Slot,
						ResourceImageDelivery::CopiedPixels,
						std::span(tokens).first(count)
					)) {
					job.Output.Token = tokens[0];
					std::copy_n(
						tokens.begin() + 1, job.Output.LayerTokens.size(), job.Output.LayerTokens.begin()
					);
					job.Output.OverlayToken = overlay ? tokens[4] : 0;
				}
			} else {
				job.Output.Token = state.Render.QueueResourceImage(
					view.Pipeline,
					CaptureNode(),
					view.Slot,
					resident ? ResourceImageDelivery::Resident : ResourceImageDelivery::CopiedPixels
				);
			}
			if (job.Output.Token == 0) {
				job.Output.Reply.Status = PortalImageStatus::BudgetExceeded;
				job.Output.Reply.Diagnostic = "renderer image export queue refused capture";
				state.SendFailure(job.Output, progress);
				continue;
			}
			if (state.EyeDiagnostic && job.Request.Key.PortalKey == "viewport-eye" &&
				state.EyeDiagnosticCount++ < 64)
				ENGINE_WARN(
					"portal eye producer queued world={} request={} token={} rows={} eye_rig={}",
					state.Requests.World,
					job.Request.Key.RequestId,
					job.Output.Token,
					view.Instances.size(),
					view.EyeRig
				);
			OverlayImage overlay;
			state.Render.SetAnimationTime(state.Frames[index].PresentationSeconds);
			const auto rendered = state.Render.RenderViews(std::span(&view, 1), overlay, interface, false);
			if (rendered.SurfaceBudgetExceeded) {
				state.Cancel(job.Output);
				job.Output.Reply.Status = PortalImageStatus::BudgetExceeded;
				job.Output.Reply.Diagnostic = "visible destination surfaces exceeded capture budget";
				state.SendFailure(job.Output, progress);
				continue;
			}
			++progress.Rendered;
			if (resident) {
				const PortalResidentReceipt receipt{
					job.Request.Key,
					job.Request.Scope,
					tick,
					job.Output.Reply.ContentRevision,
					job.Output.Reply.LightingRevision,
					job.Request.Width,
					job.Request.Height,
					job.Output.Reply.CaptureLighting
				};
				std::string error;
				if (!EncodePortalResidentReceipt(receipt, job.Output.Wire, error) ||
					!state.Resident->Publish(
						job.Output.ReplyTo, state.Requests, receipt, job.Output.Token, now
					)) {
					state.Render.CancelResourceImage(job.Output.Token);
					job.Output.Wire.clear();
					job.Output.Reply.Status = PortalImageStatus::Failed;
					job.Output.Reply.Diagnostic = "resident capture receipt refused";
				}
				job.Output.Token = 0;
				const auto sent = state.Send(job.Output, progress);
				if (sent != world::PresentationStatus::Full) {
					continue;
				}
			}
			state.Captures.push_back(std::move(job.Output));
		}
		for (const auto *job : jobs) {
			if (!job->Waiting) state.Finish(job->Slot);
		}
		return progress;
	}
}

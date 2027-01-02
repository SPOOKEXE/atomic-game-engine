#include "FrameObservation.hpp"
#include "PortalReadiness.hpp"
#include "RouteEndpoint.hpp"

#include <engine/assets/Packaged.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/game/ViewerLocale.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/render/weather/SurfaceWetness.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <client/Client.hpp>
#include <client/ContentDemand.hpp>
#include <client/Replicated.hpp>
#include <client/Scene.hpp>
#include <limits>

namespace client {
	// Client composes its displayed worlds in slot zero. Slot one is reserved
	// for the staged successor and retires with that replica.
	static constexpr size_t PORTAL_SUCCESSOR_VIEW = 1;
	// Whole-eye replies belong to the viewport lifetime, not its current body replica.
	static constexpr size_t PORTAL_EYE_VIEW = 2;
	// The arrived eye staged for adoption has a different capture owner from the
	// successor readiness image and the displayed view.
	static constexpr size_t PORTAL_TRAILING_VIEW = 4;
	static constexpr size_t PORTAL_OBSERVATION_VIEW = 5;

	std::optional<PortalReadinessReservation> PortalPrewarmReservation(const Options &settings) {
		const uint32_t width = static_cast<uint32_t>(std::max(settings.Width, 1));
		const uint32_t height = static_cast<uint32_t>(std::max(settings.Height, 1));
		return PortalReadinessReservation::ForRgba16fEyes(
			width, height, static_cast<uint64_t>(settings.PortalReadinessAssetUploadBytes)
		);
	}

	void Client::DropPortalObservation() {
		if (!PortalPrevious) return;
		if (PortalDrawing == &PortalPrevious->View) PortalDrawing = nullptr;
		if (PortalImages) PortalImages->RemoveViewport(PORTAL_OBSERVATION_VIEW);
		const auto world = PortalPrevious->World;
		PortalPrevious.reset();
		DropPortalReplica(world);
	}

	void Client::PumpPortalObservation(double nowSeconds) {
		if (!PortalPrevious) return;
		ENGINE_PROFILE_CAT("client portal observation", engine::core::ProfileCategory::Portals);
		auto &observation = *PortalPrevious;
		Universe_->Enter(observation.World, [&](engine::ecs::Store &store) {
			observation.Connection->Poll(store, nowSeconds);
			RecordReplicatedTick(
				store, observation.Connection->Applied(), observation.Connection->PublicationRevision()
			);
		});
		observation.Connection->Advance(nowSeconds);
		if (!observation.Connection->Live() || observation.Connection->Rejected()) DropPortalObservation();
	}

	void Client::RetainPortalObservation(engine::world::WorldId world) {
		using namespace engine;
		DropPortalObservation();
		PortalPrevious = std::make_unique<PortalObservation>();
		auto &observation = *PortalPrevious;
		observation.World = world;
		// The hold redraws the source route for the adoption frame, so it applies only
		// when the display last drew that world. When it already drew the arrived eye,
		// holding would swap that frame for the source world's view: a frame with
		// neither the body nor the pane's image.
		observation.HoldDisplayEye = DisplayedWorld == Universe_->NameOf(world);
		observation.View.Pipeline = PipelineSelected;
		observation.Socket = std::move(Socket);
		observation.Connection = std::move(Connection);
		observation.Content = std::move(ContentState);
		ContentState = std::make_unique<ContentSession>();
		observation.Connection->SetForeign({});
		// The scripts that would hear them stop with this world.
		if (const size_t held = observation.Connection->TakeHeld().size(); held > 0)
			ENGINE_INFO("portal observation left {} messages with the world they were for", held);
		observation.Connection->OnUserMessage([this,
											   observed = &observation](std::span<const std::byte> bytes) {
			game::ContentDirectory directory;
			if (game::DecodeContentDirectory(bytes, directory)) {
				AdoptContentDirectory(*observed->Content, directory);
				return;
			}
			if (observed->Content->Relay) (void)observed->Content->Relay->Receive(bytes);
		});
		bool scriptsStopped = false;
		Universe_->Enter(world, [&](ecs::Store &store, ecs::Scheduler &systems) {
			if (const auto *replica = store.Resource<world::Replica>()) observation.Authored = replica->Of;
			// Keep the received presentation clock, but retire the old player's script callbacks.
			const auto stop = [&](std::string_view name) {
				const auto revision = systems.SystemRevision(name);
				return revision != 0 && revision != std::numeric_limits<uint64_t>::max() &&
					   systems.Replace(name, revision + 1, [](ecs::Store &) {});
			};
			// The heartbeat also starts arriving scripts, so this retires both.
			scriptsStopped = stop("script-heartbeat");
			if (auto *input = store.ResourceMutable<scene::InputState>()) *input = {};
			if (auto *controllers = store.ResourceMutable<scene::ControllerState>()) *controllers = {};
			scene::ReleaseCameraCharacterHold(store);
			store.RemoveResource<PortalInputHistory>();
			store.RemoveResource<LocalPlayerPrediction>();
			store.RemoveResource<NativePlayerPrediction>();
		});
		Views.Untrack(world);
		if (!scriptsStopped) {
			ENGINE_WARN("portal observation could not retire gameplay scripts");
			DropPortalObservation();
		}
	}

	bool Client::CollectPortalWorld(PortalWorldView &packet, engine::world::WorldId world) {
		using namespace engine;
		if (!packet.InterfaceReady) {
			packet.InterfaceReady = Renderer.OpenInterface(packet.Interface);
			if (!packet.InterfaceReady) return false;
			packet.Interface.SetImageSource([this, captured = &packet, world](const core::Name &name) {
				const auto owner = Universe_->NameOf(world);
				render::InterfaceImage image;
				image.Texture = Renderer.TextureHandle(name, owner);
				image.SampledSRGB = Renderer.TextureSamplesSRGB(name, owner);
				image.Cell = Renderer.TextureCell(name, captured->Frame.Seconds, owner);
				Renderer.TextureSize(name, image.Width, image.Height, owner);
				return image;
			});
		}
		bool editableImagesChanged = false;
		const auto entered = Universe_->Enter(world, [&](ecs::Store &store) {
			LoadInterfaceFontsFor(store);
			const auto owner = Universe_->NameOf(world);
			const auto images =
				Settings.EnableEditableImages ? EditableImages.Refresh(store, Renderer, owner) : 0;
			editableImagesChanged = images > 0;
			const auto meshes = Settings.EnableEditableMeshes
									? EditableMeshes.Refresh(store, Renderer, owner)
									: EditableMeshes.RefreshLods(store, Renderer, owner);
			const bool shaders = render::PrepareWorldShaders(
				store,
				owner,
				Shaders,
				Renderer,
				&packet.Interface,
				Settings.EnablePostProcessing,
				ShaderEditsOf(*this, Settings)
			);
			const bool videos = UploadVideos(world, owner);
			VisualResourcesChanged = images > 0 || meshes > 0 || shaders || videos || VisualResourcesChanged;
			render::SyncSurfaceWetness(Renderer, store, owner);
			render::SyncWater(Renderer, store, owner);
			render::CollectWorldView(store, owner, packet.Frame);
		});
		if (entered != world::WorldStatus::Ok) return false;
		if (editableImagesChanged) {
			if (PortalPrevious && PortalPrevious->World == world && PortalPrevious->Content)
				RefreshImageGraphs(*PortalPrevious->Content, std::span(&world, 1));
			if (PortalNext && PortalNext->World == world && PortalNext->Content)
				RefreshImageGraphs(*PortalNext->Content, std::span(&world, 1));
			for (const auto &copy : PortalCopies)
				if (copy->World == world && copy->Content)
					RefreshImageGraphs(*copy->Content, std::span(&world, 1));
		}
		return true;
	}

	bool Client::PreparePortalWorldView(
		PortalWorldView &packet,
		engine::world::WorldId world,
		engine::render::View &view,
		uint32_t width,
		uint32_t height,
		bool presented
	) {
		using namespace engine;
		if (!PortalImages || width == 0 || height == 0) return false;
		ENGINE_PROFILE("client observed eye");
		if (PortalNext && PortalNext->World == world && PortalNext->Ready &&
			PortalNext->DrawingArrivedPlayer) {
			std::optional<PortalPredictionContinuation> prediction;
			Universe_->Enter(Replicated, [&](ecs::Store &store) {
				prediction =
					CapturePortalPrediction(store, PortalNext->Offer.Claim, Universe_->AlphaOf(Replicated));
			});
			// The authenticated successor displays the same continued body pose that
			// adoption will take over. Its older snapshot must not shrink the body.
			if (prediction) {
				bool applied = false;
				Universe_->Enter(world, [&](ecs::Store &store) {
					applied = AdoptPortalPrediction(
						store, PortalNext->Player, *prediction, Universe_->AlphaOf(world)
					);
				});
				if (!applied) return false;
			}
		}
		if (!presented) {
			if (Universe_->Present(world, ParticleDeltaSeconds, Universe_->AlphaOf(world)) !=
				world::WorldStatus::Ok)
				return false;
			PortalPresented.push_back(world);
		}
		if (!CollectPortalWorld(packet, world)) return false;
		const core::Vector2 extent{float(width), float(height)};
		uint64_t nativeEyeRig = 0;
		const auto entered = Universe_->Enter(world, [&](ecs::Store &store) {
			render::View nativeEye;
			nativeEye.EyePlayer = view.EyePlayer;
			render::ResolveEyeBody(store, nativeEye);
			nativeEyeRig = nativeEye.EyeRig;
			render::CollectWorldCamera(
				store, view, extent, packet.Camera, false, packet.Interface.FontPackageForCompile()
			);
			render::CollectSurfaceViews(store, packet.Surfaces, &view, packet.Frame.Slots);
			packet.SurfaceBounces = Settings.SurfaceBounces > 0
										? Settings.SurfaceBounces
										: uint32_t(std::max(scene::SurfaceBouncesOf(store), 0));
			packet.SurfaceLimit = uint32_t(std::max(scene::SurfaceLimitOf(store), 0));
		});
		if (entered != world::WorldStatus::Ok) return false;
		auto &frame = packet.Frame;
		view.EyeHiddenRows = {};
		view.EyeRig = nativeEyeRig;
		if (!render::BindWorldView(
				frame,
				packet.Camera,
				{.World = world.Index,
				 .Name = Universe_->NameOf(world),
				 .Identity = frame.Identity,
				 .ContentOwner = frame.Name,
				 .ForeignContentOwners = ContentBindings,
				 .Pipeline = packet.Pipeline},
				view
			))
			return false;
		if (!Settings.EnableParticles) view.Particles = {};
		PortalImages->SetContentOwner(world, frame.Name, ContentBindings);
		UpdatePortalImages(
			*Universe_,
			*PortalImages,
			world,
			view,
			{.Width = width, .Height = height},
			Universe_->AlphaOf(world),
			std::chrono::steady_clock::now(),
			{.AdmittedDestination = Replicated,
			 .PresentedDestination = ReportedJoin ? Replicated : world::WorldId{}},
			&WormholeFaces
		);
		view.Surfaces = packet.Surfaces;
		view.WormholeFaces = WormholeFaces;
		packet.Interface.SetContentOwner(Universe_->NameOf(world));
		packet.Interface.Submit(packet.Camera, extent, extent);
		PortalDrawing = &packet;
		return true;
	}

	bool Client::PresentedThisFrame(engine::world::WorldId world) const {
		return world == Replicated || std::ranges::count(Simulated, world) != 0 ||
			   std::ranges::count(PortalPresented, world) != 0;
	}

	bool Client::PrepareAwayEye(
		engine::render::View &view, engine::world::WorldId inputWorld, uint32_t width, uint32_t height
	) {
		using namespace engine;
		if (!inputWorld.IsValid() || Universe_->IsRemote(inputWorld)) return false;
		core::Name away;
		Universe_->Enter(inputWorld, [&](ecs::Store &store) {
			if (const auto *eye = store.Resource<scene::EyeWorld>()) away = eye->World;
		});
		if (!away.IsValid()) return false;
		static thread_local std::vector<WorldIdentity> known;
		SurveyWorlds(*Universe_, known);
		const auto world = ResolveDestinationWorld(known, inputWorld, away);
		if (!world.IsValid() || Universe_->IsRemote(world)) return false;

		PortalWorldView *packet = nullptr;
		if (PortalPrevious && PortalPrevious->World == world)
			packet = &PortalPrevious->View;
		else {
			if (!AwayEye || AwayEyeWorld != world) AwayEye = std::make_unique<PortalWorldView>();
			AwayEyeWorld = world;
			AwayEye->Pipeline = PipelineSelected;
			packet = AwayEye.get();
		}
		auto eye = view;
		eye.Slot = PORTAL_OBSERVATION_VIEW;
		if (!PreparePortalWorldView(*packet, world, eye, width, height, PresentedThisFrame(world)))
			return false;
		view = std::move(eye);
		return true;
	}

	bool Client::WaitingForPortalViews() const {
		return Windowed && ReportedJoin && !PresentationLink && !InitialPortalViewsReady;
	}

	bool Client::PreparePortalEye(
		engine::render::View &view,
		engine::world::WorldId inputWorld,
		uint32_t width,
		uint32_t height,
		bool prepareNative,
		bool honorDisplayHold,
		bool primaryPresented
	) {
		using namespace engine;
		ENGINE_PROFILE_CAT("client portal eye", engine::core::ProfileCategory::Portals);
		bool retainedCharacter = false;
		Universe_->Enter(inputWorld, [&](ecs::Store &store) {
			render::SelectFirstPersonBody(store, view);
			const auto *held = store.Resource<scene::CameraCharacterHold>();
			retainedCharacter = held && held->Active;
		});
		const bool observing = ObservationEnabled(*this, Settings.CaptureSequence);
		if (!PortalImages || !(ReportedJoin || observing) || !(Windowed || observing)) return false;
		if (prepareNative && honorDisplayHold && PortalPrevious && PortalPrevious->HoldDisplayEye) {
			auto observedView = view;
			observedView.Slot = PORTAL_OBSERVATION_VIEW;
			if (PreparePortalWorldView(
					PortalPrevious->View, PortalPrevious->World, observedView, width, height
				)) {
				view = std::move(observedView);
				// Input ownership changes between frames. Keep the already drawn source
				// route for this one display draw, then resolve the adopted eye normally.
				PortalPrevious->HoldDisplayEye = false;
				return true;
			}
		}
		const auto now = std::chrono::steady_clock::now();
		core::Name eyeWorld = Universe_->NameOf(inputWorld);
		// Whether the eye's world has a wormhole mouth back to the retained
		// source. Unknown (a remote world) counts as yes.
		bool returnsToSource = true;
		if (inputWorld.IsValid() && !Universe_->IsRemote(inputWorld))
			Universe_->Enter(inputWorld, [&](ecs::Store &store) {
				if (const auto *replica = store.Resource<world::Replica>(); replica && replica->Of.IsValid())
					eyeWorld = replica->Of;
				if (!PortalPrevious) return;
				std::vector<scene::WormholeRoute> routes;
				scene::GatherWormholeRoutes(store, routes);
				returnsToSource = std::any_of(routes.begin(), routes.end(), [&](const auto &route) {
					return route.DestinationWorld == PortalPrevious->Authored;
				});
			});
		// The retained source serves the eye while the eye still draws that
		// world, and while the eye's world has a mouth back to it, which shows
		// the source's content in its far cube.
		if (prepareNative && PortalPrevious && eyeWorld.IsValid() && PortalPrevious->Authored.IsValid() &&
			eyeWorld != PortalPrevious->Authored && !returnsToSource)
			DropPortalObservation();
		if (!prepareNative) {
			if (!retainedCharacter) return false;
			// Successor readiness must not submit its staged camera into the displayed eye's slots.
			view.EyeImage = 0;
			for (size_t slot = 0; slot < std::size(PortalEyeDestinations); ++slot) {
				if (PortalEyeDestinations[slot] != eyeWorld) continue;
				view.EyeImage = PortalImages->Image(PORTAL_EYE_VIEW + slot, core::Name("viewport-eye"));
				break;
			}
			return true;
		}
		if (Windowed) {
			auto sourceView = view;
			sourceView.Instances = Views.Instances();
			sourceView.JointFrames = Views.JointFrames();
			world::WorldId admitted;
			world::WorldId presentedPrevious;
			if (PortalPrevious &&
				Universe_->Present(
					PortalPrevious->World, ParticleDeltaSeconds, Universe_->AlphaOf(PortalPrevious->World)
				) == world::WorldStatus::Ok) {
				admitted = PortalPrevious->World;
				presentedPrevious = PortalPrevious->World;
				PortalPresented.push_back(PortalPrevious->World);
			}
			const auto activeDestination = AdmittedPortalCaptureWorld(core::Clock::Seconds());
			if (activeDestination.IsValid() && activeDestination != Rendered) admitted = activeDestination;
			UpdatePortalImages(
				*Universe_,
				*PortalImages,
				inputWorld,
				sourceView,
				{.Width = width, .Height = height},
				Universe_->AlphaOf(inputWorld),
				now,
				{.AdmittedDestination = admitted, .PresentedDestination = presentedPrevious},
				&WormholeFaces
			);
			view.Surfaces = Surfaces;
			view.WormholeFaces = WormholeFaces;
		}
		const auto requestEye =
			[&](core::Name destination, render::View &eye, core::Name retain, bool primary) {
				// An unnamed destination would take over an eye slot and retire its request.
				if (!destination.IsValid()) return;
				eye.EyePlayer = view.EyePlayer;
				size_t slot = 0;
				if (PortalEyeDestinations[1] == destination)
					slot = 1;
				else if (PortalEyeDestinations[0] != destination) {
					if (PortalEyeDestinations[0].IsValid() &&
						(!PortalEyeDestinations[1].IsValid() || PortalEyeDestinations[0] == retain))
						slot = 1;
				}
				PortalEyeDestinations[slot] = destination;
				eye.Slot = PORTAL_EYE_VIEW + slot;
				// The input world draws its own room when it is a local copy.
				const auto producer = primary && inputWorld.IsValid() && !Universe_->IsRemote(inputWorld) &&
											  destination == eyeWorld
										  ? inputWorld
										  : PortalEyeProducer(destination, core::Clock::Seconds());
				const bool transferEye = primary && PortalNext && PortalNext->Crossed && PortalNext->Ready &&
										 destination == PortalNext->ArrivedEyeWorld;
				const size_t submitted = PortalImages->SubmitEye(
					Rendered,
					{destination, producer},
					eye,
					{.Width = width, .Height = height},
					now,
					{inputWorld, view.Instances, view.JointFrames},
					transferEye
				);
				if (ObservationEnabled(*this, Settings.CaptureSequence) && transferEye) {
					auto &probe = PortalNext->CapturedEyeProbe.emplace();
					probe.Submitted = submitted;
					probe.ProducerValid = producer.IsValid();
				}
			};
		render::View remote;
		remote.CameraFrame = view.CameraFrame;
		remote.VisibilityFrame = view.VisibilityFrame;
		remote.Camera = view.Camera;
		remote.Target = view.Target;
		if (PortalNext || retainedCharacter) requestEye(eyeWorld, remote, {}, true);

		// The display already collected these worlds at its chosen alpha. Readiness
		// runs before that barrier and must still let producers present their worlds.
		(void)PortalImages->Pump(
			0,
			1,
			now,
			primaryPresented ? inputWorld : world::WorldId{},
			primaryPresented ? Rendered : world::WorldId{}
		);
		// Start remote captures before this frame's GPU and capture-file waits.
		// Run's final pump still covers connection work on frames without an eye.
		PumpPlayPresentation();
		if (!InitialPortalViewsReady) {
			InitialPortalViewsReady = true;
			ENGINE_INFO("portal entry: initial views ready");
		}
		// The native camera draws this frame; the requested eye is retained for
		// a held subject's next frame.
		return false;
	}

	bool Client::PortalSuccessorDrawable() {
		using namespace engine;
		ENGINE_PROFILE_CAT("client portal drawable", engine::core::ProfileCategory::Portals);
		if (!PortalNext || !PortalNext->Camera || !PortalImages) return false;
		auto &next = *PortalNext;
		next.ProceedEyeSource = Universe_->NameOf(next.World).Text();
		next.ProceedEyeSourceRemote = Universe_->IsRemote(next.World);
		Universe_->Enter(next.World, [&](ecs::Store &store) {
			(void)AimReplicaViewer(store, next.Camera->Frame, next.Camera->Lens, true);
		});
		render::View view;
		view.Slot = PORTAL_SUCCESSOR_VIEW;
		view.CameraFrame = next.Camera->Frame;
		view.Camera = next.Camera->Lens;
		const render::PortalImageDemandSettings dimensions{
			.Width = static_cast<uint32_t>(std::max(Settings.Width, 1)),
			.Height = static_cast<uint32_t>(std::max(Settings.Height, 1))
		};
		render::PortalImageDemand demand;
		if (render::BuildPortalEyeDemand(core::Name("viewport-eye"), view, dimensions, demand) !=
			render::PortalDemandStatus::Ready)
			return false;
		const auto now = std::chrono::steady_clock::now();
		// Drawable readiness accepts one completed image. Cancelling on every
		// camera move prevents a remote child capture from ever completing.
		(void)PortalImages->Pump(0, Universe_->AlphaOf(next.World), now);
		if (PortalImages->Image(view.Slot, core::Name("viewport-eye")) != 0) return true;
		next.ProceedEyeSubmitted = PortalImages->SubmitEye(
			next.World,
			{core::Name(next.Offer.Claim.Destination), next.World},
			view,
			dimensions,
			now,
			{},
			true
		);
		const auto progress = PortalImages->Pump(0, Universe_->AlphaOf(next.World), now);
		next.ProceedProducerRequests = progress.Requests;
		next.ProceedProducerRendered = progress.Rendered;
		next.ProceedProducerRefused = progress.Refused;
		next.ProceedEyeImage = PortalImages->Image(view.Slot, view.EyeImageKey);
		if (const auto capture = PortalImages->Capture(view.Slot, view.EyeImageKey))
			next.ProceedEyeCapture = capture->Image;
		return next.ProceedEyeImage != 0;
	}

	bool Client::ReceivePortalSession(const engine::game::PortalSessionMessage &message) {
		using namespace engine;
		if (message.Kind == game::PortalSessionKind::Approach) {
			if (message.Port == 0) return false;
			const double deadline = core::Clock::Seconds() + 20.0;
			const auto same = [&](const auto &copy) {
				return copy->Route.Destination == message.Destination &&
					   copy->Route.Identity == message.Identity && copy->Route.Port == message.Port &&
					   copy->Route.Address == message.Address;
			};
			// Named again, from this world or the one just left.
			if (const auto held = std::ranges::find_if(PortalCopies, same); held != PortalCopies.end()) {
				(*held)->Route = message;
				(*held)->Deadline = deadline;
				return true;
			}
			// The room just left and the one being entered are copies already.
			if ((PortalPrevious && PortalPrevious->Authored.Text() == message.Destination) ||
				(PortalNext && PortalNext->Offer.Claim.Destination == message.Destination))
				return true;
			DropPortalCopies([&](const PortalCopy &copy) {
				return copy.Route.Destination == message.Destination;
			});
			if (PortalCopies.size() >= game::MAX_PORTAL_APPROACHES) {
				const auto farthest = std::ranges::max_element(PortalCopies, {}, [](const auto &copy) {
					return copy->LastDistance;
				});
				DropPortalCopies([over = farthest->get()](const PortalCopy &copy) { return &copy == over; });
			}
			auto &copy = *PortalCopies.emplace_back(std::make_unique<PortalCopy>());
			copy.Route = message;
			copy.Endpoint = RouteEndpoint(ConnectedServer, message.Address, message.Port);
			copy.Deadline = deadline;
			return true;
		}
		if (message.Kind == game::PortalSessionKind::Transfer) {
			if (PortalNext) {
				if (!PortalNext->ProceedSent && message.Attempt > PortalNext->Offer.Attempt &&
					(!PortalNext->Following || message.Attempt > PortalNext->Following->Attempt))
					PortalNext->Following = message;
				return true;
			}
			// A return keeps its retained view of the destination. The display may be
			// drawing that world through the pane, and the successor's own connection
			// is not drawable for many frames. Adoption replaces the observation.
			if (!PortalPrevious || PortalPrevious->Authored.Text() != message.Claim.Destination)
				DropPortalObservation();
			PortalNext = std::make_unique<PortalSuccessor>();
			auto &next = *PortalNext;
			next.Offer = message;
			next.Endpoint = RouteEndpoint(ConnectedServer, message.Address, message.Port);
			next.Deadline = core::Clock::Seconds() + 15;
			next.View.Pipeline = PipelineSelected;
			next.Readiness = std::make_shared<PortalReadinessController>(PortalReadinessSettings{
				.EnterDistance = 16,
				.ExitDistance = 20,
				.CapacityBytes = static_cast<uint64_t>(Settings.PortalReadinessBudgetBytes)
			});
			const auto held = std::ranges::find_if(PortalCopies, [&](const auto &copy) {
				return copy->World.IsValid() && copy->Connection && copy->Content &&
					   PortalApproachMatchesTransfer(copy->Route, message);
			});
			if (held != PortalCopies.end()) {
				// The advisory route proved this endpoint before a receipt existed.
				// Rebinding its callback is enough to turn the same replica into the
				// authoritative successor without reopening a socket or reloading content.
				auto warmed = std::move(*held);
				PortalCopies.erase(held);
				next.World = warmed->World;
				next.Socket = std::move(warmed->Socket);
				next.Connection = std::move(warmed->Connection);
				next.Content = std::move(warmed->Content);
				next.ReadinessDistance = std::max(warmed->LastDistance, 0.0f);
				next.HasReadinessDistance = warmed->HasDistance;
				if (const auto reservation = PortalPrewarmReservation(Settings))
					(void)next.Readiness->Reserve(*reservation);
				next.Presentation = std::make_unique<world::PresentationStream>();
				next.PresentationRoutes.reset();
				next.PresentationAnnounced = false;
				const auto destination = next.World;
				next.Connection->OnUserMessage([this, destination](std::span<const std::byte> bytes) {
					if (!PortalNext || PortalNext->World != destination) return;
					auto &pending = *PortalNext;
					if (world::PresentationStream::Recognizes(bytes)) {
						if (pending.Presentation->Receive(bytes) ==
							world::PresentationStreamReceive::Refused) {
							pending.Failure = "destination presentation stream refused";
							return;
						}
						for (auto &frame : pending.Presentation->Take()) {
							if (frame.Kind != world::PresentationStreamKind::Routes) {
								pending.Failure = "destination sent unsolicited presentation data";
								return;
							}
							pending.PresentationRoutes = std::move(frame.Directory);
						}
						return;
					}
					game::ContentDirectory directory;
					if (game::DecodeContentDirectory(bytes, directory)) {
						AdoptContentDirectory(*pending.Content, directory);
						return;
					}
					if (pending.Content->Relay && pending.Content->Relay->Receive(bytes)) return;
					game::PortalSessionMessage reply;
					if (!game::DecodePortalSession(bytes, reply) || reply.Attempt != pending.Offer.Attempt)
						return;
					if (reply.Kind == game::PortalSessionKind::Refused) {
						if (pending.Crossed) {
							pending.ResumeSent = false;
							pending.Ready = false;
							pending.CommitSent = false;
							pending.AdmissionRetryAt = core::Clock::Seconds() + .25;
							return;
						}
						pending.Failure = reply.Diagnostic;
						return;
					}
					if (reply.World != pending.Offer.Claim.Destination) return;
					if (reply.Kind == game::PortalSessionKind::Ready && pending.ResumeSent) {
						if (pending.Player != ecs::NULL_ENTITY && pending.Player != reply.Player) return;
						pending.Player = reply.Player;
						pending.DestinationFence = reply.Fence;
						pending.Ready = true;
					}
					if (reply.Kind == game::PortalSessionKind::Committed && pending.CommitSent &&
						reply.Player == pending.Player)
						pending.Committed = true;
				});
			}
			DropPortalCopies([&](const PortalCopy &copy) {
				return copy.Route.Destination == message.Claim.Destination;
			});
			return true;
		}
		if (!PortalNext || message.Attempt != PortalNext->Offer.Attempt) return false;
		if (message.Kind == game::PortalSessionKind::Motion) {
			if (!PortalNext->ProceedSent || PortalNext->Refused || message.Claim != PortalNext->Offer.Claim ||
				!message.Motion || message.Motion->InputTick > SubmittedMoveTick)
				return false;
			const auto &motion = *message.Motion;
			if (!PortalNext->Motion || (motion.DestinationTick > PortalNext->Motion->DestinationTick &&
										motion.InputTick >= PortalNext->Motion->InputTick))
				PortalNext->Motion = motion;
			return true;
		}
		if (message.Kind == game::PortalSessionKind::Crossed && message.Claim == PortalNext->Offer.Claim) {
			if (!message.Fence) return false;
			PortalNext->SourceFence = message.Fence;
			PortalNext->Crossed = true;
			return true;
		}
		if (message.Kind == game::PortalSessionKind::Refused && !PortalNext->Crossed) {
			PortalNext->Refused = true;
			PortalNext->Failure = message.Diagnostic;
			return true;
		}
		return false;
	}

	void Client::DropPortalCopies(const std::function<bool(const PortalCopy &)> &over) {
		for (size_t index = 0; index < PortalCopies.size();) {
			if (!over(*PortalCopies[index])) {
				++index;
				continue;
			}
			const auto world = PortalCopies[index]->World;
			PortalCopies.erase(PortalCopies.begin() + ptrdiff_t(index));
			DropPortalReplica(world);
		}
	}

	const Client::PortalCopy *Client::NearestPortalCopy() const {
		const PortalCopy *nearest = nullptr;
		for (const auto &copy : PortalCopies)
			if (copy->Connection && (!nearest || copy->LastDistance < nearest->LastDistance))
				nearest = copy.get();
		return nearest;
	}

	engine::world::WorldId Client::AdmittedPortalCaptureWorld(double nowSeconds) const {
		PortalCaptureCandidate approach;
		if (const PortalCopy *copy = NearestPortalCopy()) {
			const auto &connection = *copy->Connection;
			approach = {
				copy->World,
				connection.Admitted(),
				connection.Joined(),
				connection.Live(),
				connection.Rejected(),
				nowSeconds >= copy->Deadline
			};
		}
		PortalCaptureCandidate successor;
		if (PortalNext && PortalNext->Connection) {
			const auto &connection = *PortalNext->Connection;
			successor = {
				PortalNext->World,
				connection.Admitted(),
				connection.Joined(),
				connection.Live(),
				connection.Rejected() || PortalNext->Refused,
				!PortalNext->Failure.empty() || nowSeconds >= PortalNext->Deadline
			};
		}
		return PortalCaptureDestination(Rendered, approach, successor);
	}

	engine::world::WorldId Client::PortalEyeProducer(engine::core::Name destination, double nowSeconds) {
		// The same rule `UpdatePortalImages` applies to pane images. An admitted
		// replica answers within a frame and composes the current body, where the
		// remote endpoint's reply is a round trip old when it lands.
		const auto admitted = AdmittedPortalCaptureWorld(nowSeconds);
		if (admitted.IsValid() && admitted != Rendered) {
			std::vector<WorldIdentity> worlds;
			SurveyWorlds(*Universe_, worlds);
			const auto found = std::find_if(worlds.begin(), worlds.end(), [&](const auto &candidate) {
				return candidate.Id == admitted && candidate.IsReplica && candidate.Ready &&
					   candidate.Authored == destination;
			});
			if (found != worlds.end()) return admitted;
		}
		return Universe_->Find(destination);
	}

	void Client::PumpPortalCopies(double nowSeconds) {
		using namespace engine;
		if (PortalCopies.empty()) return;
		ENGINE_PROFILE_CAT("client portal copies", core::ProfileCategory::Portals);
		// How far each destination's nearest mouth is, from the player or the eye.
		std::vector<scene::WormholeRoute> routes;
		std::vector<core::Vector3> places;
		Universe_->Enter(Replicated, [&](ecs::Store &store) {
			scene::GatherWormholeRoutes(store, routes);
			const auto place = [&](ecs::Entity entity) {
				const auto *placement = store.Get<scene::Transform>(entity);
				if (placement) places.push_back(placement->Frame.Position);
			};
			if (const auto *player = store.Resource<scene::LocalPlayer>())
				place(scene::CharacterOf(store, player->Instance));
			if (const auto *camera = store.Resource<scene::ActiveCamera>()) place(camera->Entity);
		});
		std::vector<const PortalCopy *> over;
		for (const auto &copy : PortalCopies) {
			float distance = std::numeric_limits<float>::infinity();
			for (const auto &route : routes) {
				if (route.DestinationWorld.Text() != copy->Route.Destination) continue;
				for (const core::Vector3 &place : places)
					distance =
						std::min(distance, (route.MouthFrame.Position - place).Magnitude() - route.Reach);
			}
			if (!PumpPortalCopy(*copy, distance, nowSeconds)) over.push_back(copy.get());
		}
		DropPortalCopies([&](const PortalCopy &copy) { return std::ranges::count(over, &copy) != 0; });
	}

	bool Client::PumpPortalCopy(PortalCopy &approach, float distance, double nowSeconds) {
		using namespace engine;
		if (nowSeconds >= approach.Deadline) return false;
		approach.LastDistance = distance;
		// The world just entered may not have its mouths yet, and a copy brought
		// along is kept for them. Its deadline still runs.
		const float limit =
			approach.Active ? game::PORTAL_APPROACH_DISTANCE * 1.25f : game::PORTAL_APPROACH_DISTANCE;
		const bool near = distance <= limit;
		if (std::isfinite(distance) && !near) return false;
		if (!near && !approach.World.IsValid()) return true;
		approach.HasDistance = near;
		approach.Active = true;
		if (!approach.World.IsValid()) {
			world::WorldSettings settings;
			settings.Name = core::Name("client.portal.approach." + std::to_string(NextPortalReplica++));
			settings.TickRate = Settings.TickRate;
			approach.World = Universe_->Create(settings);
			if (!approach.World.IsValid()) {
				return false;
			}
			Universe_->Enter(approach.World, [&](ecs::Store &store, ecs::Scheduler &systems) {
				store.SetResource(
					world::Replica{.Active = true, .Of = core::Name(approach.Route.Destination), .View = {}}
				);
				store.SetAdoptOnly(true);
				replication::InterpolationSettings interpolation;
				interpolation.TickRate = Settings.TickRate;
				if (auto runtime = BuildReplicatedWorld(store, systems, interpolation)) {
					Runtimes.emplace_back(approach.World, std::move(runtime));
					PendingReplicaLanguages.push_back({approach.World, {}});
				}
			});
			approach.Socket = OpenSocket(1);
			if (!approach.Socket || !ClientIdentity) {
				return false;
			}
			replication::ConnectorSettings connecting;
			connecting.Prediction.MaximumPending = PortalInputHistory::CAPACITY;
			connecting.ClientIdentity = &*ClientIdentity;
			connecting.ServerIdentity = approach.Route.Identity;
			connecting.Quic.BytesPerTick = connecting.Session.Link.BytesPerTick;
			approach.Connection = std::make_unique<replication::Connector>(
				*approach.Socket, approach.Endpoint, nowSeconds, connecting
			);
			approach.Connection->OnTiming(scene::SynchronizeWeatherClocks);
			approach.Connection->OnUserState(scene::AcceptWeatherClockUpdate);
			approach.Content = std::make_unique<ContentSession>();
			approach.Content->RelayName = approach.Endpoint.Text();
			approach.Content->Relay = std::make_unique<ContentLink>(
				[connection = approach.Connection.get()](std::span<const std::byte> bytes) {
					return connection->SendUser(bytes, core::Clock::Seconds());
				}
			);
			if (!Settings.ContentPublisherKey.empty()) (void)BuildContentClient(*approach.Content);
			const auto world = approach.World;
			approach.Connection->OnUserMessage([this, world](std::span<const std::byte> bytes) {
				const auto held = std::ranges::find_if(PortalCopies, [&](const auto &copy) {
					return copy->World == world;
				});
				if (held == PortalCopies.end()) return;
				game::ContentDirectory directory;
				if (game::DecodeContentDirectory(bytes, directory)) {
					AdoptContentDirectory(*(*held)->Content, directory);
					return;
				}
				if (game::PortalSessionMessage answer; game::DecodePortalSession(bytes, answer)) {
					if (answer.Kind == game::PortalSessionKind::Approach) (*held)->Reach = answer.Reach;
					return;
				}
				if ((*held)->Content->Relay) (void)(*held)->Content->Relay->Receive(bytes);
			});
		}
		Universe_->Enter(approach.World, [&](ecs::Store &store) {
			approach.Connection->Poll(store, nowSeconds);
			RecordReplicatedTick(
				store, approach.Connection->Applied(), approach.Connection->PublicationRevision()
			);
		});
		approach.Connection->Advance(nowSeconds);
		// A server holds a join back for the player its client may be about to ask
		// for. This one asks for none, and says at once that it only looks.
		if (!approach.Greeted && approach.Connection->Admitted())
			approach.Greeted =
				approach.Connection->SendUser(game::EncodePortalSession(approach.Route), nowSeconds);
		// A connector may replace a failed wire during its initial handshake.
		// Its deadline owns that provisional period; only an exhausted exchange is terminal here.
		return !approach.Connection->Rejected();
	}

	void Client::Disconnect() {
		// A pin a teleport or a portal brought belongs to that server alone, so
		// the next dial gets the person's own back.
		if (Home) Settings.ServerKey = Home->ServerKey;
		Home.reset();
		Teleport.Cancel();
		PlayerOwed = false;
		ReleaseSession();
		Luggage = {};
	}

	void Client::ReleaseSession() {
		using namespace engine;
		ReconnectAt = 0.0;
		PendingHandoff.reset();
		if (Connection == nullptr && !Replicated.IsValid() && !PortalNext && PortalCopies.empty() &&
			!PortalPrevious)
			return;
		const double now = core::Clock::Seconds();
		ENGINE_INFO("client: disconnecting from {}", Settings.ConnectAddress);

		// Every portal replica first: each holds its own connection, socket,
		// content session and world, and the successor may hold the primary
		// world's camera.
		PortalDrawing = nullptr;
		if (PortalNext) {
			if (PortalNext->Connection) PortalNext->Connection->Disconnect(now);
			const auto world = PortalNext->World;
			if (PortalNext->Readiness) PortalNext->Readiness->Release();
			PortalNext.reset();
			if (PortalImages) {
				PortalImages->RemoveViewport(PORTAL_SUCCESSOR_VIEW);
				PortalImages->RemoveViewport(PORTAL_TRAILING_VIEW);
			}
			DropPortalReplica(world);
		}
		for (const auto &copy : PortalCopies)
			if (copy->Connection) copy->Connection->Disconnect(now);
		DropPortalCopies([](const PortalCopy &) { return true; });
		if (PortalPrevious && PortalPrevious->Connection) PortalPrevious->Connection->Disconnect(now);
		DropPortalObservation();

		ShardsBeside.clear();
		Shards.Arrived();
		ShardLanding = false;

		DoorwayImages.Clear(Renderer);
		// The content session before the connection its relay sends through.
		ContentState = std::make_unique<ContentSession>();
		if (Connection != nullptr) Connection->Disconnect(now);
		Connection.reset();
		Discovery.reset();
		if (Socket != nullptr) {
			Socket->Close();
			Socket.reset();
		}

		const world::WorldId replica = Replicated;
		Replicated = {};
		// A replica that never joined has no luggage, and what the client carried
		// into it is still packed.
		if (replica.IsValid() && ReportedJoin)
			Universe_->Enter(replica, [this](ecs::Store &store) {
				Luggage = game::PackTeleportLuggage(store);
			});
		// Only a teleport has an arrival to show the gui at.
		if (!Teleport.Active()) Luggage.Gui.clear();
		if (Rendered == replica) Rendered = Simulated.empty() ? world::WorldId{} : Simulated.front();
		std::erase_if(PendingReplicaLanguages, [replica](const auto &pending) {
			return pending.World == replica;
		});
		DropPortalReplica(replica);

		ConnectedServer = {};
		ReportedJoin = false;
		SentLocale.clear();
		ReportedAdmission = false;
		FreshAdmissionSent = false;
		AdmissionRefused = false;
		InitialPortalViewsReady = false;
		LinkRecord.Clear();
		CapturedReadyDestinations.clear();
		for (auto &destination : PortalEyeDestinations)
			destination = {};
		ResetPlayPresentation();
		VisualResourcesChanged = true;
		PresentationInvalidated = true;
	}

	bool Client::Connect(const std::string &address) {
		Disconnect();
		return Dial(address);
	}

	bool Client::Dial(const std::string &address) {
		ReleaseSession();
		Settings.ConnectAddress = address;
		if (address.empty()) return false;
		if (BeginConnecting()) return true;
		ReleaseSession();
		return false;
	}

	void Client::GoHome(double nowSeconds) {
		if (Settings.ReconnectAttempts <= 0 || !Home) return;
		if (engine::net::Endpoint::Parse(Settings.ConnectAddress) == Home->Server) return;
		ENGINE_WARN("client: gave up on {}; going home to {}", Settings.ConnectAddress, Home->Server.Text());
		Settings.ConnectAddress = Home->Server.Text();
		Settings.ServerKey = Home->ServerKey;
		ReconnectsLeft = Settings.ReconnectAttempts;
		ReconnectAt = nowSeconds;
	}

	void Client::PlanRedial(double nowSeconds) {
		if (ReconnectsLeft <= 0) {
			GoHome(nowSeconds);
			return;
		}
		ReconnectsLeft--;
		ReconnectAt = nowSeconds + 1.0;
	}

	void Client::DropPortalReplica(engine::world::WorldId world) {
		if (!world.IsValid()) return;
		Universe_->Enter(world, [this](engine::ecs::Store &store) {
			EditableImages.ForgetWorld(store.Identity());
			EditableMeshes.ForgetWorld(store.Identity());
			engine::scene::ReleaseCameraCharacterHold(store);
			store.RemoveResource<PortalInputHistory>();
		});
		Views.Untrack(world);
		if (PortalImages) PortalImages->RemoveWorld(world);
		Renderer.ForgetWorld(world.Index, Universe_->NameOf(world));
		DoorwayPackets.erase(world.Index);
		if (AwayEyeWorld == world) {
			if (PortalDrawing == AwayEye.get()) PortalDrawing = nullptr;
			AwayEye.reset();
			AwayEyeWorld = {};
		}
		Shaders.DropOwner(Universe_->NameOf(world));
		Interface.DropContentOwner(Universe_->NameOf(world));
		Renderer.DropContentOwner(Universe_->NameOf(world));
		VisualResourcesChanged = true;
		if (auto sound = Stages.find(world.Index); sound != Stages.end() && Sound)
			sound->second.Clear(Sound->Mixer());
		if (auto video = VideoStages.find(world.Index); video != VideoStages.end())
			(void)video->second.Clear(Sound ? &Sound->Mixer() : nullptr);
		std::erase_if(Runtimes, [world](const auto &runtime) { return runtime.first == world; });
		ForgetWorldPipeline(world);
		// Camera histories are keyed by world name, and each hop names a new world.
		CameraSamples.Forget("native/" + std::string(Universe_->NameOf(world).Text()) + "/");
		(void)Universe_->Destroy(world);
	}

	void Client::PumpPortalSuccessor(double nowSeconds, bool presentationReady) {
		using namespace engine;
		if (!PortalNext) return;
		ENGINE_PROFILE_CAT("client portal successor", engine::core::ProfileCategory::Portals);
		auto &next = *PortalNext;
		next.PromotionBlocker = nullptr;
		next.ProceedBlocker = nullptr;
		if (next.Refused) {
			Universe_->Enter(Replicated, [](ecs::Store &store) {
				scene::ReleaseCameraCharacterHold(store);
				store.RemoveResource<PortalInputHistory>();
			});
			ENGINE_WARN("portal transfer refused: {}", next.Failure);
			const auto world = next.World;
			auto following = std::move(next.Following);
			if (PortalDrawing == &PortalNext->View) PortalDrawing = nullptr;
			PortalImages->RemoveViewport(PORTAL_TRAILING_VIEW);
			PortalNext.reset();
			DropPortalReplica(world);
			if (following) (void)ReceivePortalSession(*following);
			return;
		}
		if (!next.ProceedSent && nowSeconds >= next.Deadline && next.Failure.empty())
			next.Failure = "destination connection or snapshot did not become ready";
		if (!next.Failure.empty()) {
			if (next.ProceedSent) {
				ENGINE_WARN("portal successor reconnecting: {}", next.Failure);
				next.Content.reset();
				next.Connection.reset();
				next.Socket.reset();
				if (next.Readiness) next.Readiness->Release();
				next.SuppressRetainedCapture = false;
				const auto previous = next.World;
				next.World = {};
				PortalImages->RemoveViewport(PORTAL_TRAILING_VIEW);
				DropPortalReplica(previous);
				next.ResumeSent = false;
				next.Ready = false;
				next.CommitSent = false;
				next.Committed = false;
				next.DrawingArrivedPlayer = false;
				next.CapturedReadiness.reset();
				next.CapturedReadinessDecision.reset();
				next.EmptyContentDemandRevision.reset();
				next.EmptyContentResourceRevision = 0;
				next.UndeliverableAssetNames = 0;
				next.Failure.clear();
				next.ReconnectAt = nowSeconds + .5;
				return;
			}
			// Completion is the source acknowledgement, not transport acceptance.
			// Keep the same attempt until the source confirms cancellation.
			if (nowSeconds < next.CancellationRetryAt) return;
			game::PortalSessionMessage refused;
			refused.Kind = game::PortalSessionKind::Refused;
			refused.Attempt = next.Offer.Attempt;
			refused.Diagnostic = next.Failure;
			if (Connection->SendUser(game::EncodePortalSession(refused), nowSeconds))
				next.CancellationRetryAt = nowSeconds + .5;
			return;
		}
		if (nowSeconds < next.ReconnectAt) return;
		Universe_->Enter(Replicated, [&](ecs::Store &store) {
			(void)BeginPortalInputHistory(store, next.Offer.Claim, next.Offer.Through, SubmittedMoveTick);
			if (next.Motion) (void)ReconcilePortalInputHistory(store, next.Offer.Claim, *next.Motion);
			const auto *player = store.Resource<scene::LocalPlayer>();
			const auto *active = store.Resource<scene::ActiveCamera>();
			if (!player || !active) return;
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player->Instance));
			const auto *subject = store.Get<scene::CameraSubject>(active->Entity);
			if (!subject) return;
			// An automatic subject follows the local character, so a camera script
			// that has not yet written it is following this rig already.
			const bool awaiting = rig && subject->Automatic && subject->Target == ecs::NULL_ENTITY;
			const bool bound =
				rig && (awaiting || subject->Target == rig->Humanoid || subject->Target == rig->Root);
			// Automatic follow clears a retired subject; explicit selection keeps its
			// dead handle. An explicit null is an author's change and must stay excluded.
			const bool holdsRetired = subject->Target == next.SourceSubject ||
									  (subject->Automatic && subject->Target == ecs::NULL_ENTITY);
			const bool retiring =
				!rig && holdsRetired && next.ProceedSent && next.Camera &&
				active->Entity == next.SourceCamera && next.SourceSubject != ecs::NULL_ENTITY &&
				!store.Alive(next.SourceSubject) && subject->Automatic == next.Camera->Automatic;
			const bool explicitlyCleared =
				next.Camera && !subject->Automatic && subject->Target == ecs::NULL_ENTITY;
			if (!bound && !retiring && !explicitlyCleared) return;
			auto camera = scene::CaptureCameraContinuation(store);
			if (camera && scene::MapCameraContinuation(*camera, next.Offer.Through)) {
				if (bound) {
					next.SourceCamera = active->Entity;
					next.SourceSubject = awaiting ? rig->Humanoid : subject->Target;
				}
				next.Camera = std::move(camera);
			}
		});
		if (!next.World.IsValid()) {
			world::WorldSettings settings;
			settings.Name = core::Name("client.portal." + std::to_string(NextPortalReplica++));
			settings.TickRate = Settings.TickRate;
			next.World = Universe_->Create(settings);
			next.View.Pipeline = PipelineSelected;
			if (!next.World.IsValid()) {
				next.Failure = "destination replica could not be created";
				return;
			}
			Universe_->Enter(next.World, [&](ecs::Store &store, ecs::Scheduler &systems) {
				world::Replica replica;
				replica.Of = core::Name(next.Offer.Claim.Destination);
				store.SetResource(replica);
				store.SetAdoptOnly(true);
				replication::InterpolationSettings interpolation;
				interpolation.TickRate = Settings.TickRate;
				auto runtime = BuildReplicatedWorld(store, systems, interpolation);
				if (runtime) {
					Runtimes.emplace_back(next.World, std::move(runtime));
					PendingReplicaLanguages.push_back({next.World, {}});
				}
			});
			next.Socket = OpenSocket(2);
			if (!next.Socket || !ClientIdentity) {
				next.Failure = "destination transport could not be opened";
				return;
			}
			replication::ConnectorSettings connecting;
			connecting.Prediction.MaximumPending = PortalInputHistory::CAPACITY;
			connecting.ClientIdentity = &*ClientIdentity;
			connecting.ServerIdentity = next.Offer.Identity;
			connecting.Quic.BytesPerTick = connecting.Session.Link.BytesPerTick;
			next.Connection =
				std::make_unique<replication::Connector>(*next.Socket, next.Endpoint, nowSeconds, connecting);
			next.Connection->OnTiming(scene::SynchronizeWeatherClocks);
			next.Connection->OnUserState(scene::AcceptWeatherClockUpdate);
			next.Content = std::make_unique<ContentSession>();
			if (next.Readiness) {
				// Reserve the destination and return images plus content/upload headroom
				// before work begins. Failure remains explicitly image-only.
				if (const auto reservation = PortalPrewarmReservation(Settings))
					(void)next.Readiness->Reserve(*reservation);
			}
			next.Content->RelayName = next.Endpoint.Text();
			next.Content->Relay =
				std::make_unique<ContentLink>([connection =
												   next.Connection.get()](std::span<const std::byte> bytes) {
					return connection->SendUser(bytes, core::Clock::Seconds());
				});
			if (!Settings.ContentPublisherKey.empty()) (void)BuildContentClient(*next.Content);
			next.Presentation = std::make_unique<world::PresentationStream>();
			next.PresentationRoutes.reset();
			next.PresentationAnnounced = false;
			const auto destination = next.World;
			next.Connection->OnUserMessage([this, destination](std::span<const std::byte> bytes) {
				if (Replicated == destination) {
					ReceiveServerMessage(bytes);
					return;
				}
				if (!PortalNext || PortalNext->World != destination) return;
				auto &pending = *PortalNext;
				if (world::PresentationStream::Recognizes(bytes)) {
					if (pending.Presentation->Receive(bytes) == world::PresentationStreamReceive::Refused) {
						pending.Failure = "destination presentation stream refused";
						return;
					}
					for (auto &frame : pending.Presentation->Take()) {
						if (frame.Kind != world::PresentationStreamKind::Routes) {
							pending.Failure = "destination sent unsolicited presentation data";
							return;
						}
						pending.PresentationRoutes = std::move(frame.Directory);
					}
					return;
				}
				game::ContentDirectory directory;
				if (game::DecodeContentDirectory(bytes, directory)) {
					AdoptContentDirectory(*pending.Content, directory);
					return;
				}
				if (pending.Content->Relay && pending.Content->Relay->Receive(bytes)) return;
				game::PortalSessionMessage reply;
				if (!game::DecodePortalSession(bytes, reply) || reply.Attempt != pending.Offer.Attempt)
					return;
				if (reply.Kind == game::PortalSessionKind::Refused) {
					if (pending.Crossed) {
						// The body already belongs to the destination. Retry its exact
						// lease instead of attempting a fresh player or restoring source authority.
						pending.ResumeSent = false;
						pending.Ready = false;
						pending.CommitSent = false;
						pending.AdmissionRetryAt = core::Clock::Seconds() + .25;
						return;
					}
					pending.Failure = reply.Diagnostic;
					return;
				}
				if (reply.World != pending.Offer.Claim.Destination) return;
				if (reply.Kind == game::PortalSessionKind::Ready && pending.ResumeSent) {
					if (pending.Player != ecs::NULL_ENTITY && pending.Player != reply.Player) return;
					pending.Player = reply.Player;
					pending.DestinationFence = reply.Fence;
					pending.Ready = true;
				}
				if (reply.Kind == game::PortalSessionKind::Committed && pending.CommitSent &&
					reply.Player == pending.Player)
					pending.Committed = true;
			});
		}
		Universe_->Enter(next.World, [&](ecs::Store &store) {
			next.Connection->Poll(store, nowSeconds);
			RecordReplicatedTick(store, next.Connection->Applied(), next.Connection->PublicationRevision());
		});
		next.Connection->Advance(nowSeconds);
		if (!next.Failure.empty()) return;
		if (next.Connection->Admitted() && next.Presentation && next.Presentation->Open()) {
			if (!next.PresentationAnnounced) {
				world::PresentationStreamFrame directory;
				directory.Kind = world::PresentationStreamKind::Directory;
				directory.Directory.Session = Universe_->LocalPresentationDirectory().Session;
				directory.Directory.Revision = 1;
				// Discover authenticated routes without advertising duplicate reply ownership.
				next.PresentationAnnounced =
					next.Presentation->Queue(directory) == world::PresentationStatus::Ok;
			}
			next.Presentation->Flush([&](auto packet) {
				return next.Connection->SendUser(packet, nowSeconds);
			});
		}
		if (next.Connection->Rejected() || !next.Connection->Live()) {
			next.Failure = "destination authenticated connection ended";
			return;
		}
		if (!next.ProceedSent) {
			// The successor eye starts here, and the retained image stays selected
			// until the destination's sealed readiness fence in its later Ready
			// response; neither holds Proceed (`PortalProceedBlocker`).
			const PortalProceedEvidence evidence{
				next.Connection->Admitted(),
				next.Connection->Joined(),
				presentationReady,
				next.Connection->Joined() && PortalSuccessorDrawable()
			};
			next.ProceedBlocker = PortalProceedBlocker(evidence);
			if (next.ProceedBlocker != nullptr) return;
			game::PortalSessionMessage proceed;
			proceed.Kind = game::PortalSessionKind::Proceed;
			proceed.Attempt = next.Offer.Attempt;
			proceed.Claim = next.Offer.Claim;
			next.ProceedSent = Connection->SendUser(game::EncodePortalSession(proceed), nowSeconds);
			return;
		}
		if (!next.Crossed) return;
		if (nowSeconds < next.AdmissionRetryAt) return;
		if (!next.ResumeSent) {
			game::PortalSessionMessage resume;
			resume.Kind = game::PortalSessionKind::Resume;
			resume.Attempt = next.Offer.Attempt;
			resume.Claim = next.Offer.Claim;
			next.ResumeSent = next.Connection->SendUser(game::EncodePortalSession(resume), nowSeconds);
			return;
		}
		if (!next.Ready || !next.Connection->Joined() || !presentationReady) return;
		if (!next.Readiness) return;
		PortalReadinessEvidence evidence;
		evidence.Distance =
			next.HasReadinessDistance ? next.ReadinessDistance : std::numeric_limits<float>::infinity();
		Universe_->Enter(Replicated, [&](ecs::Store &store) {
			const auto *player = store.Resource<scene::LocalPlayer>();
			const auto character = player ? scene::CharacterOf(store, player->Instance) : ecs::NULL_ENTITY;
			const auto *placement = store.Get<scene::Transform>(character);
			if (placement) {
				next.ReadinessDistance = (placement->Frame.Position - next.Offer.Through.Origin).Magnitude();
				next.HasReadinessDistance = true;
				evidence.Distance = next.ReadinessDistance;
			}
		});
		// The range gates prewarm, not adoption. A body the source says has crossed
		// belongs to this destination however far it walked while the handoff
		// finished, and under latency it can walk past the exit distance first.
		if (next.Crossed) evidence.Distance = 0;
		evidence.RetainedCapture =
			PortalImages->Image(PORTAL_SUCCESSOR_VIEW, core::Name("viewport-eye")) != 0;
		evidence.RetainedCaptureFresh = evidence.RetainedCapture;
		// Both RGBA16F eyes and bounded content/upload headroom must fit before
		// destination geometry can replace the retained image.
		if (const auto reservation = PortalPrewarmReservation(Settings))
			evidence.CapacityReserved = next.Readiness->Reserve(*reservation);
		if (next.Content) {
			// Content delivery retains deferred work, so a clear pair of queues is
			// the only point this replica may promote its already scanned far region.
			// A mesh whose shape is still baked would stand as a box around the traveller.
			evidence.AssetsResident = next.Content->Requested && next.Content->Pending.empty() &&
									  next.Content->Issued.empty() && next.Content->Decoding.Waiting() == 0 &&
									  next.Content->Collision.Waiting() == 0;
			const auto scanned = next.Content->ScannedAtRevision.find(next.World.Index);
			if (scanned != next.Content->ScannedAtRevision.end()) {
				evidence.RequiredAssetRevision = scanned->second;
				evidence.ResidentAssetRevision = evidence.AssetsResident ? scanned->second : 0;
			}
			const bool sourced = next.Content->Client && !next.Content->PackagedOnly;
			const bool nothingPublished = sourced && next.Content->Client->Exhausted();
			if (!sourced || nothingPublished) {
				// Packaged files need no source, so the world waits until they are read. A
				// session without a client has not looked at the world yet.
				const bool reading = !next.Content->Client || !next.Content->Pending.empty() ||
									 !next.Content->Issued.empty() || next.Content->Decoding.Waiting() != 0 ||
									 next.Content->Collision.Waiting() != 0;
				// Embedded images must reach owner-scoped residency before adoption;
				// no external origin is needed to upload their replicated pixels.
				Universe_->Enter(next.World, [&](ecs::Store &store) {
					const auto owner = Universe_->NameOf(next.World);
					if (Settings.EnableEditableImages)
						VisualResourcesChanged =
							EditableImages.Refresh(store, Renderer, owner) > 0 || VisualResourcesChanged;
					const uint64_t revision = WantedContentRevision(store);
					const uint64_t resourceRevision = Renderer.ResourceRevision();
					if (next.EmptyContentDemandRevision != revision ||
						next.EmptyContentResourceRevision != resourceRevision) {
						std::vector<core::Name> wanted;
						CollectWantedContent(store, wanted);
						next.UndeliverableAssetNames = static_cast<size_t>(
							std::count_if(wanted.begin(), wanted.end(), [&](core::Name name) {
								if (assets::IsPackagedName(name.Text())) return false;
								// Like a name the catalogue lacks, one that no source can
								// answer is drawn as missing and holds nobody back.
								if (nothingPublished &&
									OriginFreePortalContent(name.Text()) == PortalOriginFreeContent::External)
									return false;
								return !OriginFreePortalContentResident(name, Renderer, owner);
							})
						);
						next.EmptyContentDemandRevision = revision;
						next.EmptyContentResourceRevision = resourceRevision;
					}
					if (!reading)
						(void)ApplyAssetlessReadiness(evidence, revision, next.UndeliverableAssetNames);
				});
			}
		}
		Universe_->Enter(Replicated, [&](ecs::Store &store) {
			const auto *player = store.Resource<scene::LocalPlayer>();
			if (!player) return;
			const auto receipt = script::PortalTransferOfPlayer(store, player->Instance);
			if (!receipt || receipt->Stage < script::PortalTransferStage::Prepared) return;
			const auto &fence = receipt->Fence;
			if (fence.TopologyRevision == 0 || fence.BaselineId == 0 || fence.H.DestinationTick == 0) return;
			evidence.RequiredBaseline = fence.BaselineId;
			evidence.RequiredBaselineHash = fence.BaselineHash;
			// Connector exposes its completed tick, but not the fenced baseline
			// identity, hash, or topology revision. Do not manufacture evidence
			// from that tick: a missing destination receipt remains image-only.
			evidence.RequiredTopologyRevision = fence.TopologyRevision;
			evidence.RequiredAuthorityEpoch = fence.AuthorityEpoch;
			evidence.RequiredPrepareRevision = fence.PrepareRevision;
			evidence.RequiredClockDomain = fence.H.Domain;
			evidence.RequiredSourceTick = fence.H.SourceTick;
			evidence.RequiredDestinationTick = fence.H.DestinationTick;
			evidence.RequiredPoseBegin = fence.H.DestinationTick;
			evidence.RequiredPoseEnd = fence.H.DestinationTick;
		});
		if (next.SourceFence) {
			const auto &fence = *next.SourceFence;
			evidence.RequiredBaseline = fence.BaselineId;
			evidence.RequiredBaselineHash = fence.BaselineHash;
			evidence.RequiredTopologyRevision = fence.TopologyRevision;
			evidence.RequiredAuthorityEpoch = fence.AuthorityEpoch;
			evidence.RequiredPrepareRevision = fence.PrepareRevision;
			evidence.RequiredClockDomain = fence.H.Domain;
			evidence.RequiredSourceTick = fence.H.SourceTick;
			evidence.RequiredDestinationTick = fence.H.DestinationTick;
			evidence.RequiredPoseBegin = fence.H.DestinationTick;
			evidence.RequiredPoseEnd = fence.H.DestinationTick;
		}
		std::optional<script::PortalTransferFence> localFence;
		Universe_->Enter(next.World, [&](ecs::Store &store) {
			localFence = script::PortalTransferDestinationFence(store, next.Offer.Claim.Transfer);
		});
		// Crossed and Ready arrive on authenticated source and destination channels.
		// If replication also carries the receipt, it must agree with both hosts.
		if (next.SourceFence && next.DestinationFence && *next.SourceFence == *next.DestinationFence &&
			(!localFence || *localFence == *next.DestinationFence)) {
			const auto &observed = *next.DestinationFence;
			evidence.ReplicaBaseline = observed.BaselineId;
			evidence.ReplicaBaselineHash = observed.BaselineHash;
			evidence.ReplicaTopologyRevision = observed.TopologyRevision;
			evidence.ReplicaAuthorityEpoch = observed.AuthorityEpoch;
			evidence.ReplicaPrepareRevision = observed.PrepareRevision;
			evidence.ReplicaClockDomain = observed.H.Domain;
			evidence.ReplicaSourceTick = observed.H.SourceTick;
			evidence.ReplicaDestinationTick = observed.H.DestinationTick;
		}
		// The local connector's applied watermark proves the destination body pose
		// reached the named baseline after its receipt was replicated.
		evidence.ReplicaPoseBegin = 0;
		evidence.ReplicaPoseEnd = next.Connection->Applied();
		const PortalReadiness readiness = next.Readiness->Evaluate(evidence);
		if (ObservationEnabled(*this, Settings.CaptureSequence)) {
			next.CapturedReadiness = std::make_shared<PortalReadinessEvidence>(evidence);
			next.CapturedReadinessDecision = std::make_shared<PortalReadiness>(readiness);
		}
		next.SuppressRetainedCapture = readiness.SuppressRetainedCapture;
		next.LivePresentationReady = readiness.Live;
		if (!next.LivePresentationReady) return;
		bool cameraReady = false;
		size_t entities = 0;
		Universe_->Present(next.World, 0, 0);
		Universe_->Enter(next.World, [&](ecs::Store &store) {
			store.SetResource(scene::LocalPlayer{next.Player});
			if (next.Camera) (void)AimReplicaViewer(store, next.Camera->Frame, next.Camera->Lens, true);
			const auto *active = store.Resource<scene::ActiveCamera>();
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, next.Player));
			if (!active || !rig || !next.Camera) return;
			cameraReady = scene::ApplyCameraContinuation(store, active->Entity, rig->Humanoid, *next.Camera);
			store.EachEntity([&](ecs::Entity) { entities++; });
		});
		if (!cameraReady) return;
		if (!next.DrawingArrivedPlayer) {
			// The retained eye kept the destination visible while the local replica
			// caught up. Retire it before the matching live body is submitted.
			if (next.SuppressRetainedCapture) PortalImages->RemoveViewport(PORTAL_SUCCESSOR_VIEW);
			next.DrawingArrivedPlayer = true;
		}
		// The body can arrive while a trailing or cleared eye remains in another world.
		// Keep the old presentation until that eye's persistent viewport has an image.
		render::View arrivedEye;
		// The gate prepares a staged local packet while slot zero keeps presenting the
		// source route. Its portal captures belong to the successor lifetime.
		arrivedEye.Slot = PORTAL_TRAILING_VIEW;
		arrivedEye.CameraFrame = next.Camera->Frame;
		arrivedEye.Camera = next.Camera->Lens;
		const bool arrivedEyePrepared = PreparePortalEye(
			arrivedEye,
			next.World,
			static_cast<uint32_t>(std::max(Settings.Width, 1)),
			static_cast<uint32_t>(std::max(Settings.Height, 1)),
			true,
			false
		);
		next.ArrivedEyeWorld = arrivedEye.WorldName;
		// PreparePortalWorldView assigns PortalDrawing only after it has presented the
		// local scene, collected its rows, and submitted its interface. A retained source
		// presentation is never proof that the arrived eye is locally drawable.
		const bool arrivedEyeWasAlreadyBound =
			PortalDrawing == &next.View && arrivedEye.WorldName == Universe_->NameOf(next.World);
		if (ObservationEnabled(*this, Settings.CaptureSequence)) {
			if (!next.CapturedEyeProbe) next.CapturedEyeProbe.emplace();
			auto &probe = *next.CapturedEyeProbe;
			probe.Prepared = arrivedEyePrepared;
			probe.BoundWorld = arrivedEye.WorldName.Text();
			probe.Slot = arrivedEye.Slot;
			probe.ImageKey = arrivedEye.EyeImageKey.Text();
			probe.Image = arrivedEye.EyeImage;
		}
		if (PortalArrivedEyeBlocked(arrivedEyePrepared, arrivedEyeWasAlreadyBound, arrivedEye.EyeImage)) {
			next.PromotionBlocker = "arrived-eye-image";
			return;
		}
		if (!next.CommitSent) {
			game::PortalSessionMessage commit;
			commit.Kind = game::PortalSessionKind::Commit;
			commit.Attempt = next.Offer.Attempt;
			commit.Claim = next.Offer.Claim;
			next.CommitSent = next.Connection->SendUser(game::EncodePortalSession(commit), nowSeconds);
			return;
		}
		if (!next.Committed || !next.PresentationRoutes) return;
		if (PlayRoutesRevision == std::numeric_limits<uint64_t>::max()) {
			next.Failure = "presentation route revision exhausted";
			return;
		}
		// Replace the authenticated directory directly. An empty intermediate directory
		// would retire unchanged producers and their resident images at every handoff.
		auto routes = *next.PresentationRoutes;
		routes.Session = 1;
		routes.Revision = ++PlayRoutesRevision;
		if (PortalImages->AcceptDriverRoutes(routes) != world::PresentationStatus::Ok) {
			next.Failure = "destination presentation routes refused";
			return;
		}
		const auto previous = Replicated;
		std::optional<PortalPredictionContinuation> prediction;
		std::optional<uint64_t> inputEpoch;
		bool adoptedPrediction = false;
		bool destinationPredictionReady = false;
		uint64_t localInputEpoch = 0;
		Universe_->Enter(previous, [&](ecs::Store &store) {
			prediction = CapturePortalPrediction(store, next.Offer.Claim, Universe_->AlphaOf(previous));
			inputEpoch = InputTickAt(store.Time().Tick);
		});
		if (!inputEpoch || *inputEpoch < SubmittedMoveTick) {
			next.Failure = "client input clock could not continue";
			return;
		}
		Universe_->Enter(next.World, [&](ecs::Store &store) {
			localInputEpoch = store.Time().Tick;
			if (prediction) {
				adoptedPrediction =
					AdoptPortalPrediction(store, next.Player, *prediction, Universe_->AlphaOf(next.World));
				destinationPredictionReady = adoptedPrediction;
			} else {
				// A destination snapshot can precede the source Motion message. Seed its
				// local body before switching input ownership, as the primary poll would
				// otherwise do only on the following frame.
				destinationPredictionReady = SeedPortalAdoptionPrediction(
					store,
					next.Player,
					next.Connection->Applied(),
					next.Connection->Unconfirmed(),
					next.Offer.Claim.DestinationIncarnation
				);
			}
		});
		if (!destinationPredictionReady) {
			next.PromotionBlocker = "destination-prediction";
			return;
		}
		if (adoptedPrediction) {
			next.Connection->UsePoseAcknowledgements();
			if (!next.Connection->ContinueInputs(prediction->Inputs, prediction->CoveredThrough)) {
				next.Failure = "destination input history could not continue";
				return;
			}
		} else
			next.Connection->UsePoseAcknowledgements();
		RetainPortalObservation(previous);
		Discovery.reset();
		Socket = std::move(next.Socket);
		Connection = std::move(next.Connection);
		// The successor callback only accepts its pending attempt. Once this socket is
		// primary it must receive the next portal offer through the normal server path.
		Connection->OnUserMessage([this](std::span<const std::byte> message) {
			ReceiveServerMessage(message);
		});
		PlayPresentation = std::move(next.Presentation);
		PortalImages->RestartRequests();
		PlayDirectorySession = PlayDirectoryRevision = 0;
		ConnectedServer = next.Endpoint;
		Settings.ConnectAddress = next.Endpoint.Text();
		// A redial must expect this server's key, not the one it was reached from.
		Settings.ServerKey = next.Offer.Identity.ToHex();
		Replicated = next.World;
		// Teleport settings last as long as the client, and this is a new store.
		game::TeleportLuggage settings;
		Universe_->Enter(previous, [&](ecs::Store &store) { settings = game::PackTeleportLuggage(store); });
		settings.Gui.clear();
		Universe_->Enter(Replicated, [&](ecs::Store &store) {
			game::UnpackTeleportLuggage(store, settings);
		});
		ReportedJoin = true;
		SentLocale.clear();
		ReportedAdmission = true;
		FreshAdmissionSent = true;
		InputLocalEpoch = localInputEpoch;
		InputSequenceEpoch = *inputEpoch;
		LinkRecord.Clear();
		Views.Track(Replicated, Universe_->NameOf(Replicated), entities * 2);
		ContentState = std::move(next.Content);
		ENGINE_INFO("portal session adopted {} as player {}", next.Offer.Claim.Destination, next.Player.Id);
		if (PortalDrawing == &PortalNext->View) PortalDrawing = nullptr;
		PortalNext.reset();
		PortalImages->RemoveViewport(PORTAL_SUCCESSOR_VIEW);
		PortalImages->RemoveViewport(PORTAL_TRAILING_VIEW);
		VisualResourcesChanged = true;
		PresentationInvalidated = true;
	}
}

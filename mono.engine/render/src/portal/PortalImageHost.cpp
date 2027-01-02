#include "PortalRenderOperations.hpp"
#include "portal/PortalCaptureTreeImport.hpp"
#include "portal/PortalResidentImages.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/portal/PortalDraws.hpp>
#include <engine/render/portal/PortalImageHost.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/PortalTrace.hpp>
#include <engine/world/Universe.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <string_view>

namespace engine::render {
	struct PortalImageHost::Impl {
		Impl(world::Universe &universe, Renderer &renderer, ShaderLibrary *shaders, bool postProcessing)
			: Universe(universe), Render(renderer), Resident(renderer), Shaders(shaders) {
			PostProcessing = postProcessing;
		}
		world::Universe &Universe;
		bool EyePipelineInstalled = false;
		bool EyeDiagnostic = world::Traced(world::PortalTrace::EyeSubmit);
		size_t EyeDiagnosticCount = 0;
		PortalRenderOperations Render;
		PortalResidentImages Resident;
		std::unique_ptr<ShaderLibrary> OwnedShaders;
		ShaderLibrary *Shaders = nullptr;
		bool PostProcessing = true;
		struct DemandedPortal {
			core::Name Name;
			world::WorldId Destination;
		};
		struct Source {
			world::WorldId World;
			size_t Slot;
			world::PresentationAddress Address;
			std::unique_ptr<PortalImageSource> Runtime;
			std::vector<DemandedPortal> Portals;
			// Where in the demands the next submission starts asking.
			size_t Next = 0;
		};
		struct Producer {
			world::WorldId World;
			world::PresentationAddress Address;
			std::unique_ptr<PortalImageProducer> Runtime;
		};
		std::vector<Source> Sources;
		PortalInboxUsage InboxUse;
		std::vector<Producer> Producers;
		struct ContentBinding {
			world::WorldId World;
			core::Name Owner;
			std::vector<WorldContentOwner> Foreign;
		};
		std::vector<ContentBinding> ContentBindings;
		void PruneRetiredProducers() {
			std::erase_if(Producers, [&](const Producer &producer) {
				// The presentation endpoint belongs to the world incarnation. Store
				// identity also changes after a valid replicated snapshot, so it cannot
				// distinguish a restored store from a destroyed and recycled world slot.
				if (Universe.LookupPresentation(producer.World, producer.Address.Channel) == producer.Address)
					return false;
				for (auto &source : Sources)
					source.Runtime->InvalidateEndpoint(producer.Address);
				(void)Universe.ClosePresentation(producer.Address);
				return true;
			});
		}

		std::vector<world::PresentationOutbound> DriverOutbound;
		std::vector<world::WorldId> DriverRouteWorlds;
		world::PresentationBindings DriverBindings;
		bool DriverBindingsEnabled = false;
		std::optional<Time> LastTime;
		bool CurrentEndpoint(const world::PresentationAddress &address) {
			const auto world = Universe.Find(core::Name(address.World));
			return world.IsValid() && Universe.LookupPresentation(world, address.Channel) == address;
		}

		bool Clock(Time now) {
			if ((LastTime && now < *LastTime) || now > Time::max() - std::chrono::seconds(1)) {
				return false;
			}
			LastTime = now;
			return true;
		}
		world::PresentationAddress Destination(const PortalImageDestination &destination) {
			PruneRetiredProducers();
			if (Universe.IsRemote(destination.World)) {
				return Universe.LookupPresentation(destination.World, PORTAL_REQUEST_CHANNEL);
			}
			for (const auto &producer : Producers) {
				if (producer.World == destination.World) {
					return producer.Address;
				}
			}
			if (Producers.size() >= MAX_IMPORTED_PORTAL_IMAGES) {
				return {};
			}
			auto opened = Universe.OpenPresentation(destination.World, core::Name(PORTAL_REQUEST_CHANNEL));
			if (opened.Status != world::PresentationStatus::Ok) {
				return {};
			}
			if (Shaders == nullptr) {
				OwnedShaders = std::make_unique<ShaderLibrary>();
				Shaders = OwnedShaders.get();
			}
			auto runtime = Render.CreateProducer(
				Universe, destination.World, opened.Address, &Resident, Shaders, PostProcessing
			);
			if (DriverBindingsEnabled) runtime->SetEndpointBindings(&DriverBindings);

			for (const auto &binding : ContentBindings) {
				if (binding.World == destination.World)
					runtime->SetContentOwner(binding.Owner, binding.Foreign);
			}
			Producers.push_back({destination.World, opened.Address, std::move(runtime)});
			return opened.Address;
		}
	};
	PortalImageHost::PortalImageHost(
		world::Universe &universe, Renderer &renderer, ShaderLibrary *shaders, bool postProcessing
	)
		: State(std::make_unique<Impl>(universe, renderer, shaders, postProcessing)) {}
	PortalImageHost::~PortalImageHost() {
		Clear();
	}
	world::PresentationStatus
	PortalImageHost::AcceptDriverRoutes(const world::PresentationDirectory &directory) {
		auto &state = *State;
		core::ByteWriter validation;
		if (!world::WritePresentationRoutes(validation, directory)) return world::PresentationStatus::Invalid;
		const size_t retained = state.DriverRouteWorlds.size();
		for (const auto &address : directory.Endpoints) {
			const core::Name name(address.World);
			if (state.Universe.Find(name).IsValid()) continue;
			world::WorldSettings settings;
			settings.Name = name;
			const auto remote = state.Universe.CreateRemote(settings, core::Name("presentation-driver"));
			if (remote.IsValid()) state.DriverRouteWorlds.push_back(remote);
		}
		const auto status = state.Universe.AcceptPresentationRoutesFromDriver(directory);
		if (status != world::PresentationStatus::Ok) {
			core::Metrics::Count("render.portal_driver.refused", 1);
			for (size_t at = retained; at < state.DriverRouteWorlds.size(); ++at)
				(void)state.Universe.Destroy(state.DriverRouteWorlds[at]);
			state.DriverRouteWorlds.resize(retained);
			return status;
		}
		std::erase_if(state.DriverRouteWorlds, [&](const auto remote) {
			const auto name = state.Universe.NameOf(remote).Text();
			if (std::any_of(
					directory.Endpoints.begin(), directory.Endpoints.end(), [name](const auto &address) {
						return address.World == name;
					}
				))
				return false;
			RemoveWorld(remote);
			(void)state.Universe.Destroy(remote);
			return true;
		});
		return world::PresentationStatus::Ok;
	}
	bool PortalImageHost::PumpDriverLink(world::HostLink &link) {
		auto &state = *State;
		if (!state.DriverBindingsEnabled) {
			state.DriverBindingsEnabled = true;
			for (auto &source : state.Sources)
				source.Runtime->SetEndpointBindings(&state.DriverBindings);
			for (auto &producer : state.Producers)
				producer.Runtime->SetEndpointBindings(&state.DriverBindings);
		}
		if (!link.Connected()) {
			state.Universe.RetirePresentationHost(core::Name("presentation-driver"));
			Clear();
			return false;
		}
		std::vector<world::HostFrame> frames;
		link.Receive(frames);
		for (const auto &frame : frames) {
			if (frame.Signal == world::HostSignal::Stop) {
				Clear();
				(void)link.PublishPresentationDirectory(state.Universe.LocalPresentationDirectory());
				return false;
			}
			if (frame.Signal == world::HostSignal::PresentationBindings) {
				const auto &incoming = frame.Bindings;
				if (incoming.Session < state.DriverBindings.Session ||
					(incoming.Session == state.DriverBindings.Session &&
					 incoming.Revision <= state.DriverBindings.Revision))
					continue;
				const auto invalidate = [&](const world::PresentationEndpointBinding &binding) {
					for (auto &source : state.Sources) {
						source.Runtime->InvalidateEndpoint(binding.Local);
						source.Runtime->InvalidateEndpoint(binding.Published);
					}
					for (auto &producer : state.Producers)
						if (producer.Address == binding.Local) producer.Runtime->Clear();
				};
				const auto changes = [&](const auto &previous, const auto &next) {
					for (const auto &binding : previous)
						if (std::find(next.begin(), next.end(), binding) == next.end()) invalidate(binding);
					for (const auto &binding : next)
						if (std::find(previous.begin(), previous.end(), binding) == previous.end())
							invalidate(binding);
				};
				changes(state.DriverBindings.Exports, incoming.Exports);
				changes(state.DriverBindings.Returns, incoming.Returns);
				state.DriverBindings = incoming;
			} else if (frame.Signal == world::HostSignal::PresentationRoutes) {
				(void)AcceptDriverRoutes(frame.Directory);
			} else if (frame.Signal == world::HostSignal::Presentation) {
				if (state.Universe.AcceptPresentationFromDriver(frame.Presentation) !=
					world::PresentationStatus::Ok)
					core::Metrics::Count("render.portal_driver.refused", 1);
			} else {
				core::Metrics::Count("render.portal_driver.refused", 1);
			}
		}
		if (!link.Connected()) {
			state.Universe.RetirePresentationHost(core::Name("presentation-driver"));
			Clear();
			return false;
		}
		if (!link.PublishPresentationDirectory(state.Universe.LocalPresentationDirectory())) return true;
		if (state.DriverOutbound.empty()) state.DriverOutbound = state.Universe.TakePresentationOutbound();
		size_t sent = 0;
		for (const auto &outgoing : state.DriverOutbound) {
			const auto &message = outgoing.Message;
			if (state.Universe.LookupPresentation(
					state.Universe.Find(core::Name(message.From.World)), message.From.Channel
				) != message.From ||
				state.Universe.LookupPresentation(
					state.Universe.Find(core::Name(message.To.World)), message.To.Channel
				) != message.To) {
				++sent;
				continue;
			}
			if (!link.SendPresentation(outgoing.Message)) break;
			++sent;
		}
		state.DriverOutbound.erase(state.DriverOutbound.begin(), state.DriverOutbound.begin() + sent);
		return true;
	}
	size_t PortalImageHost::SubmitEye(
		world::WorldId source,
		const PortalImageDestination &destination,
		View &view,
		const PortalImageDemandSettings &settings,
		Time now,
		const PortalEyeGeometrySource &geometry,
		bool transferEye
	) {
		auto &state = *State;
		const auto traceEye = [&](const char *status) {
			if (state.EyeDiagnostic && state.EyeDiagnosticCount++ < 256)
				ENGINE_WARN(
					"portal eye submit slot={} source={} destination={} endpoint={} status={}",
					view.Slot,
					state.Universe.NameOf(source).Text(),
					destination.Authored.Text(),
					destination.World.Index,
					status
				);
		};
		const auto sourceName = state.Universe.NameOf(source);
		if (!sourceName.IsValid() || state.Universe.IsRemote(source)) {
			traceEye("source-invalid-or-remote");
			return 0;
		}
		PortalImageDemand demand;
		const core::Name key("viewport-eye");
		if (BuildPortalEyeDemand(key, view, settings, demand) != PortalDemandStatus::Ready) {
			traceEye("demand-refused");
			return 0;
		}
		demand.Request.TransferEye = transferEye;
		if (transferEye) core::Metrics::Count("render.portal.transfer-eye.submitted", 1);
		const core::Name pipelineName("product-eye-view");
		if (!state.EyePipelineInstalled) {
			graph::RenderGraph pipeline;
			core::Name offender;
			if (graph::Build(graph::DefaultEyeDocument(), pipeline, offender) !=
					graph::PipelineDocumentStatus::Ok ||
				!state.Render.InstallPipeline(pipelineName, pipeline)) {
				traceEye("pipeline-refused");
				return 0;
			}
			state.EyePipelineInstalled = true;
		}
		view.World = source.Index;
		view.WorldName = sourceName;
		view.Pipeline = pipelineName;
		view.EyeImageKey = key;
		view.EyeImage = 0;
		if (!destination.Authored.IsValid()) {
			RemoveViewport(view.Slot);
			traceEye("destination-invalid");
			return 0;
		}
		if (!geometry.Instances.empty()) {
			bool ready = false;
			std::string error = "source presentation world unavailable";
			if (geometry.World.IsValid() && !state.Universe.IsRemote(geometry.World))
				state.Universe.Enter(geometry.World, [&](ecs::Store &store) {
					ready = CollectPortalEyeGeometry(
						store,
						destination.Authored,
						geometry.Instances,
						geometry.JointFrames,
						demand.Request.Geometry,
						error
					);
				});
			if (!ready) {
				core::Metrics::Count("render.portal_eye.geometry_refused", 1);
				ENGINE_DEBUG("eye geometry for viewport {} refused: {}", view.Slot, error);
				view.EyeImage = Image(view.Slot, key);
				traceEye("geometry-refused");
				return 0;
			}
		}
		demand.DestinationWorld = destination.Authored;
		demand.Binding.World = source.Index;
		demand.Binding.WorldName = sourceName;
		demand.Binding.ViewSlot = view.Slot;
		demand.Binding.Portal = key;
		const auto issued = Submit(source, view.Slot, std::span(&demand, 1), std::span(&destination, 1), now);
		view.EyeImage = Image(view.Slot, key);
		if (issued == 0) traceEye("submit-zero");
		return issued;
	}

	void PortalImageHost::SetContentOwner(
		world::WorldId world, core::Name owner, std::span<const WorldContentOwner> foreign
	) {
		if (!world.IsValid()) return;
		auto found = std::find_if(
			State->ContentBindings.begin(),
			State->ContentBindings.end(),
			[world](const Impl::ContentBinding &binding) { return binding.World == world; }
		);
		if (found == State->ContentBindings.end()) {
			State->ContentBindings.push_back({world, owner, {foreign.begin(), foreign.end()}});
		} else {
			const bool same = found->Owner == owner &&
							  std::equal(
								  found->Foreign.begin(),
								  found->Foreign.end(),
								  foreign.begin(),
								  foreign.end(),
								  [](const WorldContentOwner &left, const WorldContentOwner &right) {
									  return left.World == right.World && left.Owner == right.Owner;
								  }
							  );
			if (same) return;
			found->Owner = owner;
			found->Foreign.assign(foreign.begin(), foreign.end());
		}
		for (auto &producer : State->Producers) {
			if (producer.World == world) producer.Runtime->SetContentOwner(owner, foreign);
		}
	}

	world::PresentationAddress PortalImageHost::Serve(world::WorldId world) {
		if (State->Universe.IsRemote(world) || !State->Universe.NameOf(world).IsValid()) {
			return {};
		}
		return State->Destination({State->Universe.NameOf(world), world});
	}
	size_t PortalImageHost::Submit(
		world::WorldId source,
		size_t viewSlot,
		std::span<const PortalImageDemand> demands,
		std::span<const PortalImageDestination> destinations,
		Time now
	) {
		auto &state = *State;
		const bool eye = demands.size() == 1 && demands.front().Binding.Portal == core::Name("viewport-eye");
		const auto traceEye = [&](const char *status, int detail = -1) {
			if (eye && state.EyeDiagnostic && state.EyeDiagnosticCount++ < 256)
				ENGINE_WARN("portal eye route slot={} status={} detail={}", viewSlot, status, detail);
		};
		if (!state.Clock(now) || demands.size() > MAX_IMPORTED_PORTAL_IMAGES || !source.IsValid() ||
			state.Universe.IsRemote(source)) {
			traceEye("submit-precondition");
			return 0;
		}
		const auto sourceName = state.Universe.NameOf(source);
		if (!sourceName.IsValid()) {
			traceEye("source-name-invalid");
			return 0;
		}
		if (demands.empty()) {
			RemoveViewport(viewSlot);
			traceEye("empty-demand");
			return 0;
		}
		for (size_t index = 0; index < demands.size(); ++index) {
			const auto &demand = demands[index];
			if (demand.Binding.World != source.Index || demand.Binding.WorldName != sourceName ||
				demand.Binding.ViewSlot != viewSlot || !demand.DestinationWorld.IsValid() ||
				demand.Binding.Portal.Text() != demand.Request.Key.PortalKey) {
				traceEye("binding-invalid");
				return 0;
			}
			for (size_t previous = 0; previous < index; ++previous) {
				if (demands[previous].Binding.Portal == demand.Binding.Portal) {
					traceEye("duplicate-demand");
					return 0;
				}
			}
		}
		auto found =
			std::find_if(state.Sources.begin(), state.Sources.end(), [viewSlot](const Impl::Source &entry) {
				return entry.Slot == viewSlot;
			});
		if (found != state.Sources.end() && found->World != source) {
			if (state.EyeDiagnostic && state.EyeDiagnosticCount++ < 256)
				ENGINE_WARN(
					"portal image source replaced slot={} old={} new={}",
					viewSlot,
					state.Universe.NameOf(found->World).Text(),
					sourceName.Text()
				);
			RemoveViewport(viewSlot);
			found = state.Sources.end();
		}
		if (found == state.Sources.end()) {
			if (state.Sources.size() >= MAX_IMPORTED_PORTAL_IMAGES) {
				traceEye("source-capacity");
				return 0;
			}
			auto opened = state.Universe.OpenPresentation(source, PortalReplyChannel(viewSlot));
			if (opened.Status != world::PresentationStatus::Ok) {
				traceEye("open-presentation", static_cast<int>(opened.Status));
				return 0;
			}
			PortalInboxLimits limits;
			// A process-hosted producer can finish within its capture budget while the
			// reply waits behind another world's presentation lane. Retain the issued
			// correlation across that transport delay so its completed image is usable.
			limits.Timeout = std::chrono::seconds(5);
			auto runtime =
				state.Render.CreateSource(state.Universe, source, opened.Address, limits, &state.Resident);
			if (state.DriverBindingsEnabled) runtime->SetEndpointBindings(&state.DriverBindings);
			state.Sources.push_back({source, viewSlot, opened.Address, std::move(runtime), {}});
			found = std::prev(state.Sources.end());
		}
		const auto previousPortals = found->Portals;
		for (const auto portal : previousPortals) {
			if (std::none_of(demands.begin(), demands.end(), [portal](const PortalImageDemand &demand) {
					return demand.Binding.Portal == portal.Name;
				})) {
				found->Runtime->InvalidatePortal(portal.Name.Text());
			}
		}
		found->Portals.clear();
		size_t issued = 0;
		// Only so many can be in flight, and an answered one is asked for again at
		// once. Each submission goes on from the last one issued, so those at the
		// end get their turn.
		const size_t first = found->Next % demands.size();
		for (size_t step = 0; step < demands.size(); ++step) {
			const size_t index = (first + step) % demands.size();
			const auto &demand = demands[index];
			const auto destination = std::find_if(
				destinations.begin(), destinations.end(), [&](const PortalImageDestination &entry) {
					return entry.Authored == demand.DestinationWorld;
				}
			);
			if (destination == destinations.end() || !destination->World.IsValid()) {
				traceEye("destination-world-unavailable");
				// A topology or replica lookup can miss for one frame. Keep a live route so its
				// owned image stays visible while the same capture remains in flight.
				const auto retained = std::find_if(
					previousPortals.begin(), previousPortals.end(), [&](const Impl::DemandedPortal &portal) {
						return portal.Name == demand.Binding.Portal &&
							   state.Universe.NameOf(portal.Destination).IsValid();
					}
				);
				if (retained != previousPortals.end()) found->Portals.push_back(*retained);
				continue;
			}
			found->Portals.push_back({demand.Binding.Portal, destination->World});
			const auto address = state.Destination(*destination);
			if (address.Session == 0) {
				traceEye("endpoint-unavailable");
				found->Runtime->InvalidatePortal(demand.Binding.Portal.Text());
				continue;
			}
			const auto result = found->Runtime->Issue(address, demand.Request, demand.Binding, now);
			if (eye && state.EyeDiagnostic && state.EyeDiagnosticCount++ < 256)
				ENGINE_WARN(
					"portal eye route slot={} status=issue destination={} session={} inbox={} transport={} "
					"request={}",
					viewSlot,
					demand.DestinationWorld.Text(),
					address.Session,
					static_cast<int>(result.Status),
					static_cast<int>(result.Transport),
					result.RequestId
				);
			if (result.Status != PortalInboxStatus::Issued) continue;
			++issued;
			found->Next = index + 1;
		}
		return issued;
	}
	PortalProducerProgress PortalImageHost::Pump(
		float frameSeconds,
		float alpha,
		Time now,
		world::WorldId presentedWorld,
		world::WorldId alsoPresentedWorld
	) {
		auto &state = *State;
		PortalProducerProgress total;
		if (!std::isfinite(frameSeconds) || frameSeconds < 0 || !std::isfinite(alpha) || alpha < 0 ||
			alpha > 1 || !state.Clock(now)) {
			return total;
		}
		state.PruneRetiredProducers();
		for (auto &producer : state.Producers) {
			const auto result = producer.Runtime->Pump(
				frameSeconds,
				alpha,
				now,
				producer.World == presentedWorld || producer.World == alsoPresentedWorld
			);
			total.Requests += result.Requests;
			total.Rendered += result.Rendered;
			total.Reused += result.Reused;
			total.Sent += result.Sent;
			total.Refused += result.Refused;
		}
		state.InboxUse = {};
		for (auto &source : state.Sources) {
			(void)source.Runtime->Poll(now);
			const auto usage = source.Runtime->InboxUsage();
			state.InboxUse.PendingCount += usage.PendingCount;
			state.InboxUse.PendingBytes += usage.PendingBytes;
			state.InboxUse.HeldCount += usage.HeldCount;
			state.InboxUse.HeldBytes += usage.HeldBytes;
			state.InboxUse.DecodedBytes += usage.DecodedBytes;
			state.InboxUse.StaleRejections += usage.StaleRejections;
			state.InboxUse.PendingCapacity += usage.PendingCapacity;
			state.InboxUse.HeldCapacity += usage.HeldCapacity;
			state.InboxUse.PendingByteCapacity += usage.PendingByteCapacity;
			state.InboxUse.HeldByteCapacity += usage.HeldByteCapacity;
		}
		return total;
	}
	PortalInboxUsage PortalImageHost::InboxUsage() const {
		return State->InboxUse;
	}
	bool PortalImageHost::HasPendingUploads() const {
		for (const auto &source : State->Sources)
			if (source.Runtime->HasPendingUploads()) return true;
		return false;
	}
	uint64_t PortalImageHost::Image(size_t viewSlot, core::Name portal) const {
		for (const auto &source : State->Sources) {
			if (source.Slot == viewSlot) {
				return source.Runtime->Image(portal.Text());
			}
		}
		return 0;
	}
	uint64_t PortalImageHost::CurrentImage(size_t viewSlot, core::Name portal) const {
		for (const auto &source : State->Sources)
			if (source.Slot == viewSlot) return source.Runtime->CurrentImage(portal.Text());
		return 0;
	}
	std::optional<PortalImageCapture> PortalImageHost::Capture(size_t viewSlot, core::Name portal) const {
		for (const auto &source : State->Sources)
			if (source.Slot == viewSlot) return source.Runtime->Capture(portal.Text());
		return {};
	}
	void PortalImageHost::RestartRequests() {
		for (auto &source : State->Sources)
			source.Runtime->RestartRequests();
	}

	void PortalImageHost::RemoveViewport(size_t viewSlot) {
		std::erase_if(State->Sources, [&](Impl::Source &source) {
			if (source.Slot != viewSlot) {
				return false;
			}
			source.Runtime.reset();
			(void)State->Universe.ClosePresentation(source.Address);
			return true;
		});
	}
	bool PortalImageHost::RenameReceipts(
		world::WorldId world, std::vector<world::PresentationAddress> &receipts
	) const {
		const core::Name worldName = State->Universe.NameOf(world);
		const auto name = worldName.Text();
		for (const auto &binding : State->ContentBindings) {
			if (binding.World == world) continue;
			if (binding.Owner == worldName ||
				std::any_of(binding.Foreign.begin(), binding.Foreign.end(), [&](const auto &foreign) {
					return foreign.World == worldName || foreign.Owner == worldName;
				}))
				return false;
		}
		for (const auto &source : State->Sources) {
			const bool referenced = source.World == world || source.Runtime->ReferencesWorld(name);
			const bool routed =
				std::any_of(source.Portals.begin(), source.Portals.end(), [world](const auto &portal) {
					return portal.Destination == world;
				});
			if (!referenced && !routed) continue;
			if (referenced ? !source.Runtime->RenameIdle()
						   : !source.Runtime->RenameIdleForUnrelatedRoute(name))
				return false;
		}
		for (const auto &producer : State->Producers)
			if (!producer.Runtime->RenameIdleFor(name)) return false;
		const auto append = [&](const auto &entry) {
			if (entry.World == world &&
				State->Universe.LookupPresentation(world, entry.Address.Channel) == entry.Address)
				receipts.push_back(entry.Address);
		};
		for (const auto &entry : State->Producers)
			append(entry);
		for (const auto &entry : State->Sources)
			append(entry);
		return true;
	}
	void PortalImageHost::RemoveWorld(world::WorldId world, core::Name previousName) {
		if (State->OwnedShaders) {
			auto owner = previousName.IsValid() ? previousName : State->Universe.NameOf(world);
			for (const auto &binding : State->ContentBindings)
				if (binding.World == world) owner = binding.Owner;
			State->OwnedShaders->DropOwner(owner);
		}
		std::erase_if(State->ContentBindings, [world](const Impl::ContentBinding &binding) {
			return binding.World == world;
		});
		for (auto &source : State->Sources) {
			std::erase_if(source.Portals, [&](const Impl::DemandedPortal &portal) {
				if (portal.Destination != world) {
					return false;
				}
				source.Runtime->InvalidatePortal(portal.Name.Text());
				return true;
			});
		}
		std::erase_if(State->Producers, [&](Impl::Producer &producer) {
			if (producer.World != world) {
				return false;
			}
			for (auto &source : State->Sources) {
				source.Runtime->InvalidateEndpoint(producer.Address);
			}
			producer.Runtime.reset();
			(void)State->Universe.ClosePresentation(producer.Address);
			return true;
		});
		std::erase_if(State->Sources, [&](Impl::Source &source) {
			if (source.World != world) {
				return false;
			}
			source.Runtime.reset();
			(void)State->Universe.ClosePresentation(source.Address);
			return true;
		});
	}
	void PortalImageHost::Clear() {
		State->InboxUse = {};
		State->DriverOutbound.clear();
		while (!State->Sources.empty()) {
			RemoveViewport(State->Sources.back().Slot);
		}
		while (!State->Producers.empty()) {
			RemoveWorld(State->Producers.back().World);
		}
		State->ContentBindings.clear();
		State->Resident.Clear();
		for (const auto remote : State->DriverRouteWorlds)
			(void)State->Universe.Destroy(remote);
		State->DriverRouteWorlds.clear();
		State->DriverBindings = {};
	}
}

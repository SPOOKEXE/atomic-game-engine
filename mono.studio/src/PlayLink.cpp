#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/TeleportFollow.hpp>
#include <engine/game/TextChat.hpp>
#include <engine/game/ToolActivation.hpp>
#include <engine/game/ViewerLocale.hpp>
#include <engine/gui/Services.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/QuicSession.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Nameplates.hpp>
#include <engine/script/PlayerGui.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/weather/Clock.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <client/Replicated.hpp>
#include <cmath>
#include <optional>
#include <string>
#include <studio/PlayLink.hpp>
#include <studio/Viewports.hpp>
#include <vector>

namespace studio {

	namespace {
		using engine::core::Name;
		using engine::ecs::Store;
		using engine::replication::ChangeDetection;

		engine::replication::AuthoritySettings StudioLinkSettings() {
			engine::replication::AuthoritySettings settings;
			// `StepMany` decodes every admitted message on Studio's frame thread,
			// so a tick of changes stays close to a served client's.
			settings.MessagesPerTick = 48;
			settings.BytesPerTick = 48 * 1024;
			// A join chunk is a copy into the blob being assembled, and no socket
			// carries it, so a large place arrives in seconds.
			settings.ChunksPerTick = 1024;
			return settings;
		}

		// The most moves the client draws ahead of the newest snapshot. In a
		// running link it is one or two; past this the authority has stopped
		// answering, as it does while a body waits at a portal, and the drawn
		// character waits for it rather than walking on alone.
		constexpr size_t MAXIMUM_PREDICTED_MOVES = 8;

		// The most messages for one player that wait here for the authority to let
		// them go. Past it they stay in the queues they come from.
		constexpr size_t MAXIMUM_PUSHES = engine::replication::MAXIMUM_STAMPED_MESSAGES;

		size_t PosedEntities(Store &store) {
			return store.CountMatching<const engine::scene::Transform>();
		}

		// One of the game's own messages in the frame a session carries.
		//
		// @param after The publication it is to be heard after, or zero for none.
		std::vector<std::byte> Framed(std::span<const std::byte> bytes, uint64_t after = 0) {
			engine::replication::User message;
			message.Bytes.assign(bytes.begin(), bytes.end());
			message.After = after;
			engine::core::ByteWriter writer;
			engine::replication::WriteMessage(writer, message);
			return {writer.Bytes().begin(), writer.Bytes().end()};
		}

		// What `Framed` framed, or nothing.
		std::optional<engine::replication::User> Unframed(std::span<const std::byte> message) {
			engine::core::ByteReader reader(message);
			engine::replication::Message read;
			if (!engine::replication::ReadMessage(reader, read) ||
				read.Kind != engine::replication::MessageKind::User)
				return std::nullopt;
			return std::move(read.User);
		}

		bool IsUser(std::span<const std::byte> message) {
			return engine::replication::PeekMessageKind(message) == engine::replication::MessageKind::User;
		}
	}

	PlayLink::PlayLink() : Server(StudioLinkSettings()) {}

	bool PlayLink::Start(
		engine::world::Universe &universe,
		engine::world::WorldId authority,
		double tickRate,
		std::string &error,
		std::string_view label,
		engine::ecs::Entity adopt
	) {
		if (IsRunning()) {
			error = "this link is already running";
			return false;
		}
		ReplicaRuntime_.reset();

		if (!authority.IsValid() || universe.IsRemote(authority)) {
			error = "there is no local world to be the authority";
			return false;
		}

		const Name authorityName = universe.NameOf(authority);
		if (!authorityName.IsValid()) {
			error = "the authority world no longer exists";
			return false;
		}
		if (adopt != engine::ecs::NULL_ENTITY) {
			bool valid = false;
			universe.Enter(authority, [&](const Store &store) {
				valid = store.Alive(adopt) && store.IsA(adopt, engine::scene::PlayerClass());
			});
			if (!valid) {
				error = "the arriving player no longer exists in the authority world";
				return false;
			}
		}

		engine::world::WorldSettings settings;
		const std::string replicaName = std::string(authorityName.Text()) + " (" + std::string(label) + ")";
		settings.Name = Name(replicaName);
		// Display labels can coincide when players arrive from different worlds.
		// Each link still owns a distinct replica, including its destruction.
		for (size_t suffix = 2; universe.Find(settings.Name).IsValid(); ++suffix) {
			settings.Name = Name(replicaName + " " + std::to_string(suffix));
		}

		// Interpolation delay is measured against the authority's tick rate.
		settings.TickRate = tickRate;
		settings.IdleTickRate = tickRate;

		engine::world::WorldStatus status = engine::world::WorldStatus::Ok;
		const engine::world::WorldId replica = universe.Create(settings, &status);
		if (!replica.IsValid() || status != engine::world::WorldStatus::Ok) {
			error = "could not create the client view: " + std::string(Describe(status));
			return false;
		}

		engine::replication::InterpolationSettings interpolation;
		interpolation.TickRate = tickRate;
		RemoteRequests_.clear();
		Pushes_.clear();
		Heard_.clear();
		engine::script::RuntimeLimits limits;
		limits.Role.Studio = true;
		// The replica starts empty; its client runtime must speak the language the
		// authority's scripts will arrive in.
		universe.Enter(authority, [&](Store &store) {
			bool found = false;
			// Engine defaults run in whatever the game's language is, so they
			// do not name it.
			for (const engine::ecs::Entity script : engine::script::ScriptsIn(store, true, true)) {
				if (!engine::script::ActiveSourceOf(store, script).IsValid() ||
					engine::script::IsEngineDefaultScript(store, script))
					continue;
				limits.EmptyLanguage = engine::script::ActiveLanguageOf(store, script);
				found = true;
				break;
			}
			// A game whose only scripts are player templates (StarterPlayerScripts,
			// StarterGui) still names its language through them.
			if (!found) {
				store.Each<const engine::ecs::InstanceClass>([&](engine::ecs::Entity instance,
																 const engine::ecs::InstanceClass &) {
					if (found || !engine::script::IsSourceContainer(store, instance) ||
						!engine::script::ActiveSourceOf(store, instance).IsValid() ||
						engine::script::IsEngineDefaultScript(store, instance))
						return;
					limits.EmptyLanguage = engine::script::ActiveLanguageOf(store, instance);
					found = true;
				});
			}
		});
		limits.Compute = ComputeHost ? ComputeHost(std::string(settings.Name.Text()))
									 : engine::script::ComputeBridgeFactory{};
		limits.NodeGraphs = NodeGraphs;
		limits.ProfileSources = ProfileSources;

		universe.Enter(
			replica,
			[this, &interpolation, &limits, authorityName, label](
				Store &store, engine::ecs::Scheduler &systems
			) {
				// **Both refusals first, because the build now asks about them.**
				// Replicas cannot publish bus writes or mint authoritative entities,
				// and `BuildReplicatedWorld` opens a VM and installs `GuiService` -
				// each of which asks the store whether minting is legal. Setting the
				// flag afterwards left a window in which the answer was wrong.
				//
				// **The two names beside the flag, because a replica is named
				// apart from what it mirrors.** This world is
				// `"<authority> (client 1)"` so the registry can tell the copies
				// apart, and every string a scene authored still says
				// `"<authority>"` - a `Wormhole.DestinationWorld`, a teleport
				// place. `client::SurveyWorlds` reads these two, so a hole drawn
				// from inside this copy leads to this viewer's copy of the world
				// it names rather than to nothing.
				store.SetResource(engine::world::Replica{true, authorityName, Name(std::string(label))});
				store.SetAdoptOnly(true);

				// Replicas present received state and run the client's own scripts;
				// they do not simulate. The runtime is held by the scheduler, which
				// drops it with the world.
				const auto runtime = client::BuildReplicatedWorld(store, systems, interpolation, limits);
				if (runtime != nullptr && Breakpoints != nullptr) runtime->Debug().Adopt(*Breakpoints);
				ReplicaRuntime_ = runtime;
			}
		);

		// Each client owns a predicted camera before any replica script can ask
		// for `workspace.CurrentCamera`. It is local to this replica and cannot
		// collide with the server's generated runtime camera.
		const ViewportCameraPose initialCamera = DefaultViewportCamera();
		bool cameraCreated = false;
		uint64_t replicaIdentity = 0;
		universe.Enter(replica, [&](Store &store) {
			replicaIdentity = store.Identity();
			cameraCreated =
				client::AimReplicaViewer(store, initialCamera.Frame, {}) != engine::ecs::NULL_ENTITY;
		});
		if (!cameraCreated) {
			error = "could not create the client runtime camera";
			ReplicaRuntime_.reset();
			(void)universe.Destroy(replica);
			return false;
		}

		for (const engine::replication::ReplicatedComponent &component :
			 engine::replication::DefaultReplicatedComponents()) {
			Server.Replicate(Name(component.Name), component.Detection, component.Resource);

			// After `Replicate`, which is what declares the slot this names. The
			// editor applies the same filter as a real server, or playing in the
			// editor and playing for real would send different rows.
			for (const std::string_view tag : component.Suppressors)
				Server.SuppressWhenTagged(Name(component.Name), Name(tag));
		}

		// Cameras made by a server viewport belong to that viewport alone. The
		// transient tag is intentionally absent from the component table, but
		// that alone would still admit the camera's instance, transform and lens
		// into a joining client's snapshot. Filter the entity before structure and
		// component replication so each replica keeps only its predicted viewer.
		// A large world arrives around the player first: the nearest parts go
		// in the preface ahead of the world blob. See `Authority::SetJoinNearness`.
		Server.SetJoinNearness(
			[this](engine::replication::ClientId, engine::ecs::Entity entity, const Store &store) {
				return engine::scene::DistanceFromPlayer(store, Player_, entity);
			},
			engine::scene::JOIN_NEARBY_ENTITIES
		);

		Server.SetInterestBatch([this](
									engine::replication::ClientId,
									const Store &store,
									std::span<const engine::ecs::Entity> entities,
									std::span<uint8_t> accepted
								) {
			// Service lookup walks the hierarchy. Resolve it once for this pass,
			// rather than once per entity, and keep all visibility checks live.
			const bool furnished = engine::scene::PlayersOf(store) != engine::ecs::NULL_ENTITY;
			if (furnished) {
				Visibility_.Select(store, Player_, entities, accepted);
			} else {
				// Bare stores are useful link fixtures; service worlds use real server visibility.
				for (size_t index = 0; index < entities.size(); ++index)
					accepted[index] = !engine::ecs::IsClientLocalInstance(store, entities[index]);
			}
			// Only viewport cameras and the plugin service carry the tag, so find
			// each tagged entity in the ascending candidates rather than asking
			// every candidate.
			for (const engine::ecs::Entity entity : Transient_) {
				const auto found = std::lower_bound(
					entities.begin(),
					entities.end(),
					entity,
					[](engine::ecs::Entity left, engine::ecs::Entity right) { return left.Id < right.Id; }
				);
				if (found != entities.end() && found->Id == entity.Id)
					accepted[static_cast<size_t>(found - entities.begin())] = 0;
			}
			TerrainEdits_.Narrow(Handle.Index, entities, accepted);
		});

		Handle = Server.Admit();

		// **A player and a body in the authority, and the identity in the
		// replica.** This is the studio's version of what `mono.server` does on
		// `OnAdmitted` - a client that is admitted and given nothing to be is a
		// client that watches. The two halves are the same two halves there:
		// the world gains a `Player` and a character, and the viewer is told
		// which player is its own.
		//
		// **Told by writing the resource rather than by sending
		// `game::JoinNotice`.** That message exists because a socket is the only
		// way to reach another process; here the two worlds are two stores in
		// one address space and the notice would be a byte buffer encoded and
		// decoded between two lines of the same function. What crosses a
		// *world* boundary is still nothing - this writes a resource into each
		// world while holding it, which is the same discipline every other
		// studio pass follows.
		universe.Enter(authority, [this, label, adopt](Store &store) {
			engine::scene::ClientVisibilityCache::Observe(store);
			TeleportCursor_ = engine::script::NextTeleportNotice(store);
			// **An adopted player is already in the world with a body.** A
			// teleport rebuilt them there from the arriving payload; admitting a
			// second would put the same person in twice, which is the one thing
			// following a teleport must not do.
			if (adopt != engine::ecs::NULL_ENTITY) {
				Player_ = adopt;
				return;
			}

			if (engine::scene::PlayersOf(store) == engine::ecs::NULL_ENTITY) {
				// A service-free world admits no player, as on a server.
				return;
			}

			Player_ = engine::scene::AddPlayer(store, label);
			if (Player_ != engine::ecs::NULL_ENTITY) {
				// **The interface before the body, which is `mono.server`'s
				// order and for its reason**: a `ScreenGui` a script reaches
				// for from a spawn handler has to exist by the time the handler
				// runs. `StarterGui` is a template and what a player sees is
				// their own copy - see `script::ResetPlayerGui`.
				(void)engine::script::ResetPlayerGui(store, Player_);
				// A game with `CharacterAutoLoads` off makes its own bodies or has none.
				const auto *settings =
					store.Get<engine::scene::PlayersServiceComponent>(engine::scene::PlayersOf(store));
				if (settings == nullptr || settings->CharacterAutoLoads)
					(void)engine::scene::LoadCharacter(store, Player_);
			}
		});

		if (Player_ != engine::ecs::NULL_ENTITY) {
			universe.Enter(authority, [this](Store &store) {
				const Name held = store.InstanceNameOf(Player_);
				PlayerName_ = held.IsValid() ? std::string(held.Text()) : std::string();
			});
		}

		if (Player_ != engine::ecs::NULL_ENTITY) {
			universe.Enter(replica, [this](Store &store) {
				store.SetResource(engine::scene::LocalPlayer{Player_});
			});
		}

		Authority_ = authority;
		Replica_ = replica;
		ReplicaIdentity_ = replicaIdentity;
		Last = LinkReport{};
		TickRate_ = tickRate;
		SetNetwork(engine::net::NetworkSetup(Network_));

		ENGINE_INFO(
			"play: '{}' is served to '{}' in this process", authorityName.Text(), settings.Name.Text()
		);
		return true;
	}

	void PlayLink::ObservePortalTransfer(engine::world::Universe &universe) {
		if (!IsRunning() || Player_ == engine::ecs::NULL_ENTITY) {
			return;
		}
		std::optional<engine::script::PortalTransferReceipt> receipt;
		universe.Enter(Authority_, [&](const Store &store) {
			receipt = engine::script::PortalTransferOfPlayer(store, Player_);
		});
		if (!receipt.has_value()) {
			return;
		}
		const bool first = !PortalTransfer_.has_value() || PortalTransfer_->Id != receipt->Id;
		if (first) {
			DepartingCamera_.reset();
		}
		if (receipt->Stage == engine::script::PortalTransferStage::Refused) {
			DepartingCamera_.reset();
		} else if (first || receipt->Stage == engine::script::PortalTransferStage::Preparing) {
			universe.Enter(Replica_, [&](const Store &store) {
				const auto *active = store.Resource<engine::scene::ActiveCamera>();
				const auto *character =
					store.Get<engine::scene::Character>(engine::scene::CharacterOf(store, Player_));
				if (active != nullptr && character != nullptr &&
					engine::scene::CameraSubjectRoot(store, active->Entity) == character->Root) {
					DepartingCamera_ = engine::scene::CaptureCameraContinuation(store);
				}
			});
		}
		PortalTransfer_ = std::move(receipt);
	}

	std::optional<PortalLinkArrival> PlayLink::FindPortalArrival(engine::world::Universe &universe) const {
		if (!PortalTransfer_.has_value() ||
			PortalTransfer_->Stage == engine::script::PortalTransferStage::Refused) {
			return std::nullopt;
		}
		const auto destination = universe.Find(Name(PortalTransfer_->DestinationWorld));
		if (!destination.IsValid() || destination == Authority_ || universe.IsRemote(destination)) {
			return std::nullopt;
		}
		engine::ecs::Entity player;
		universe.Enter(destination, [&](const Store &store) {
			player = engine::script::PortalTransferPlayer(store, PortalTransfer_->Id);
		});
		if (player == engine::ecs::NULL_ENTITY) {
			return std::nullopt;
		}
		return PortalLinkArrival{destination, player};
	}

	void PlayLink::GatherTransient(Store &store) {
		Transient_.clear();
		store.Each<const engine::scene::TransientComponent>([&](engine::ecs::Entity entity,
																const engine::scene::TransientComponent &) {
			Transient_.push_back(entity);
		});
		std::sort(
			Transient_.begin(), Transient_.end(), [](engine::ecs::Entity left, engine::ecs::Entity right) {
				return left.Id < right.Id;
			}
		);
		TerrainEdits_.Prepare(
			store,
			std::array{engine::scene::TerrainInterest::Viewer{
				Handle.Index, Player_, Server.StatusOf(Handle).Streaming
			}}
		);
	}

	bool PlayLink::StartAfterPortal(
		engine::world::Universe &universe, const PlayLink &departing, double tickRate, std::string &error
	) {
		const auto arrival = departing.FindPortalArrival(universe);
		if (!arrival.has_value()) {
			error = "the exact portal transfer has not arrived";
			return false;
		}
		auto camera = departing.DepartingCamera_;
		if (camera.has_value() &&
			!engine::scene::MapCameraContinuation(*camera, departing.PortalTransfer_->Through)) {
			error = "the portal camera could not be mapped";
			return false;
		}
		Network_ = departing.Network_;
		if (!Start(universe, arrival->World, tickRate, error, departing.PlayerName_, arrival->Player)) {
			return false;
		}
		ArrivingCamera_ = std::move(camera);
		if (ArrivingCamera_.has_value()) {
			universe.Enter(Replica_, [&](Store &store) {
				(void)client::AimReplicaViewer(store, ArrivingCamera_->Frame, ArrivingCamera_->Lens, true);
			});
		}
		return true;
	}

	std::unique_ptr<PlayLink>
	PlayLink::AdvancePortalArrival(engine::world::Universe &universe, double tickRate, std::string &error) {
		error.clear();
		const auto arrival = FindPortalArrival(universe);
		if (PortalSuccessor_ && (!arrival || arrival->World != PortalSuccessor_->AuthorityWorld() ||
								 arrival->Player != PortalSuccessor_->Player())) {
			PortalSuccessor_->Stop(universe);
			PortalSuccessor_.reset();
			error = "the portal destination no longer contains this arrival";
			return {};
		}
		if (!PortalSuccessor_) {
			if (!arrival) {
				return {};
			}
			auto next = std::make_unique<PlayLink>();
			next->SetBreakpoints(Breakpoints);
			next->SetScriptProfiling(ProfileSources);
			if (!next->StartAfterPortal(universe, *this, tickRate, error)) {
				return {};
			}
			PortalSuccessor_ = std::move(next);
		}
		PortalSuccessor_->Step(universe);
		if (!PortalSuccessor_->Client.Joined() || PortalSuccessor_->ArrivingCamera_) {
			return {};
		}
		return std::move(PortalSuccessor_);
	}

	void PlayLink::Step(engine::world::Universe &universe, const RuntimeLookup &runtimeOf) {
		PlayLink *link = this;
		StepMany(universe, std::span<PlayLink *const>(&link, 1), runtimeOf);
	}

	bool PlayLink::FlushPausedState(engine::world::Universe &universe) {
		PlayLink *link = this;
		return FlushPausedMany(universe, std::span<PlayLink *const>(&link, 1)) != 0;
	}

	void PlayLink::SetNetwork(const engine::net::NetworkSetup &network) {
		Network_ = network;
		if (Wire_) {
			Wire_->SetProfile(network.Profile);
		} else if (network.Profile.Active() && IsRunning()) {
			// A player's number is its own, so two clients lose different packets
			// and the same client loses the same ones on the next run.
			Wire_ = std::make_unique<PlayWire>(network, static_cast<uint32_t>(Player_.Id));
			LocaleSent_.clear();
		}
		if (PortalSuccessor_) PortalSuccessor_->SetNetwork(network);
	}

	void PlayLink::InterruptNetwork(double seconds) {
		if (Wire_) Wire_->Interrupt(seconds);
		if (PortalSuccessor_) PortalSuccessor_->InterruptNetwork(seconds);
	}

	void PlayLink::AdvanceNetwork(double seconds) {
		NetworkSeconds_ += seconds;
		if (Wire_) {
			Wire_->Advance(seconds);
			Server.SetAllowance(Handle, Wire_->AllowanceBytes(), Wire_->JoinAllowanceBytes());
		}
		if (PortalSuccessor_) PortalSuccessor_->AdvanceNetwork(seconds);
	}

	size_t PlayLink::PredictedMoves() const {
		if (!Wire_) return MAXIMUM_PREDICTED_MOVES;
		// A round trip of moves is always unanswered here, and twice that while
		// one lost datagram is made good.
		const double late = 2.0 * Wire_->RoundTripSeconds() * TickRate_;
		return MAXIMUM_PREDICTED_MOVES + static_cast<size_t>(std::ceil(late));
	}

	void PlayLink::SendUp(std::span<const std::byte> message) {
		Up_.Count(message);
		Wire_->Up(message);
	}

	void PlayLink::CrossUp() {
		if (!Wire_) return;
		if (!Locale_.empty() && Locale_ != LocaleSent_) {
			SendUp(Framed(engine::game::EncodeViewerLocale(Locale_)));
			LocaleSent_ = Locale_;
		}
		for (const auto &message : RemoteRequests_)
			SendUp(Framed(message));
		for (const auto &send : ChatSends_)
			SendUp(Framed(engine::game::EncodeTextChatSend(send)));
		for (const auto &use : ToolUses_)
			SendUp(Framed(engine::game::EncodeToolActivation(use)));
		for (const auto &request : TeleportRequests_)
			SendUp(Framed(request));
		Locale_.clear();
		RemoteRequests_.clear();
		ChatSends_.clear();
		ToolUses_.clear();
		TeleportRequests_.clear();

		Wire_->Exchange();
		for (PlayWire::Message &message : Wire_->TakeAtAuthority()) {
			const auto kind = engine::replication::PeekMessageKind(message);
			if (kind == engine::replication::MessageKind::Input ||
				kind == engine::replication::MessageKind::InputsAgain) {
				MovesArrived_.push_back(std::move(message));
				continue;
			}
			if (!IsUser(message)) {
				(void)Server.Receive(Handle, message);
				continue;
			}
			auto user = Unframed(message);
			if (!user) continue;
			std::vector<std::byte> *bytes = &user->Bytes;
			engine::script::TextChatSendRequest chat;
			engine::scene::ToolActivationRequest use;
			engine::game::TeleportRequest teleport;
			if (std::string locale; engine::game::DecodeViewerLocale(*bytes, locale))
				Locale_ = std::move(locale);
			else if (engine::game::DecodeTextChatSend(*bytes, chat))
				ChatSends_.push_back(std::move(chat));
			else if (engine::game::DecodeToolActivation(*bytes, use))
				ToolUses_.push_back(use);
			else if (engine::game::DecodeTeleportRequest(*bytes, teleport))
				TeleportRequests_.push_back(std::move(*bytes));
			else
				RemoteRequests_.push_back(std::move(*bytes));
		}
	}

	void PlayLink::ApplyArrivedMoves(Store &store) {
		// A move counts as consumed only once a tick has run on it, because this
		// publish still carries the pose from before it.
		const uint64_t tick = store.Time().Tick;
		if (tick != MovesArrivedAt_) Server.ClearInputs(Handle);
		const size_t before = Server.Inputs(Handle).size();
		for (const PlayWire::Message &message : MovesArrived_)
			(void)Server.Receive(Handle, message);
		MovesArrived_.clear();
		for (const engine::replication::Input &input : Server.Inputs(Handle).subspan(before)) {
			engine::game::MoveInput move;
			if (!engine::game::DecodeMoveInput(input.Bytes, move)) continue;
			(void)engine::game::ApplyMoveInput(store, Player_, move);
			MovesArrivedAt_ = tick;
		}
	}

	void PlayLink::Push() {
		while (!Pushes_.empty()) {
			std::vector<std::byte> &next = Pushes_.front();
			const std::optional<uint64_t> stamp = Server.MessageStamp(Handle, next.size());
			if (!stamp) return;
			Server.NoteMessage(Handle, *stamp, next.size());
			if (Wire_) {
				Wire_->Down(Framed(next, *stamp));
			} else {
				engine::replication::User message;
				message.Bytes = std::move(next);
				message.After = *stamp;
				Await(std::move(message));
			}
			Pushes_.pop_front();
		}
	}

	void PlayLink::Await(engine::replication::User &&message) {
		if (Client.HearsNow(message.After)) {
			Heard_.push_back(std::move(message.Bytes));
			return;
		}
		// The authority sends no more than half of what the replica holds.
		if (!Client.Await(std::move(message)))
			ENGINE_ERROR("play: a message was lost: too many wait for the world they go after");
	}

	void PlayLink::TakeReady() {
		for (auto &bytes : Client.TakeReady())
			Heard_.push_back(std::move(bytes));
		if (Client.Overdue())
			ENGINE_ERROR(
				"play: {} messages were lost: the world they go after did not arrive",
				Client.TakeHeld().size()
			);
	}

	std::vector<PlayWire::Message> PlayLink::CrossDown(std::vector<std::vector<std::byte>> &clockAnchors) {
		const std::span<const std::vector<std::byte>> messages = Server.Outgoing(Handle);
		std::vector<size_t> unreliable;
		for (size_t index = 0; index < messages.size(); index++) {
			if (!Wire_->Offer(messages[index])) {
				Server.Unsent(Handle, index);
				continue;
			}
			const auto kind = engine::replication::PeekMessageKind(messages[index]);
			if (kind && !engine::replication::QuicRouteFor(*kind).Reliable) unreliable.push_back(index);
		}
		for (const auto &anchor : clockAnchors)
			Wire_->Down(Framed(anchor));
		clockAnchors.clear();
		Push();

		Wire_->Exchange();
		for (size_t dropped = Wire_->DroppedAtFlush(); dropped > 0 && !unreliable.empty(); dropped--) {
			Server.Unsent(Handle, unreliable.back());
			unreliable.pop_back();
		}
		std::vector<PlayWire::Message> arrived = Wire_->TakeAtClient();
		std::erase_if(arrived, [this](const PlayWire::Message &message) {
			if (!IsUser(message)) return false;
			Down_.Count(message);
			if (auto user = Unframed(message)) Await(std::move(*user));
			return true;
		});
		return arrived;
	}

	void PlayLink::Deliver(Store &store, std::span<const PlayWire::Message> messages, LinkReport &report) {
		for (const PlayWire::Message &message : messages) {
			report.Bytes += message.size();
			report.Downstream.Count(message);
			report.LargestMessage = std::max(report.LargestMessage, message.size());
			Down_.Count(message);
			(void)Client.Receive(store, message);
		}
	}

	void PlayLink::Acknowledge(LinkReport &report) {
		const auto send = [&](std::span<const std::byte> message) {
			if (message.empty()) return;
			report.Upstream.Count(message);
			if (Wire_) {
				SendUp(message);
				return;
			}
			Up_.Count(message);
			(void)Server.Receive(Handle, message);
		};
		std::vector<std::byte> acknowledgement = Client.Acknowledge();
		// Rows can only go missing where messages can, and one acknowledgement
		// on a reliable channel is enough.
		if (Wire_ && acknowledgement == AcknowledgementSent_) acknowledgement.clear();
		send(acknowledgement);
		if (Wire_) {
			if (!acknowledgement.empty()) AcknowledgementSent_ = std::move(acknowledgement);
			send(Client.Dispute());
			Wire_->Exchange();
		}
	}

	void PlayLink::Record(const Store &store) {
		if (!History_.Due(NetworkSeconds_)) return;
		engine::replication::LinkSample sample;
		if (Wire_) {
			sample = Wire_->Sample();
		} else {
			sample.Link.BytesSent = Up_.TotalBytes();
			sample.Link.BytesReceived = Down_.TotalBytes();
		}
		sample.AtSeconds = NetworkSeconds_;
		sample.Tick = Client.Applied();
		sample.Sent = Up_;
		sample.Received = Down_;
		sample.Rows = Client.Stats().Rows;
		sample.Incomplete = Client.Stats().Incomplete;
		sample.Stale = Client.Stats().Stale;
		if (const auto *prediction = store.Resource<client::LocalPlayerPrediction>())
			sample.Prediction = prediction->Totals;
		History_.Add(sample);
	}

	size_t PlayLink::FlushPausedMany(engine::world::Universe &universe, std::span<PlayLink *const> links) {
		ENGINE_PROFILE("paused play links (batched)");
		struct Pending {
			PlayLink *Link = nullptr;
			LinkReport Report;
			uint64_t ClockPublication = 0;
			bool PhysicsBlocked = false;
			std::vector<std::vector<std::byte>> ClockAnchors;
		};
		const double nowSeconds = engine::core::Clock::Seconds();
		static thread_local std::vector<Pending> pending;
		static thread_local std::vector<engine::replication::Authority::PublishRequest> requests;
		pending.clear();
		requests.clear();
		pending.reserve(links.size());
		requests.reserve(links.size());
		for (PlayLink *link : links) {
			if (link == nullptr || !link->IsRunning()) continue;
			Pending &step = pending.emplace_back();
			step.Link = link;
			step.Report.TotalMessages = link->Last.TotalMessages;
			step.Report.TotalBytes = link->Last.TotalBytes;
			link->CrossUp();
			const auto actualState = universe.StateOf(link->Authority_);
			universe.Enter(link->Authority_, [&](Store &store) {
				if (const auto *work = engine::physics::PhysicsWorkBudgetOf(store); work && work->Blocked) {
					step.PhysicsBlocked = true;
					return;
				}
				// Before anything asks what this client may see.
				(void)engine::scene::SyncReplicate(store);
				(void)engine::weather::SetWeatherWorldPaused(
					store,
					actualState == engine::world::WorldState::Suspended ||
						actualState == engine::world::WorldState::Faulted
				);
				(void)engine::weather::PrepareWeatherClockPublication(store, nowSeconds);
				const auto *publication = store.Resource<engine::scene::WeatherClockPublication>();
				if (!publication || publication->Generation == link->WeatherPublication_) return;
				step.ClockPublication = publication->Generation;
				for (const auto &[provider, clock] : engine::weather::WeatherClockSamples(store)) {
					if (!link->Server.Interested(link->Handle, provider, store)) continue;
					engine::core::ByteWriter encoded;
					engine::scene::WriteWeatherClockUpdate(encoded, provider, clock);
					step.ClockAnchors.emplace_back(encoded.Bytes().begin(), encoded.Bytes().end());
				}
			});
		}
		const auto publish = [&](auto &&self, size_t index) -> void {
			if (index == pending.size()) {
				(void)engine::replication::Authority::PublishMany(requests);
				return;
			}
			Pending &step = pending[index];
			if (step.PhysicsBlocked) {
				self(self, index + 1);
				return;
			}
			PlayLink &link = *step.Link;
			universe.Enter(link.Authority_, [&](Store &store) {
				step.Report.Tick = store.Time().Tick;
				step.Report.ServerEntities = PosedEntities(store);
				link.GatherTransient(store);
				// The tick's scripts have run, so their reparents are placed now.
				(void)engine::scene::SyncReplicate(store);
				requests.push_back({link.Server, store, step.Report.Tick});
				self(self, index + 1);
				requests.pop_back();
			});
		};
		publish(publish, 0);
		size_t delivered = 0;
		for (Pending &step : pending) {
			if (step.PhysicsBlocked) continue;
			PlayLink &link = *step.Link;
			std::vector<PlayWire::Message> crossed;
			if (link.Wire_) crossed = link.CrossDown(step.ClockAnchors);
			const std::span<const PlayWire::Message> messages =
				link.Wire_ ? std::span<const PlayWire::Message>(crossed) : link.Server.Outgoing(link.Handle);
			const double roundTripSeconds = link.Wire_ ? link.Wire_->RoundTripSeconds() : 0.0;
			step.Report.Messages = messages.size();
			step.Report.SignedRows = link.Server.Stats().SignedRows;
			step.Report.SignedBytes = link.Server.Stats().SignedBytes;
			universe.Enter(link.Replica_, [&](Store &store) {
				link.Deliver(store, messages, step.Report);
				// Only a simulated network has these here: the rest of them wait
				// for the replica to run again.
				std::erase_if(link.Heard_, [&](const auto &message) {
					return engine::scene::AcceptWeatherClockUpdate(
						store, message, nowSeconds, roundTripSeconds
					);
				});
				// Out of view on the authority, so out of this world too.
				client::ForgetReplicatedRows(store, link.Client.Forgotten());
				link.Client.ClearForgotten();
				for (const auto &anchor : step.ClockAnchors) {
					++step.Report.Messages;
					step.Report.Bytes += anchor.size();
					step.Report.Downstream.Count(anchor);
					step.Report.LargestMessage = std::max(step.Report.LargestMessage, anchor.size());
					(void)engine::scene::AcceptWeatherClockUpdate(store, anchor, nowSeconds, 0);
				}
				engine::scene::SynchronizeWeatherClocks(store, nowSeconds, roundTripSeconds);
				step.Report.Applied = link.Client.Applied();
				step.Report.ClientEntities = PosedEntities(store);
				client::RecordReplicatedTick(store, step.Report.Applied, link.Client.PublicationRevision());
				link.Record(store);
			});
			if (step.ClockPublication != 0) link.WeatherPublication_ = step.ClockPublication;
			link.Acknowledge(step.Report);
			if (step.Report.Messages != 0) ++delivered;
			step.Report.TotalMessages += step.Report.Messages;
			step.Report.TotalBytes += step.Report.Bytes;
			link.Last = step.Report;
		}
		return delivered;
	}

	void PlayLink::TellEyes(engine::world::Universe &universe, std::span<PlayLink *const> links) {
		for (size_t index = 0; index < links.size(); ++index) {
			if (links[index] == nullptr || !links[index]->IsRunning()) continue;
			const engine::world::WorldId authority = links[index]->Authority_;
			const auto sharesAuthority = [authority](const PlayLink *link) {
				return link != nullptr && link->IsRunning() && link->Authority_ == authority;
			};
			// Once for each authority, by its first client.
			if (std::ranges::any_of(links.first(index), sharesAuthority)) continue;
			engine::scene::OriginOnlookers onlookers;
			for (const PlayLink *link : links) {
				if (!sharesAuthority(link)) continue;
				universe.Enter(link->Replica_, [&onlookers](const Store &store) {
					const auto *active = store.Resource<engine::scene::ActiveCamera>();
					const auto *placement =
						active == nullptr ? nullptr : store.Get<engine::scene::Transform>(active->Entity);
					if (placement != nullptr)
						onlookers.Eyes.push_back(
							engine::world::WorldPointOf(store, placement->Frame.Position)
						);
				});
			}
			universe.Enter(authority, [&onlookers](Store &store) {
				store.SetResource(std::move(onlookers));
			});
		}
	}

	void PlayLink::AlignOrigins(engine::world::Universe &universe, std::span<PlayLink *const> links) {
		for (const PlayLink *link : links) {
			if (link == nullptr || !link->IsRunning()) continue;
			engine::world::WorldOrigin wanted;
			universe.Enter(link->Authority_, [&wanted](const Store &store) {
				wanted = engine::world::WorldOriginOf(store);
			});
			universe.Enter(link->Replica_, [&wanted](Store &store) {
				const engine::world::WorldOrigin held = engine::world::WorldOriginOf(store);
				// Steps of another size come with the first message.
				if (held.Step != wanted.Step || held.Steps == wanted.Steps) return;
				(void)engine::world::ShiftWorldOrigin(
					store,
					{wanted.Steps[0] - held.Steps[0],
					 wanted.Steps[1] - held.Steps[1],
					 wanted.Steps[2] - held.Steps[2]}
				);
			});
		}
	}

	void PlayLink::StepMany(
		engine::world::Universe &universe, std::span<PlayLink *const> links, const RuntimeLookup &runtimeOf
	) {
		ENGINE_PROFILE("play links (batched)");

		struct Pending {
			PlayLink *Link = nullptr;
			LinkReport Report;
			uint64_t ClockPublication = 0;
			bool PhysicsBlocked = false;
			std::vector<std::vector<std::byte>> ClockAnchors;
		};
		const double nowSeconds = engine::core::Clock::Seconds();
		static thread_local std::vector<Pending> pending;
		static thread_local std::vector<engine::replication::Authority::PublishRequest> requests;
		static thread_local std::vector<engine::ecs::Entity> spawned;
		pending.clear();
		requests.clear();
		pending.reserve(links.size());
		requests.reserve(links.size());

		// Inputs and respawns mutate their own worlds and stay on the universe's
		// driver thread. Each authority entry combines both operations, reducing
		// the scoped world crossings before the compute batch begins.
		{
			ENGINE_PROFILE("play links.prepare");
			for (PlayLink *link : links) {
				if (link == nullptr || !link->IsRunning()) {
					continue;
				}
				link->ObservePortalTransfer(universe);

				Pending &step = pending.emplace_back();
				step.Link = link;
				step.Report.TotalMessages = link->Last.TotalMessages;
				step.Report.TotalBytes = link->Last.TotalBytes;

				// **One move per ticked frame, predicted locally as it is read.** It is
				// numbered by the replica's ticks, so a frame that ran several leaves a
				// gap, which stands for the ticks the authority kept the move before.
				// The replica draws its own character from the prediction, so
				// the key moves it on this frame rather than a snapshot buffer
				// later. A frame that did not tick sends nothing new: the
				// authority keeps the last direction, and the prediction has
				// already advanced by exactly one tick for it.
				engine::game::MoveInput arrived;
				bool hasInput = false;
				if (link->Player_ != engine::ecs::NULL_ENTITY) {
					engine::game::MoveInput wanted;
					universe.Enter(link->Replica_, [&wanted, &arrived, &hasInput, link](Store &store) {
						for (auto &send : engine::script::TakeTextChatOutbox(store))
							link->ChatSends_.push_back(std::move(send));
						engine::script::SubmitRemoteEvents(store, [link](std::span<const std::byte> message) {
							link->RemoteRequests_.emplace_back(message.begin(), message.end());
							return true;
						});
						link->Locale_ = engine::scene::ViewerLocale(store);
						for (const auto &use : engine::scene::TakeToolActivationOutbox(store))
							link->ToolUses_.push_back(use);
						engine::game::SubmitTeleportRequests(store, [link](std::span<const std::byte> bytes) {
							link->TeleportRequests_.emplace_back(bytes.begin(), bytes.end());
							return true;
						});
						const uint64_t tick = store.Time().Tick;
						if (tick == link->MoveReadTick_) return;
						const uint64_t ticks =
							link->MoveReadTick_ != 0 && tick > link->MoveReadTick_
								? std::min(tick - link->MoveReadTick_, client::MAXIMUM_HELD_TICKS)
								: 1;
						link->MoveReadTick_ = tick;
						// Predicted now, ahead of the tick this frame may or may not run.
						client::StandPredictionAt(store, tick + 1);
						// What the control script asked for this tick, stamped as a
						// client stamps it: the possession this replica holds and
						// the crossing it read the direction against.
						wanted = engine::game::ReadLocalMove(store, link->Player_);
						engine::scene::ConsumeLocalJump(store);
						if (auto *input = store.ResourceMutable<engine::scene::InputState>();
							input != nullptr) {
							input->ConsumeTaps();
						}
						if (auto *controllers = store.ResourceMutable<engine::scene::ControllerState>();
							controllers != nullptr) {
							controllers->ConsumeTaps();
						}
						const std::vector<std::byte> encoded = engine::game::EncodeMoveInput(wanted);
						hasInput = engine::game::DecodeMoveInput(encoded, arrived);
						if (hasInput) {
							link->MoveSequence_ += ticks;
							(void)link->Moves_.Record(link->MoveSequence_, encoded);
							if (link->Wire_) {
								const engine::replication::Input input{
									link->MoveSequence_, encoded, link->Repeats_.Next()
								};
								engine::core::ByteWriter writer;
								engine::replication::WriteMessage(writer, input);
								link->SendUp(writer.Bytes());
								link->Repeats_.Took(input);
								engine::core::ByteWriter again;
								if (link->Repeats_.Write(again, link->Client.ConsumedInput()))
									link->SendUp(again.Bytes());
							}
							engine::scene::NoteLocalEditsSent(store, link->MoveSequence_);
							if (link->Moves_.Ahead() <= link->PredictedMoves()) {
								ENGINE_PROFILE_CAT(
									"predict own character", engine::core::ProfileCategory::Simulation
								);
								client::PredictLocalPlayerMove(store, arrived, store.Time().Delta, ticks);
							}
						}
					});
				}
				link->CrossUp();

				const auto actualState = universe.StateOf(link->Authority_);
				universe.Enter(
					link->Authority_,
					[link, hasInput, &arrived, &runtimeOf, &step, actualState, nowSeconds](Store &store) {
						if (const auto *work = engine::physics::PhysicsWorkBudgetOf(store);
							work && work->Blocked) {
							step.PhysicsBlocked = true;
							return;
						}
						// Before anything asks what this client may see.
						(void)engine::scene::SyncReplicate(store);
						(void)engine::weather::SetWeatherWorldPaused(
							store,
							actualState == engine::world::WorldState::Suspended ||
								actualState == engine::world::WorldState::Faulted
						);
						(void)engine::weather::PrepareWeatherClockPublication(store, nowSeconds);
						if (const auto *publication =
								store.Resource<engine::scene::WeatherClockPublication>();
							publication && publication->Generation != link->WeatherPublication_) {
							step.ClockPublication = publication->Generation;
							for (const auto &[provider, clock] :
								 engine::weather::WeatherClockSamples(store)) {
								if (!link->Server.Interested(link->Handle, provider, store)) continue;
								engine::core::ByteWriter encoded;
								engine::scene::WriteWeatherClockUpdate(encoded, provider, clock);
								step.ClockAnchors.emplace_back(
									encoded.Bytes().begin(), encoded.Bytes().end()
								);
							}
						}
						// Identity comes from this admitted link, never from the message.
						for (const auto &message : link->RemoteRequests_)
							(void)engine::script::AcceptRemoteEvent(store, message, link->Player_);
						link->RemoteRequests_.clear();
						engine::script::DeliverRemoteEvents(
							store, link->Player_, [link](std::span<const std::byte> message) {
								if (link->Pushes_.size() >= MAXIMUM_PUSHES) return false;
								link->Pushes_.emplace_back(message.begin(), message.end());
								return true;
							}
						);
						// Chat as the server host carries it: the sender is this
						// link's player, and only messages addressed to it come back.
						engine::script::ReachTextChat(store).Fanout = true;
						for (const auto &send : link->ChatSends_)
							(void)engine::script::SubmitTextChat(
								store, link->Player_, send.Channel, send.Text
							);
						link->ChatSends_.clear();
						if (!link->Locale_.empty())
							(void)engine::scene::SetPlayerLocale(store, link->Player_, link->Locale_);
						for (const auto &use : link->ToolUses_)
							(void)engine::scene::AcceptToolActivation(store, link->Player_, use);
						link->ToolUses_.clear();
						for (const auto &request : link->TeleportRequests_)
							if (auto reply = engine::game::AnswerTeleportRequest(
									runtimeOf ? runtimeOf(link->Authority_) : nullptr,
									store,
									link->Player_,
									request
								))
								link->Pushes_.push_back(std::move(*reply));
						link->TeleportRequests_.clear();
						for (auto &[player, notice] :
							 engine::game::TeleportNoticeMessages(store, link->TeleportCursor_))
							if (player == link->Player_) link->Pushes_.push_back(std::move(notice));
						engine::script::DeliverTextChat(
							store, link->Player_, [link](const engine::script::TextChatMessage &message) {
								if (link->Pushes_.size() >= MAXIMUM_PUSHES) return false;
								auto encoded = engine::game::EncodeTextChatMessage(message);
								if (!encoded.empty()) link->Pushes_.push_back(std::move(encoded));
								return true;
							}
						);
						if (link->Wire_) {
							link->ApplyArrivedMoves(store);
						} else if (hasInput) {
							(void)engine::game::ApplyMoveInput(store, link->Player_, arrived);
							link->MovesApplied_.push_back({link->MoveSequence_, store.Time().Tick});
						}

						spawned.clear();
						(void)engine::scene::UpdateRespawns(store, spawned);
						for (const engine::ecs::Entity player : spawned) {
							(void)engine::script::ResetPlayerGui(store, player);
						}
						(void)engine::script::SyncNameplates(store);
					}
				);
			}
		}

		// Keep every authority store scoped until the engine's one signing
		// dispatch has joined. `Authority::PublishMany` reads the gathered column
		// runs on workers and completes each publish before this recursion unwinds.
		const auto publish = [&](auto &&self, size_t index) -> void {
			if (index == pending.size()) {
				(void)engine::replication::Authority::PublishMany(requests);
				return;
			}

			Pending &step = pending[index];
			PlayLink &link = *step.Link;
			if (step.PhysicsBlocked) {
				self(self, index + 1);
				return;
			}
			universe.Enter(link.Authority_, [&](Store &store) {
				step.Report.Tick = store.Time().Tick;
				step.Report.ServerEntities = PosedEntities(store);
				link.GatherTransient(store);
				// The tick's scripts have run, so their reparents are placed now.
				(void)engine::scene::SyncReplicate(store);
				requests.push_back({link.Server, store, step.Report.Tick});
				self(self, index + 1);
				requests.pop_back();
			});
		};
		publish(publish, 0);

		{
			ENGINE_PROFILE("play links.deliver");
			for (Pending &step : pending) {
				if (step.PhysicsBlocked) continue;
				PlayLink &link = *step.Link;
				std::vector<PlayWire::Message> crossed;
				if (link.Wire_)
					crossed = link.CrossDown(step.ClockAnchors);
				else
					link.Push();
				const std::span<const PlayWire::Message> messages =
					link.Wire_ ? std::span<const PlayWire::Message>(crossed)
							   : link.Server.Outgoing(link.Handle);
				const double roundTripSeconds = link.Wire_ ? link.Wire_->RoundTripSeconds() : 0.0;
				step.Report.Messages = messages.size();
				step.Report.Deferred = link.Server.Stats().Deferred;
				step.Report.SignedRows = link.Server.Stats().SignedRows;
				step.Report.SignedBytes = link.Server.Stats().SignedBytes;

				universe.Enter(
					link.Replica_, [&link, &step, messages, nowSeconds, roundTripSeconds](Store &store) {
						link.Deliver(store, messages, step.Report);
						link.TakeReady();
						// Everything for this player is in one list, so each message is
						// offered to its readers in turn, as a client offers them.
						const auto replicaRuntime = link.ReplicaRuntime_.lock();
						for (const auto &message : link.Heard_) {
							if (engine::script::AcceptRemoteEvent(store, message)) continue;
							engine::script::TextChatMessage chat;
							if (engine::game::DecodeTextChatMessage(message, chat))
								engine::script::AcceptTextChatMessage(store, std::move(chat));
							else if (!engine::scene::AcceptWeatherClockUpdate(
										 store, message, nowSeconds, roundTripSeconds
									 ))
								(void)engine::game::AcceptTeleportMessage(
									replicaRuntime.get(), store, message
								);
						}
						link.Heard_.clear();
						// Out of view on the authority, so out of this world too.
						client::ForgetReplicatedRows(store, link.Client.Forgotten());
						link.Client.ClearForgotten();
						for (const auto &anchor : step.ClockAnchors) {
							++step.Report.Messages;
							step.Report.Bytes += anchor.size();
							step.Report.Downstream.Count(anchor);
							step.Report.LargestMessage = std::max(step.Report.LargestMessage, anchor.size());
							(void)engine::scene::AcceptWeatherClockUpdate(store, anchor, nowSeconds, 0);
						}
						engine::scene::SynchronizeWeatherClocks(store, nowSeconds, roundTripSeconds);

						step.Report.Applied = link.Client.Applied();
						step.Report.ClientEntities = PosedEntities(store);
						client::RecordReplicatedTick(
							store, step.Report.Applied, link.Client.PublicationRevision()
						);
						// The snapshot is the authority's correction: the local
						// character restarts from it and replays what it has not seen.
						// A move applied on an authority tick older than this
						// snapshot's has been simulated into it. A publish that had
						// nothing to send and deferred nothing answers for its tick
						// too: nothing this client holds changed, so the moves before
						// it are settled. Without that, a quiet world (nobody moving,
						// no camera churning on the authority) leaves every move
						// pending and the client stops predicting the first step.
						const bool quiet = messages.empty() && step.Report.Deferred == 0;
						const uint64_t answered =
							quiet ? std::max(step.Report.Applied, step.Report.Tick) : step.Report.Applied;
						auto &applied = link.MovesApplied_;
						auto simulated = applied.begin();
						while (simulated != applied.end() && simulated->second < answered) {
							(void)link.Moves_.Reconcile(simulated->first);
							++simulated;
						}
						applied.erase(applied.begin(), simulated);
						// Over a simulated network the client knows only what the
						// authority told it, as a real one does.
						if (link.Wire_) (void)link.Moves_.Reconcile(link.Client.ConsumedInput());
						const std::span<const engine::replication::Input> pendingMoves =
							link.Moves_.Pending();
						client::ReconcileLocalPlayerPrediction(
							store,
							step.Report.Applied,
							pendingMoves.first(std::min(pendingMoves.size(), link.PredictedMoves()))
						);
						link.Record(store);
						if (link.ArrivingCamera_.has_value()) {
							const auto *active = store.Resource<engine::scene::ActiveCamera>();
							const auto *character = store.Get<engine::scene::Character>(
								engine::scene::CharacterOf(store, link.Player_)
							);
							if (active != nullptr && character != nullptr &&
								engine::scene::ApplyCameraContinuation(
									store, active->Entity, character->Humanoid, *link.ArrivingCamera_
								)) {
								link.ArrivingCamera_.reset();
							}
						}
					}
				);
				if (step.ClockPublication != 0) link.WeatherPublication_ = step.ClockPublication;

				link.Acknowledge(step.Report);

				step.Report.TotalMessages += step.Report.Messages;
				step.Report.TotalBytes += step.Report.Bytes;
				link.Last = step.Report;
			}
		}
		for (const Pending &step : pending) {
			if (step.PhysicsBlocked) continue;
			universe.Enter(step.Link->Authority_, [&](Store &store) {
				if (const auto *held = store.Resource<engine::scene::WeatherClockPublication>();
					held && held->Pending && held->Generation == step.Link->WeatherPublication_) {
					auto delivered = *held;
					delivered.Pending = false;
					store.SetResource(delivered);
				}
			});
		}
	}

	void PlayLink::SetScriptProfiling(bool enabled) {
		ProfileSources = enabled;
		if (const auto runtime = ReplicaRuntime_.lock()) runtime->SetScriptProfiling(enabled);
		if (PortalSuccessor_) PortalSuccessor_->SetScriptProfiling(enabled);
	}

	uint64_t PlayLink::ReplicaRuntimeIdentity() const {
		const auto runtime = ReplicaRuntime_.lock();
		return runtime != nullptr ? runtime->Identity() : 0;
	}

	bool PlayLink::DeliverGuiEvents(std::span<const engine::gui::GuiEvent> events) {
		if (!IsRunning()) return false;
		const auto runtime = ReplicaRuntime_.lock();
		if (runtime == nullptr) return false;
		runtime->DeliverGuiEvents(events);
		return true;
	}

	void PlayLink::Stop(engine::world::Universe &universe) {
		ReplicaRuntime_.reset();
		if (!IsRunning()) {
			return;
		}
		if (PortalSuccessor_) {
			PortalSuccessor_->Stop(universe);
			PortalSuccessor_.reset();
		}

		// **The player goes before the world it is a player of.** Destroying the
		// instance is what makes `scene.ownership`'s reclaim fire - a body owned
		// by an entity that is no longer alive is a body nothing will ever
		// simulate again - and it takes the character with it, because
		// `RemoveCharacter` is what `DestroyInstance` on a `Player` cannot do
		// for itself.
		if (Player_ != engine::ecs::NULL_ENTITY && Authority_.IsValid()) {
			const engine::ecs::Entity player = Player_;
			universe.Enter(Authority_, [player](Store &store) {
				(void)engine::scene::RemoveCharacter(store, player);
				store.DestroyInstance(player);
			});
		}
		Player_ = engine::ecs::Entity{};

		// Clear handles before destroying the world; other editor systems inspect them.
		const engine::world::WorldId replica = Replica_;
		Replica_ = engine::world::WorldId{};
		Authority_ = engine::world::WorldId{};
		WeatherPublication_ = 0;
		Last = LinkReport{};
		PortalTransfer_.reset();
		DepartingCamera_.reset();
		ArrivingCamera_.reset();

		universe.Destroy(replica);

		Server = engine::replication::Authority{};
		Client = engine::replication::Replica{};
		Handle = engine::replication::ClientId{};
		RemoteRequests_.clear();
		Pushes_.clear();
		Heard_.clear();
		ChatSends_.clear();
		ToolUses_.clear();
		TeleportRequests_.clear();
		Wire_.reset();
		MovesArrived_.clear();
		Repeats_ = {};
		LocaleSent_.clear();
		AcknowledgementSent_.clear();
		History_.Clear();
		Up_ = {};
		Down_ = {};
	}
}

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/replication/SpatialInterest.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/world/CellGrid.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <bit>
#include <client/Replicated.hpp>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <loadtest/Session.hpp>
#include <loadtest/Travel.hpp>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <server/Simulation.hpp>
#include <stdexcept>
#include <unified/NetworkLab.hpp>
#include <utility>

namespace unified {
	namespace {
		using engine::core::CFrame;
		using engine::core::Name;
		using engine::core::Vector3;
		using engine::ecs::Entity;
		using engine::ecs::NULL_ENTITY;
		using engine::ecs::Phase;
		using engine::ecs::Scheduler;
		using engine::ecs::Store;
		using engine::net::NetworkProfile;
		using engine::replication::ClientId;
		using engine::replication::Connector;
		using engine::replication::Listener;
		using engine::scene::Transform;

		// Two poses closer than this are the same pose once one of them has been
		// through the wire's position grid.
		constexpr float SAME_PLACE = 0.1f;

		// FNV-1a over values. It has to tell two runs apart and nothing more.
		class Fingerprint {
		  public:
			void Add(uint64_t value) {
				for (int byte = 0; byte < 8; byte++) {
					Value ^= (value >> (byte * 8)) & 0xffu;
					Value *= 1099511628211ull;
				}
			}
			void Add(const Vector3 &at) {
				Add(std::bit_cast<uint32_t>(at.X));
				Add(std::bit_cast<uint32_t>(at.Y));
				Add(std::bit_cast<uint32_t>(at.Z));
			}
			uint64_t Of() const {
				return Value;
			}

		  private:
			uint64_t Value = 14695981039346656037ull;
		};

		// One worker, as the rest of this module runs: the order work is done in
		// is part of what has to repeat.
		struct Workers {
			Workers() {
				engine::parallel::Jobs::Start(1);
			}
			~Workers() {
				engine::parallel::Jobs::Stop();
			}
		};

		// A small game server: a floor, the engine's physics and scripts, a
		// listener, and a character for every client that asks to play.
		struct Host {
			double Now = 0.0;
			const double Step;
			uint64_t Beat = 0;
			Store World{"lab.authority"};
			Scheduler Systems;
			std::shared_ptr<engine::script::Runtime> Scripts;
			std::vector<std::unique_ptr<engine::net::Transport>> Ends;
			std::unique_ptr<Listener> Server;
			Entity Workspace;

			struct Player {
				ClientId Client;
				Entity Instance;
				bool Told = false;
			};
			// By client slot. Ordered, because the order players are made in is
			// what numbers them.
			std::map<uint32_t, Player> Players;
			// Told of each input the world is given.
			std::function<void(const engine::replication::Input &)> HeardInput;

			// @param rate    Ticks a second.
			// @param clients How many transports to make beside the server's.
			Host(double rate, size_t clients) : Step(1.0 / rate) {
				server::RegisterServerComponents();
				engine::scene::RegisterSceneClasses();
				engine::physics::RegisterPhysicsComponents();
				(void)engine::script::ScriptClass();
				Workspace = engine::scene::InstallServices(World);
				// A world admits fifty unless its game says otherwise.
				World.GetMutable<engine::scene::PlayersServiceComponent>(engine::scene::PlayersOf(World))
					->MaxPlayers = static_cast<int32_t>(clients) + 1;
				engine::physics::PreparePhysicsWorld(World);
				Systems.Add("previous", Phase::PreSimulation, engine::scene::CapturePreviousTransforms);
				engine::physics::RegisterPhysicsSystems(Systems);
				engine::physics::RegisterCharacterSystems(Systems);
				Place({0.0f, -1.0f, 0.0f}, {2000.0f, 2.0f, 2000.0f});

				World.SetResource(engine::script::SourceCache{});
				(void)engine::script::InstallDefaultPlayerScripts(World);
				engine::script::RuntimeLimits limits;
				limits.Role = engine::script::HostRole::OfServer();
				std::string error;
				Scripts = engine::game::StartWorldScripts(World, Systems, limits, error);
				if (Scripts == nullptr) throw std::runtime_error("the lab's world would not start: " + error);

				Ends = engine::net::MakeLoopbackTransport(clients + 1);
				engine::replication::ListenerSettings listening;
				listening.MaximumClients = clients + 1;
				// The transport's own draws, so that a run repeats.
				listening.Quic.Connection.ScheduleSeed = 1;
				Server = std::make_unique<Listener>(*Ends[0], listening);
				for (const auto &component : engine::replication::DefaultReplicatedComponents()) {
					Server->Authority().Replicate(
						Name(component.Name), component.Detection, component.Resource
					);
					for (const std::string_view tag : component.Suppressors)
						Server->Authority().SuppressWhenTagged(Name(component.Name), Name(tag));
				}
				Server->OnUserMessage([this](ClientId client, std::span<const std::byte> message) {
					engine::game::PortalSessionMessage asked;
					if (!engine::game::DecodePortalSession(message, asked) ||
						asked.Kind != engine::game::PortalSessionKind::Fresh)
						return;
					Player &player = Players[client.Index];
					player.Client = client;
					player.Told = false;
					// On a ring, so nobody is spawned inside anybody else.
					const float angle = static_cast<float>(client.Index) * 2.399963f;
					const float out = 3.0f * std::sqrt(static_cast<float>(client.Index));
					player.Instance = engine::scene::AddPlayer(
						World, "Player" + std::to_string(client.Index), false, client.Index + 1
					);
					(void)engine::scene::LoadCharacter(
						World,
						player.Instance,
						CFrame{Vector3{out * std::cos(angle), 0.0f, out * std::sin(angle)}}
					);
				});
				Server->OnDropped([this](ClientId client) {
					const auto found = Players.find(client.Index);
					if (found == Players.end() || !(found->second.Client == client)) return;
					(void)engine::scene::RemoveCharacter(World, found->second.Instance);
					World.DestroyInstance(found->second.Instance);
					Players.erase(found);
				});
			}

			Entity Place(const Vector3 &at, const Vector3 &size) {
				engine::scene::PartDesc part;
				part.Frame = CFrame{at};
				part.Size = size;
				part.Simulated = false;
				const Entity made = engine::scene::MakePart(World, part);
				(void)World.SetParent(made, Workspace);
				return made;
			}

			// The root of a client's character, or null.
			Entity RootOf(Entity player) const {
				const auto *rig =
					World.Get<engine::scene::Character>(engine::scene::CharacterOf(World, player));
				return rig == nullptr ? NULL_ENTITY : rig->Root;
			}

			// One tick of a server, up to where it publishes: what arrived, a
			// step of the world.
			void Simulate() {
				Now += Step;
				Server->Poll(Now);
				for (auto &[slot, player] : Players) {
					if (player.Told) continue;
					player.Told =
						Server->SendTo(player.Client, engine::game::EncodeJoinNotice({player.Instance}), Now);
				}
				for (const auto &submission : Server->Inputs()) {
					const auto found = Players.find(submission.Client.Index);
					if (found == Players.end()) continue;
					for (const engine::replication::Input &input : submission.Inputs) {
						if (HeardInput) HeardInput(input);
						engine::game::MoveInput move;
						if (engine::game::DecodeMoveInput(input.Bytes, move))
							(void)engine::game::ApplyMoveInput(
								World, found->second.Instance, move, input.Tick
							);
					}
				}
				Server->ClearInputs();
				World.ClearChanges();
				World.SetFrame(static_cast<float>(Step), 0.0f);
				Systems.Tick(World, static_cast<float>(Step));
			}

			void Publish() {
				Server->Publish(World, ++Beat, Now);
				Server->Advance(Now);
			}
		};

		// A virtual client of the load test, on this host's clock.
		std::unique_ptr<loadtest::Session>
		Join(Host &host, size_t end, const NetworkProfile &profile, uint32_t seed, uint32_t inputEvery) {
			loadtest::SessionSettings settings;
			settings.Server = host.Ends[0]->Local();
			settings.Network = profile;
			settings.NetworkSeed = seed;
			settings.StallSeconds = 60.0;
			settings.InputEveryTicks = inputEvery;
			settings.HeadingRadians = static_cast<float>(end) * 2.399963f;
			settings.RandomHeadingSeed = seed + 1;
			settings.SessionOrdinal = static_cast<uint32_t>(end);
			settings.Now = [&host] { return host.Now; };
			settings.MakeTransport = [&host, end] { return std::move(host.Ends[end]); };
			return std::make_unique<loadtest::Session>(settings, host.Now);
		}

		void Note(LabResult &result, const char *name, double value) {
			result.Numbers.push_back({name, value});
		}

		void Expect(LabResult &result, bool holds, const std::string &what) {
			if (!holds) result.Failures.push_back(what);
		}

		// What the simulated network did to one client, folded into the numbers.
		void NoteNetwork(LabResult &result, const engine::net::LossyTransport &link) {
			const engine::net::LossStatistics &down = link.Stats();
			const engine::net::LossStatistics &up = link.OutboundStats();
			Note(result, "datagrams_down", static_cast<double>(down.Arrived));
			Note(result, "datagrams_up", static_cast<double>(up.Arrived));
			Note(result, "lost_down", static_cast<double>(down.Dropped));
			Note(result, "lost_up", static_cast<double>(up.Dropped));
			Note(result, "lost_at_queue", static_cast<double>(down.DroppedInQueue + up.DroppedInQueue));
		}

		// How far the furthest of these entities is from where the server has it,
		// infinite when one is missing.
		float Apart(const Store &server, const Store &client, std::span<const Entity> entities) {
			float worst = 0.0f;
			for (const Entity entity : entities) {
				const Transform *there = server.Get<Transform>(entity);
				const Transform *here = client.Alive(entity) ? client.Get<Transform>(entity) : nullptr;
				if (there == nullptr || here == nullptr) return std::numeric_limits<float>::infinity();
				worst = std::max(worst, (there->Frame.Position - here->Frame.Position).Magnitude());
			}
			return worst;
		}

		// ---------------------------------------------------------------- prediction

		// A client that draws its own character ahead of the server, through the
		// functions `client::Client` runs.
		struct PredictingClient {
			Host &Game;
			Store World{"lab.replica"};
			Scheduler Systems;
			std::shared_ptr<engine::script::Runtime> Scripts;
			engine::net::LossyTransport Link;
			std::unique_ptr<Connector> Wire;
			uint64_t InputTick = 0;
			bool Asked = false;

			PredictingClient(Host &host, const NetworkProfile &profile, uint32_t seed)
				: Game(host), Link(std::move(host.Ends[1]), [&] {
					  auto settings = engine::net::SettingsFor(profile, engine::net::LinkEnd::Client, seed);
					  settings.Now = [&host] { return host.Now; };
					  return settings;
				  }()) {
				engine::replication::InterpolationSettings interpolation;
				interpolation.TickRate = 1.0 / host.Step;
				Scripts = client::BuildReplicatedWorld(World, Systems, interpolation);
				World.SetAdoptOnly(true);
				engine::replication::ConnectorSettings joining;
				joining.Quic.Connection.ScheduleSeed = 2;
				Wire = std::make_unique<Connector>(Link, host.Ends[0]->Local(), host.Now, joining);
				Wire->OnUserMessage([this](std::span<const std::byte> message) {
					engine::game::JoinNotice notice;
					if (engine::game::DecodeJoinNotice(message, notice))
						World.SetResource(engine::scene::LocalPlayer{notice.Player});
				});
			}

			const client::LocalPlayerPrediction *Prediction() const {
				return World.Resource<client::LocalPlayerPrediction>();
			}

			std::optional<Vector3> Drawn() const {
				const auto *pose = World.Resource<engine::scene::RenderPose>();
				if (pose == nullptr || pose->Root == NULL_ENTITY) return std::nullopt;
				return pose->Frame.Position;
			}

			void Tick(const Vector3 &direction) {
				Wire->Poll(World, Game.Now);
				if (!Asked && Wire->Admitted()) {
					engine::game::PortalSessionMessage fresh;
					fresh.Kind = engine::game::PortalSessionKind::Fresh;
					fresh.Attempt = 1;
					Asked = Wire->SendUser(engine::game::EncodePortalSession(fresh), Game.Now);
				}
				client::ForgetReplicatedRows(World, Wire->Forgotten());
				Wire->ClearForgotten();
				client::RecordReplicatedTick(World, Wire->Applied(), Wire->PublicationRevision());
				if (const auto *local = World.Resource<engine::scene::LocalPlayer>()) {
					client::ReconcileLocalPlayerPrediction(World, Wire->Applied(), Wire->Unconfirmed());
					(void)engine::scene::SetLocalMove(World, direction, false);
					engine::game::MoveInput move = engine::game::ReadLocalMove(World, local->Instance);
					move.StepSeconds = Game.Step;
					if (Wire->Submit(++InputTick, engine::game::EncodeMoveInput(move), Game.Now))
						client::PredictLocalPlayerMove(World, move, static_cast<float>(Game.Step));
				}
				World.SetFrame(static_cast<float>(Game.Step), 0.0f);
				Systems.Tick(World, static_cast<float>(Game.Step));
				World.FlushSignals();
				Wire->Advance(Game.Now);
			}
		};

		void RunPrediction(const LabSettings &settings, const NetworkProfile &profile, LabResult &result) {
			Host host(60.0, 1);
			// A wall across the first walk: both ends have to stop at it.
			(void)host.Place({0.0f, 5.0f, -30.0f}, {60.0f, 10.0f, 1.0f});
			PredictingClient client(host, profile, settings.Seed);
			Fingerprint digest;
			Entity root;
			const auto tick = [&](const Vector3 &direction) {
				host.Simulate();
				host.Publish();
				client.Tick(direction);
				if (root != NULL_ENTITY) digest.Add(host.World.Get<Transform>(root)->Frame.Position);
				if (const auto drawn = client.Drawn()) digest.Add(*drawn);
				digest.Add(client.Wire->Applied());
			};
			const auto run = [&](double seconds, const Vector3 &direction) {
				for (int left = static_cast<int>(std::lround(seconds / host.Step)); left > 0; left--)
					tick(direction);
			};
			const auto active = [&] {
				return client.Prediction() != nullptr && client.Prediction()->Active &&
					   client.Drawn().has_value();
			};
			const double joining = host.Now;
			while (!active() && host.Now - joining < 60.0)
				tick({});
			if (!active()) {
				Expect(result, false, "the client never got a character to predict");
				return;
			}
			Note(result, "join_seconds", host.Now - joining);
			root = host.RootOf(host.Players.begin()->second.Instance);
			run(3.0, {});

			const Vector3 forward{0.0f, 0.0f, -1.0f};
			const Vector3 drawnStart = *client.Drawn();
			int ticksToMove = 0;
			while (ticksToMove < 60 && (*client.Drawn() - drawnStart).Magnitude() < 0.05f) {
				tick(forward);
				ticksToMove++;
			}
			Note(result, "ticks_to_move", ticksToMove);
			Expect(result, ticksToMove <= 3, "the character did not move on the key's own tick");

			// Into the wall, along it, then back out.
			run(3.0, forward);
			run(1.5, {1.0f, 0.0f, 0.0f});
			run(1.0, {0.0f, 0.0f, 1.0f});
			const auto walked = client.Prediction()->Totals;
			Note(result, "walk_corrections", static_cast<double>(walked.Corrections));
			Note(result, "walk_furthest", walked.Furthest);
			Note(result, "walk_snaps", static_cast<double>(walked.Snaps));
			for (const auto &link : host.Server->Links())
				Note(
					result,
					"walk_inputs_filled",
					static_cast<double>(host.Server->Authority().StatusOf(link.Client).InputsFilled)
				);
			// The server walks on with the last move it has, so a lost one shows as a
			// correction until a later datagram brings it again. That is never a second of
			// walking, and a link that loses nothing has none worth seeing. A link that loses
			// one in ten or more also loses what is sent again. A sender learns of a loss a
			// round trip later, so a move lost twice cannot arrive sooner than after two and a
			// half, and the client hears of it after three.
			constexpr float WALK_SPEED = 16.0f;
			constexpr float HEAVY_LOSS = 0.1f;
			double longest = 1.0;
			if (profile.Up.LossChance >= HEAVY_LOSS)
				longest = std::max(
					longest,
					3.0 * (profile.Up.LatencySeconds + profile.Up.JitterSeconds +
						   profile.Down.LatencySeconds + profile.Down.JitterSeconds)
				);
			Expect(result, walked.Furthest < WALK_SPEED * longest, "a lost move was corrected too late");
			if (profile.Up.LossChance <= 0.0f && profile.Down.LossChance <= 0.0f)
				Expect(
					result,
					walked.Furthest < 0.5f && walked.Snaps == 0,
					"the walk was corrected on a link that loses nothing"
				);
			const Vector3 authority = host.World.Get<Transform>(root)->Frame.Position;
			Expect(result, authority.Z > -30.0f, "the wall did not stop the character");
			Expect(
				result, (authority - drawnStart).Magnitude() > 10.0f, "the server never saw most of the walk"
			);

			// Something only the server knows about: the body is thrown aside.
			run(2.0, {});
			Transform thrown = *host.World.Get<Transform>(root);
			thrown.Frame = CFrame{Vector3{0.0f, 12.0f, 0.0f}} * thrown.Frame;
			host.World.Set(root, thrown);
			const auto apart = [&] {
				return (*client.Drawn() - host.World.Get<Transform>(root)->Frame.Position).Magnitude();
			};
			const double from = host.Now;
			run(0.5, {});
			// Settled is together and staying so, not passing through.
			double together = 0.0;
			while (together < 0.5 && host.Now - from < 20.0) {
				tick({});
				together = apart() < SAME_PLACE ? together + host.Step : 0.0;
			}
			Note(result, "reconciled_seconds", host.Now - from);
			Note(result, "final_distance", apart());
			Expect(result, apart() < SAME_PLACE, "the client is not where the server put it");
			const auto &totals = client.Prediction()->Totals;
			Note(result, "corrections", static_cast<double>(totals.Corrections));
			Note(result, "snaps", static_cast<double>(totals.Snaps));
			Note(result, "furthest", totals.Furthest);
			Expect(result, totals.Corrections > 0, "the client was never corrected, so nothing was tested");
			Note(result, "round_trip_ms", client.Wire->LinkStats().RoundTripMilliseconds);
			NoteNetwork(result, client.Link);
			result.SimulatedSeconds = host.Now;
			result.Digest = digest.Of();
		}

		// ------------------------------------------------------------------ steering

		// How old something was each time it was used.
		struct Ages {
			std::vector<double> Seen;

			double At(double share) {
				if (Seen.empty()) return 0.0;
				const auto place = Seen.begin() + static_cast<ptrdiff_t>(share * double(Seen.size() - 1));
				std::ranges::nth_element(Seen, place);
				return *place;
			}
		};

		// A client walks from post to post by where its body will be, as the load
		// test's does. A correction says that both ends agree and not how late they do,
		// so this measures the age of what each end goes by: the place the client holds
		// and the move the server walks the body with.
		void RunSteering(const LabSettings &settings, const NetworkProfile &profile, LabResult &result) {
			Host host(30.0, 1);
			Store world{"lab.steered"};
			world.SetAdoptOnly(true);
			auto conditions = engine::net::SettingsFor(profile, engine::net::LinkEnd::Client, settings.Seed);
			conditions.Now = [&host] { return host.Now; };
			engine::net::LossyTransport link(std::move(host.Ends[1]), conditions);
			engine::replication::ConnectorSettings joining;
			joining.Quic.Connection.ScheduleSeed = 2;
			Connector wire(link, host.Ends[0]->Local(), host.Now, joining);
			Entity player;
			wire.OnUserMessage([&](std::span<const std::byte> message) {
				engine::game::JoinNotice notice;
				if (engine::game::DecodeJoinNotice(message, notice)) player = notice.Player;
			});

			// When each move was sent, by its number, and each tick published.
			std::vector<double> sent{0.0}, published{0.0};
			uint64_t playing = 0;
			Ages moves, places;
			bool asked = false;
			size_t reached = 0;
			Fingerprint digest;
			constexpr float REACH = 12.0f;
			const Vector3 posts[] = {{REACH, 0, 0}, {REACH, 0, REACH}, {0, 0, REACH}, {0, 0, 0}};
			double began = 0.0;
			const double joined = 60.0, walking = 120.0;
			while (began == 0.0 ? host.Now < joined : host.Now - began < walking) {
				host.HeardInput = [&](const engine::replication::Input &input) {
					playing = std::max(playing, input.Sequence);
				};
				host.Simulate();
				host.Publish();
				published.push_back(host.Now);
				if (playing != 0 && began != 0.0) moves.Seen.push_back(host.Now - sent[playing]);

				wire.Poll(world, host.Now);
				if (!asked && wire.Admitted()) {
					engine::game::PortalSessionMessage fresh;
					fresh.Kind = engine::game::PortalSessionKind::Fresh;
					fresh.Attempt = 1;
					asked = wire.SendUser(engine::game::EncodePortalSession(fresh), host.Now);
				}
				const Entity root = player == NULL_ENTITY ? NULL_ENTITY : host.RootOf(player);
				const Transform *at =
					root != NULL_ENTITY && world.Alive(root) ? world.Get<Transform>(root) : nullptr;
				if (at != nullptr) {
					if (began == 0.0) began = host.Now;
					places.Seen.push_back(host.Now - published[wire.Applied()]);
					std::vector<Vector3> under;
					for (const engine::replication::Input &input : wire.Unconfirmed())
						if (engine::game::MoveInput made; engine::game::DecodeMoveInput(input.Bytes, made))
							under.push_back(made.Direction);
					Vector3 way = posts[reached % std::size(posts)] -
								  loadtest::WalkedOn(at->Frame.Position, under, host.Step);
					way.Y = 0.0f;
					if (way.Magnitude() < 1.5f) reached++;
					engine::game::MoveInput move;
					move.Direction = way.Unit();
					move.PossessionRevision = engine::scene::PossessionRevisionOf(world, player);
					if (wire.Submit(sent.size(), engine::game::EncodeMoveInput(move), host.Now))
						sent.push_back(host.Now);
					digest.Add(at->Frame.Position);
				}
				wire.Advance(host.Now);
				wire.ClearForgotten();
			}
			Expect(result, began != 0.0, "the client never got a body");
			Note(result, "posts_reached", static_cast<double>(reached));
			Note(result, "move_age_ms", 1000.0 * moves.At(0.5));
			Note(result, "move_age_p95_ms", 1000.0 * moves.At(0.95));
			Note(result, "move_age_worst_ms", 1000.0 * moves.At(1.0));
			Note(result, "place_age_ms", 1000.0 * places.At(0.5));
			Note(result, "place_age_p95_ms", 1000.0 * places.At(0.95));
			Note(result, "place_age_worst_ms", 1000.0 * places.At(1.0));
			for (const auto &peer : host.Server->Links())
				Note(
					result,
					"inputs_filled",
					static_cast<double>(host.Server->Authority().StatusOf(peer.Client).InputsFilled)
				);
			NoteNetwork(result, link);
			// Past one lost in ten a message is lost, and lost again when it is resent.
			constexpr float HEAVY_LOSS = 0.1f;
			if (profile.Up.LossChance < HEAVY_LOSS && profile.Down.LossChance < HEAVY_LOSS) {
				// Sent, received and used take up to a tick each. A lost move that no
				// repeat could bring comes a round trip later.
				const double turns = 3.0 * host.Step;
				const double up = profile.Up.LatencySeconds + profile.Up.JitterSeconds + turns;
				const double down = profile.Down.LatencySeconds + profile.Down.JitterSeconds + turns;
				Expect(result, moves.At(0.5) <= up, "the server walks a body by moves older than the link");
				Expect(result, moves.At(0.95) <= up + up + down, "a lost move came later than a resend");
				Expect(result, places.At(0.95) <= down, "the client holds places older than the link");
				Expect(result, reached >= 140, "the client did not steer to its posts");
			}
			result.SimulatedSeconds = host.Now;
			result.Digest = digest.Of();
		}

		// ---------------------------------------------------------------- congestion

		void RunCongestion(const LabSettings &settings, const NetworkProfile &profile, LabResult &result) {
			constexpr double RATE = 30.0;
			constexpr int PARTS = 400;
			Host host(RATE, 1);
			std::vector<Entity> parts;
			for (int index = 0; index < PARTS; index++)
				parts.push_back(host.Place(
					{static_cast<float>(index % 20) * 4.0f, 10.0f, static_cast<float>(index / 20) * 4.0f},
					{1.0f, 1.0f, 1.0f}
				));
			auto client = Join(host, 1, profile, settings.Seed, 1);
			Fingerprint digest;
			double worstQueue = 0.0;
			float worstRoundTrip = 0.0f;
			uint64_t worstBehind = 0;
			const auto tick = [&](bool moving) {
				host.Simulate();
				if (moving) {
					// Every part, every tick, and none along a line: nothing here
					// compresses into standing still.
					for (int index = 0; index < PARTS; index++) {
						Transform at = *host.World.Get<Transform>(parts[static_cast<size_t>(index)]);
						const double phase = host.Now * (1.0 + index % 7) + index;
						at.Frame.Position.Y = 10.0f + 3.0f * static_cast<float>(std::sin(phase));
						host.World.Set(parts[static_cast<size_t>(index)], at);
					}
				}
				host.Publish();
				client->Tick(host.Now, host.Beat);
				digest.Add(client->Connection()->Applied());
				if (const Transform *first =
						client->World().Alive(parts[0]) ? client->World().Get<Transform>(parts[0]) : nullptr)
					digest.Add(first->Frame.Position);
				worstQueue =
					std::max(worstQueue, static_cast<double>(client->Conditions()->Stats().WaitingBytes));
				worstRoundTrip =
					std::max(worstRoundTrip, client->Connection()->LinkStats().RoundTripMilliseconds);
				if (client->Phase() == loadtest::Stage::Playing)
					worstBehind = std::max(worstBehind, host.Beat - client->Connection()->Applied());
			};
			while (client->Phase() != loadtest::Stage::Playing && !loadtest::Terminal(client->Phase()) &&
				   host.Now < 60.0)
				tick(false);
			if (client->Phase() != loadtest::Stage::Playing) {
				Expect(result, false, "the client never joined");
				return;
			}
			Note(result, "join_seconds", host.Now);

			const uint64_t before = client->Conditions()->Stats().DeliveredBytes;
			const double busy = host.Now;
			while (host.Now - busy < 20.0)
				tick(true);
			Note(
				result,
				"busy_bytes_per_second",
				static_cast<double>(client->Conditions()->Stats().DeliveredBytes - before) / 20.0
			);
			Note(result, "worst_ticks_behind", static_cast<double>(worstBehind));

			const double quiet = host.Now;
			while (Apart(host.World, client->World(), parts) > SAME_PLACE && host.Now - quiet < 30.0)
				tick(false);
			const float left = Apart(host.World, client->World(), parts);
			Note(result, "recovered_seconds", host.Now - quiet);
			Note(result, "worst_queue_bytes", worstQueue);
			Note(result, "worst_round_trip_ms", worstRoundTrip);
			NoteNetwork(result, *client->Conditions());
			Expect(result, client->Connection()->Joined(), "the session did not outlive the congestion");
			Expect(result, left <= SAME_PLACE, "the client did not end equal to the server");
			// A world that still moves is kept fresh, not queued for later.
			Expect(result, host.Now - quiet < 10.0, "the backlog took over ten seconds to clear");
			if (profile.Down.BytesPerSecond > 0.0) {
				// What is on the link besides the queue is the delay's worth.
				const double carried =
					profile.Down.BytesPerSecond * (profile.Down.LatencySeconds + profile.Down.JitterSeconds);
				Expect(
					result,
					worstQueue <= profile.Down.QueueBytes + carried + 2048.0,
					"more waited for the link than its queue holds"
				);
			}
			result.SimulatedSeconds = host.Now;
			result.Digest = digest.Of();
		}

		// ---------------------------------------------------------------- streaming

		void RunStreaming(const LabSettings &settings, const NetworkProfile &profile, LabResult &result) {
			constexpr double RATE = 30.0;
			constexpr float CELL = 64.0f;
			constexpr int CELLS = 40;
			constexpr int EACH = 30;
			// A fast car. Slower than this the far cells arrive long before they
			// are wanted, and nothing is tested.
			constexpr float SPEED = 60.0f;
			Host host(RATE, 1);
			std::vector<Entity> ground;
			std::vector<std::vector<Entity>> props(CELLS);
			std::vector<engine::replication::SpatialGroup> groups;
			std::vector<engine::replication::SpatialRow> rows;
			for (int cell = 0; cell < CELLS; cell++) {
				const float middle = (static_cast<float>(cell) + 0.5f) * CELL;
				ground.push_back(host.Place({middle, 20.0f, 32.0f}, {CELL, 1.0f, CELL}));
				const engine::world::CellCoordinate at{cell, 0, 0};
				groups.push_back({at, {at, at}, false});
				rows.push_back({ground.back().Id, static_cast<uint32_t>(cell)});
				for (int index = 0; index < EACH; index++) {
					const Entity prop = host.Place(
						{middle + static_cast<float>(index % 6) * 5.0f - 14.0f,
						 22.0f,
						 6.0f + static_cast<float>(index / 6) * 10.0f},
						{1.0f, 2.0f, 1.0f}
					);
					props[static_cast<size_t>(cell)].push_back(prop);
					rows.push_back({prop.Id, static_cast<uint32_t>(cell)});
				}
			}
			std::ranges::sort(rows, {}, &engine::replication::SpatialRow::Entity);
			engine::replication::SpatialInterest interest;
			interest.Regroup(engine::world::CellGrid{{CELL, CELL, CELL}}, std::move(groups), std::move(rows));
			host.Server->Authority().SetInterestBatch([&](ClientId client,
														  const Store &,
														  std::span<const Entity> candidates,
														  std::span<uint8_t> accepted) {
				std::ranges::fill(accepted, uint8_t{1});
				interest.Narrow(client, candidates, accepted);
			});

			auto client = Join(host, 1, profile, settings.Seed, 0);
			Fingerprint digest;
			float along = CELL * 0.5f;
			const auto holds = [&](Entity entity) {
				return client->World().Alive(entity) && client->World().Has<Transform>(entity);
			};
			const auto tick = [&] {
				host.Simulate();
				for (const auto &link : host.Server->Links()) {
					engine::world::InterestSource source;
					source.Name = Name("character");
					source.Kind = engine::world::InterestKind::Character;
					source.Needs = engine::world::CellNeed::Replication;
					source.Class = engine::world::CellPriority::Gameplay;
					source.Position = {along, 25.0f, 32.0f};
					source.NearRange = CELL;
					source.EnterRange = 6.0f * CELL;
					source.LeaveRange = 8.0f * CELL;
					interest.Observe(link.Client, {&source, 1}, false);
				}
				interest.Freeze(host.Beat + 1);
				host.Publish();
				client->Tick(host.Now, host.Beat);
				digest.Add(client->Connection()->Applied());
				for (const Entity piece : ground)
					digest.Add(holds(piece) ? 1u : 0u);
			};
			while (!(client->Phase() == loadtest::Stage::Playing && holds(ground[0])) && host.Now < 60.0)
				tick();
			if (!holds(ground[0])) {
				Expect(result, false, "the client never got the ground it stands on");
				return;
			}
			Note(result, "join_seconds", host.Now);

			int missing = 0;
			int least = CELLS;
			const double from = host.Now;
			while (along < CELL * (static_cast<float>(CELLS) - 1.0f)) {
				along += SPEED * static_cast<float>(host.Step);
				tick();
				const int cell = static_cast<int>(along / CELL);
				int ahead = 0;
				while (cell + ahead < CELLS && holds(ground[static_cast<size_t>(cell + ahead)]))
					ahead++;
				if (ahead == 0) missing++;
				// The road runs out at the end, which is not a late cell.
				if (cell + ahead < CELLS) least = std::min(least, ahead);
			}
			Note(result, "travel_seconds", host.Now - from);
			Note(result, "ticks_over_nothing", missing);
			Note(result, "least_cells_ahead", least);
			Expect(result, missing == 0, "the body stood on ground the client did not have");

			for (double waited = 0.0; waited < 10.0; waited += host.Step)
				tick();
			size_t near = 0;
			for (int cell = CELLS - 4; cell < CELLS; cell++)
				for (const Entity prop : props[static_cast<size_t>(cell)])
					near += holds(prop) ? 1 : 0;
			Note(result, "near_props_held", static_cast<double>(near));
			Expect(result, near == size_t{4} * EACH, "something near the player never arrived");
			Note(result, "round_trip_ms", client->Connection()->LinkStats().RoundTripMilliseconds);
			NoteNetwork(result, *client->Conditions());
			result.SimulatedSeconds = host.Now;
			result.Digest = digest.Of();
		}

		// ---------------------------------------------------------------- interruption

		void RunInterruption(const LabSettings &settings, const NetworkProfile &profile, LabResult &result) {
			Host host(30.0, 2);
			std::vector<Entity> parts;
			for (int index = 0; index < 50; index++)
				parts.push_back(
					host.Place({static_cast<float>(index) * 3.0f, 5.0f, 40.0f}, {1.0f, 1.0f, 1.0f})
				);
			auto client = Join(host, 1, profile, settings.Seed, 1);
			Fingerprint digest;
			const auto tick = [&] {
				host.Simulate();
				Transform at = *host.World.Get<Transform>(parts[host.Beat % parts.size()]);
				at.Frame.Position.Y = 5.0f + static_cast<float>(host.Beat % 11);
				host.World.Set(parts[host.Beat % parts.size()], at);
				host.Publish();
				client->Tick(host.Now, host.Beat);
				digest.Add(client->Connection()->Applied());
				digest.Add(host.Players.size());
			};
			const auto run = [&](double seconds) {
				for (const double until = host.Now + seconds; host.Now < until;)
					tick();
			};
			const auto joined = [&](double limit) {
				const double from = host.Now;
				while (!(client->Phase() == loadtest::Stage::Playing && client->Player() != NULL_ENTITY) &&
					   host.Now - from < limit)
					tick();
				return client->Phase() == loadtest::Stage::Playing && client->Player() != NULL_ENTITY;
			};
			// How long until the client holds a tick made after this call.
			const auto caughtUp = [&](double limit) {
				const uint64_t made = host.Beat;
				const double from = host.Now;
				while (client->Connection()->Applied() <= made && host.Now - from < limit)
					tick();
				return host.Now - from;
			};
			if (!joined(60.0)) {
				Expect(result, false, "the client never joined");
				return;
			}
			Note(result, "join_seconds", host.Now);
			run(3.0);

			// Shorter than the idle timeout: the same session goes on.
			const Entity player = client->Player();
			client->Conditions()->Interrupt(6.0);
			run(6.0);
			const double resumed = caughtUp(20.0);
			Note(result, "resumed_seconds", resumed);
			Expect(result, resumed < 10.0, "the session did not go on after a short interruption");
			Expect(
				result,
				host.Players.size() == 1 && host.Players.begin()->second.Instance == player,
				"a short interruption cost the client its player"
			);

			// Longer than it: the server lets go of the player, and a client
			// that dials again gets a new one and the whole world.
			client->Conditions()->Interrupt(45.0);
			run(45.0);
			Expect(result, host.Players.empty(), "the server kept a player whose client had gone");
			client = Join(host, 2, profile, settings.Seed + 1, 1);
			const double dialled = host.Now;
			if (!joined(60.0)) {
				Expect(result, false, "the client could not join again");
				return;
			}
			Note(result, "rejoined_seconds", host.Now - dialled);
			run(2.0);
			// With nothing moving any more, the two have to meet.
			float left = std::numeric_limits<float>::infinity();
			for (int more = 0; more < 300 && left > SAME_PLACE; more++) {
				host.Simulate();
				host.Publish();
				client->Tick(host.Now, host.Beat);
				left = Apart(host.World, client->World(), parts);
			}
			Expect(result, left <= SAME_PLACE, "the world after joining again is not the server's");
			Expect(result, host.Players.size() == 1, "the server holds more than one player for one client");
			NoteNetwork(result, *client->Conditions());
			result.SimulatedSeconds = host.Now;
			result.Digest = digest.Of();
		}

		// ---------------------------------------------------------------- crowd

		// Three seconds of the crowd's 30 ticks a second. The presets reach 350 ms one
		// way and three seconds of silence.
		constexpr uint64_t CURRENT_TICKS = 90;

		void RunCrowd(const LabSettings &settings, const NetworkProfile &profile, LabResult &result) {
			const size_t count = std::max(1u, settings.Clients);
			Host host(30.0, count);
			// A name of `mixed` gives each client the next preset, which is what a
			// public server has. Any other profile is everybody's.
			std::vector<NetworkProfile> networks;
			if (profile.Name == "mixed")
				for (const NetworkProfile &preset : engine::net::PresetProfiles())
					networks.push_back(preset);
			else
				networks.push_back(profile);

			std::vector<std::unique_ptr<loadtest::Session>> clients;
			const auto tick = [&] {
				host.Simulate();
				host.Publish();
				// Ten a tick: a crowd at the door, not one handshake flood.
				for (int opened = 0; opened < 10 && clients.size() < count; opened++) {
					const size_t end = clients.size() + 1;
					clients.push_back(Join(
						host,
						end,
						networks[(end - 1) % networks.size()],
						settings.Seed + static_cast<uint32_t>(end) * 7919u,
						2
					));
				}
				for (auto &client : clients)
					client->Tick(host.Now, host.Beat);
			};
			const auto playing = [&] {
				size_t ready = 0;
				for (const auto &client : clients)
					ready += client->Phase() == loadtest::Stage::Playing && client->Player() != NULL_ENTITY;
				return ready;
			};
			while (playing() < count && host.Now < 90.0)
				tick();
			Note(result, "clients", static_cast<double>(count));
			Note(result, "all_playing_seconds", host.Now);
			Expect(
				result,
				playing() == count,
				std::to_string(count - playing()) + " of " + std::to_string(count) + " clients never played"
			);
			const double full = host.Now;
			while (host.Now < full + 10.0)
				tick();

			// How far the worst client is behind the server, and on which network.
			std::string worst;
			const auto behind = [&] {
				uint64_t most = 0;
				for (size_t index = 0; index < clients.size(); index++) {
					const uint64_t applied = clients[index]->Connection()->Applied();
					const uint64_t ticks = host.Beat - std::min(applied, host.Beat);
					if (ticks > most || worst.empty()) worst = networks[index % networks.size()].Name;
					most = std::max(most, ticks);
				}
				return most;
			};
			const uint64_t worstBehind = behind();
			Note(result, "worst_ticks_behind", static_cast<double>(worstBehind));
			// The last to join a full world on the worst link is still reading what it
			// was first sent. It has to catch up while everybody keeps moving.
			while (behind() >= CURRENT_TICKS && host.Now < full + 60.0)
				tick();
			Note(result, "all_current_seconds", host.Now - full);
			Expect(
				result,
				behind() < CURRENT_TICKS,
				"a client on " + worst + " was still over three seconds behind after a minute"
			);

			// How many clients miss somebody. A client is current in time before it has
			// every row: what a full link could not take is offered again later.
			std::string missing;
			const auto incomplete = [&] {
				size_t clientsMissing = 0;
				for (size_t index = 0; index < clients.size(); index++) {
					const engine::ecs::Store &seen = clients[index]->World();
					const bool everyone = std::ranges::all_of(host.Players, [&](const auto &entry) {
						const Entity root = host.RootOf(entry.second.Instance);
						return seen.Alive(root) && seen.Has<Transform>(root);
					});
					if (everyone) continue;
					clientsMissing++;
					missing = networks[index % networks.size()].Name;
				}
				return clientsMissing;
			};
			while (incomplete() > 0 && host.Now < full + 60.0)
				for (int more = 0; more < 30; more++)
					tick();
			Note(result, "all_seen_seconds", host.Now - full);
			const size_t unseeing = incomplete();

			Fingerprint digest;
			size_t still = 0;
			for (const auto &client : clients) {
				digest.Add(client->Connection()->Applied());
				for (const auto &[slot, player] : host.Players) {
					const Entity root = host.RootOf(player.Instance);
					if (client->World().Alive(root) && client->World().Has<Transform>(root))
						digest.Add(client->World().Get<Transform>(root)->Frame.Position);
				}
				still += client->Report().CharacterMovement > 1.0 ? 0 : 1;
			}
			Expect(
				result, host.Players.size() == count, "the server does not hold one player for each client"
			);
			Expect(
				result,
				unseeing == 0,
				std::to_string(unseeing) + " clients do not see everybody who is there, the last on " +
					missing
			);
			Expect(result, still == 0, std::to_string(still) + " clients never saw their character walk");
			result.SimulatedSeconds = host.Now;
			result.Digest = digest.Of();
		}

		// ---------------------------------------------------------------- events

		// The middle of these, and zero of none.
		double Median(std::vector<double> values) {
			if (values.empty()) return 0.0;
			const auto middle = values.begin() + static_cast<ptrdiff_t>(values.size() / 2);
			std::ranges::nth_element(values, middle);
			return *middle;
		}

		// A busy room whose server tells its client about every part it makes. Each
		// event is sent twice, to be heard at once and to be heard after the world, so
		// the difference between the two is what the rule costs.
		void RunEvents(const LabSettings &settings, const NetworkProfile &profile, LabResult &result) {
			constexpr int PARTS = 200;
			Host host(60.0, 1);
			std::vector<Entity> parts;
			for (int index = 0; index < PARTS; index++)
				parts.push_back(host.Place(
					{static_cast<float>(index % 20) * 4.0f, 10.0f, static_cast<float>(index / 20) * 4.0f},
					{1.0f, 1.0f, 1.0f}
				));

			Store world{"lab.events"};
			world.SetAdoptOnly(true);
			world.SetResource(engine::world::Replica{});
			auto conditions = engine::net::SettingsFor(profile, engine::net::LinkEnd::Client, settings.Seed);
			conditions.Now = [&host] { return host.Now; };
			engine::net::LossyTransport link(std::move(host.Ends[1]), conditions);
			engine::replication::ConnectorSettings joining;
			joining.Quic.Connection.ScheduleSeed = 2;
			Connector client(link, host.Ends[0]->Local(), host.Now, joining);

			struct Event {
				Entity Part;
				double AtOnce = -1.0;
				double AfterWorld = -1.0;
				// When its own part was there.
				double PartThere = -1.0;
			};
			std::vector<Event> events;
			size_t earlyAtOnce = 0;
			size_t earlyAfterWorld = 0;
			size_t disordered = 0;
			size_t next = 0;
			const auto there = [&](Entity part) {
				return world.Alive(part) && world.ParentOf(part) != NULL_ENTITY &&
					   !engine::world::IsArriving(world, part);
			};
			client.OnUserMessage([&](std::span<const std::byte> bytes) {
				engine::core::ByteReader reader(bytes);
				const size_t number = reader.ReadUInt32();
				const bool after = reader.ReadBool();
				if (reader.Failed() || number >= events.size()) return;
				Event &event = events[number];
				// One that is gone from the server too was heard late, not early.
				const bool early = !there(event.Part) && host.World.Alive(event.Part);
				(after ? event.AfterWorld : event.AtOnce) = host.Now;
				(after ? earlyAfterWorld : earlyAtOnce) += early ? 1 : 0;
				if (after) disordered += number == next++ ? 0 : 1;
			});

			size_t sent = 0;
			Fingerprint digest;
			const auto write = [](size_t number, bool after) {
				engine::core::ByteWriter writer;
				writer.WriteUInt32(static_cast<uint32_t>(number));
				writer.WriteBool(after);
				return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
			};
			std::vector<Entity> made;
			const auto tick = [&](bool busy) {
				host.Simulate();
				if (busy) {
					for (int index = 0; index < PARTS; index++) {
						Transform at = *host.World.Get<Transform>(parts[static_cast<size_t>(index)]);
						at.Frame.Position.Y =
							10.0f + 3.0f * static_cast<float>(std::sin(host.Now * (1.0 + index % 7) + index));
						host.World.Set(parts[static_cast<size_t>(index)], at);
					}
					if (host.Beat % 6 == 0) {
						made.push_back(host.Place({0.0f, 20.0f, 0.0f}, {1.0f, 1.0f, 1.0f}));
						events.push_back({made.back()});
						if (made.size() > 100) {
							host.World.DestroyInstance(made.front());
							made.erase(made.begin());
						}
					}
				}
				host.Publish();
				for (const auto &peer : host.Server->Links()) {
					// What has no room is sent with a later tick, as a host does.
					while (sent < events.size() &&
						   host.Server->SendAfterWorld(peer.Client, write(sent, true), host.Now)) {
						(void)host.Server->SendTo(peer.Client, write(sent, false), host.Now);
						sent++;
					}
				}
				client.Poll(world, host.Now);
				client.Advance(host.Now);
				for (Event &event : events)
					if (event.PartThere < 0.0 && there(event.Part)) event.PartThere = host.Now;
				digest.Add(client.Applied());
				digest.Add(next);
			};
			while (!client.Joined() && host.Now < 60.0)
				tick(false);
			if (!client.Joined()) {
				Expect(result, false, "the client never joined");
				return;
			}
			Note(result, "join_seconds", host.Now);
			for (const double until = host.Now + 60.0; host.Now < until;)
				tick(true);
			for (const double until = host.Now + 30.0; host.Now < until && next < events.size();)
				tick(false);

			std::vector<double> waits;
			// How much of that is its own part coming late, which no rule can avoid.
			std::vector<double> partsLate;
			for (const Event &event : events) {
				if (event.AtOnce < 0.0 || event.AfterWorld < 0.0) continue;
				waits.push_back(std::max(event.AfterWorld - event.AtOnce, 0.0) * 1000.0);
				if (event.PartThere >= 0.0)
					partsLate.push_back(std::max(event.PartThere - event.AtOnce, 0.0) * 1000.0);
			}
			Note(result, "events", static_cast<double>(events.size()));
			Note(result, "wait_median_ms", Median(waits));
			Note(result, "wait_worst_ms", waits.empty() ? 0.0 : *std::ranges::max_element(waits));
			Note(
				result,
				"waited_percent",
				100.0 *
					static_cast<double>(
						std::ranges::count_if(waits, [](double wait) { return wait > 0.0; })
					) /
					static_cast<double>(std::max<size_t>(waits.size(), 1))
			);
			Note(result, "part_late_median_ms", Median(partsLate));
			Note(
				result, "part_late_worst_ms", partsLate.empty() ? 0.0 : *std::ranges::max_element(partsLate)
			);
			Note(result, "early_without_the_rule", static_cast<double>(earlyAtOnce));
			Note(result, "round_trip_ms", client.LinkStats().RoundTripMilliseconds);
			NoteNetwork(result, link);
			Expect(result, client.Live(), "the session did not last");
			Expect(result, next == events.size(), "an event was never heard");
			Expect(result, disordered == 0, "events were heard out of order");
			Expect(result, earlyAfterWorld == 0, "an event was heard before the part it names was there");
			result.SimulatedSeconds = host.Now;
			result.Digest = digest.Of();
		}

		constexpr std::string_view EVERY_PRESET[] = {
			"broadband", "wifi", "mobile", "poor", "congested", "satellite", "extreme", "dropouts"
		};
		constexpr std::string_view EVERY_LINK[] = {
			"broadband", "wifi", "mobile", "poor", "satellite", "extreme"
		};
		constexpr std::string_view NARROW[] = {"mobile", "poor", "congested"};
		constexpr std::string_view TRAVEL[] = {"broadband", "mobile", "poor", "satellite", "dropouts"};
		constexpr std::string_view STEADY[] = {"broadband", "poor"};
		constexpr std::string_view MIXED[] = {"mixed"};

		constexpr LabScenario SCENARIOS[] = {
			{"prediction",
			 "a character moves on its own key press and ends where the server put it",
			 EVERY_LINK,
			 RunPrediction},
			{"steering",
			 "the move a body is walked by and the place its client holds are no older than the link makes "
			 "them",
			 EVERY_LINK,
			 RunSteering},
			{"congestion",
			 "a world too big for the link stays current and ends equal, inside the link's queue",
			 NARROW,
			 RunCongestion},
			{"streaming", "the ground is there before the body is", TRAVEL, RunStreaming},
			{"interruption",
			 "a short silence costs nothing, a long one costs the player and not the world",
			 STEADY,
			 RunInterruption},
			{"events", "an event is heard after the world it was sent after", EVERY_PRESET, RunEvents},
			{"crowd", "every one of hundreds of clients joins and sees the others", MIXED, RunCrowd},
		};

		NetworkProfile ProfileNamed(std::string_view name) {
			std::string error;
			if (const auto known = engine::net::ParseProfileSpec(name, {}, error)) return *known;
			// `mixed` is the crowd's own word and has no numbers.
			NetworkProfile profile;
			profile.Name = name;
			return profile;
		}
	}

	std::span<const LabScenario> LabScenarios() {
		return SCENARIOS;
	}

	std::vector<LabResult>
	RunLab(const LabSettings &settings, const std::function<void(const LabResult &)> &each) {
		loadtest::RegisterReplicaTypes();
		std::vector<LabResult> results;
		for (const LabScenario &scenario : SCENARIOS) {
			if (!settings.Scenarios.empty() &&
				std::ranges::find(settings.Scenarios, scenario.Name) == settings.Scenarios.end())
				continue;
			std::vector<NetworkProfile> profiles = settings.Profiles;
			if (profiles.empty())
				for (const std::string_view name : scenario.Profiles)
					profiles.push_back(ProfileNamed(name));
			for (const NetworkProfile &profile : profiles) {
				const auto run = [&] {
					const Workers workers;
					LabResult result;
					result.Scenario = scenario.Name;
					result.Profile = profile.Name;
					scenario.Run(settings, profile, result);
					return result;
				};
				LabResult result = run();
				if (settings.Repeat && run().Digest != result.Digest)
					result.Failures.push_back("a second run with the same seed came out different");
				results.push_back(std::move(result));
				if (each) each(results.back());
			}
		}
		return results;
	}

	std::string LabReport(const LabSettings &settings, std::span<const LabResult> results) {
		using nlohmann::ordered_json;
		ordered_json rows = ordered_json::array();
		size_t failed = 0;
		for (const LabResult &result : results) {
			ordered_json numbers = ordered_json::object();
			for (const LabNumber &number : result.Numbers)
				numbers[number.Name] = number.Value;
			char digest[17];
			std::snprintf(digest, sizeof(digest), "%016llx", static_cast<unsigned long long>(result.Digest));
			rows.push_back(
				ordered_json{
					{"scenario", result.Scenario},
					{"network", result.Profile},
					{"passed", result.Passed()},
					{"failures", result.Failures},
					{"simulated_seconds", result.SimulatedSeconds},
					{"digest", digest},
					{"numbers", std::move(numbers)},
				}
			);
			failed += result.Passed() ? 0 : 1;
		}
		return ordered_json{
				   {"seed", settings.Seed},
				   {"runs", results.size()},
				   {"failed", failed},
				   {"repeated", settings.Repeat},
				   {"results", std::move(rows)},
			   }
				   .dump(2) +
			   "\n";
	}
}

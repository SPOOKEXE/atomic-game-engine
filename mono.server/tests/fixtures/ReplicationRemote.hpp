#pragma once

// The `Remote` harness for the server replication suites: one real server child
// process, one UDP client and its replica store. See Replication.cpp for why.
//
#include <engine/assets/Signature.hpp>
#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/game/Content.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/game/TextChat.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/net/Transport.hpp>
#include <engine/net/Wire.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Observation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <variant>
#include <vector>

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::net::Endpoint;
using engine::net::MakeUdpTransport;
using engine::net::Transport;
using engine::parallel::Process;
using engine::replication::Connector;
using engine::scene::Bounds;
using engine::scene::Character;
using engine::scene::Humanoid;
using engine::scene::Transform;
using engine::scene::Visual;

namespace server_replication_test {
	// The components the server sends - `scene`'s, and the same call the server
	// itself makes.
	//
	// **This file used to declare its own `Position` and `Velocity` under the
	// server's wire names**, because a component crosses by name and there was
	// no shared set to name. That was a third copy beside the server's and the
	// client's, and it was worse than untidy: this binary already contained
	// `server::Position`, so registering a second type under the same string
	// aborted whenever both suites ran in one process. `testrunner` runs suites
	// separately and never saw it; `ctest` runs the binary whole and failed
	// every time. Registering the shared set is what removes the second
	// declaration rather than renaming around the collision.
	inline void RegisterTypes() {
		engine::scene::RegisterSceneClasses();

		// **And the two sets that started crossing at v0.15**, because this
		// replica is a client and a client is what receives them. A snapshot
		// naming a component the receiving build never registered is refused
		// whole rather than half-merged - the join simply never completes and
		// the log says which name - so a harness registering less than
		// `client::BuildReplicatedWorld` does is a harness testing a client that
		// does not exist. `gui.Element` on a `ScreenGui` and `script.Program` on
		// a `LocalScript` are what made that reachable.
		(void)engine::gui::RegisterGuiClasses();
		(void)engine::script::ScriptClass();
		// A client registers the world's own, `world.ServerClock` among them, when
		// it creates its universe.
		engine::world::RegisterMailboxTypes();
	}

	inline std::string RedParts(Store &world) {
		std::string names;
		world.EachEntity([&](Entity entity) {
			const auto *visual = world.Get<Visual>(entity);
			if (visual == nullptr || visual->Tint.R < 0.99f || visual->Tint.G >= 0.3f ||
				visual->Tint.B >= 0.2f) {
				return;
			}
			const Name name = world.InstanceNameOf(entity);
			if (!name.IsValid()) return;
			if (!names.empty()) names += ", ";
			names += name.Text();
		});
		return names;
	}

	inline std::filesystem::path ServerProgram() {
		return engine::core::Paths::Base().parent_path() / "server" / engine::core::Paths::Program("server");
	}

	inline bool ServerAvailable() {
		return std::filesystem::exists(ServerProgram());
	}

	inline engine::assets::SigningKey Identity(uint8_t fill) {
		std::array<std::byte, engine::assets::SigningKey::SEED_BYTES> seed{};
		seed.fill(static_cast<std::byte>(fill));
		std::optional<engine::assets::SigningKey> key = engine::assets::SigningKey::FromSeed(seed);
		REQUIRE(key.has_value());
		return std::move(*key);
	}

	// A port nothing is using, found by binding one and letting it go.
	//
	// There is a window between the release and the server's bind, and it is
	// accepted rather than closed: the alternative is the server reporting its
	// ephemeral port back over a pipe, which is a protocol invented for a test.
	// The caller retries, which turns a lost race into a slower test rather than
	// a failing one.
	inline uint16_t FreePort() {
		std::unique_ptr<Transport> probe = MakeUdpTransport(0);
		return probe == nullptr ? 0 : probe->Local().Port;
	}

	// A server process listening on a port, and a socket pointed at it.
	struct Remote {
		Process Child;
		std::unique_ptr<Transport> Socket;
		std::unique_ptr<Connector> Link;
		engine::replication::ReplicationObservations Observations;
		Store World{"replica"};
		double Now = engine::core::Clock::Seconds();

		// The port the child bound, so a second client can be pointed at the
		// same server rather than starting one of its own.
		uint16_t Port = 0;

		// The `Player` the server said is this client's, or null until it does.
		//
		// **Recorded here because it is the one fact a replica cannot derive.**
		// Every other row in `World` arrived as replicated state; this arrives
		// as a per-client message, which is the whole point of `game/Play.hpp`.
		Entity Mine;
		std::optional<engine::game::PlayerMotion> NativeMotion;
		// Chat messages the server addressed to this client, in arrival order.
		std::vector<engine::script::TextChatMessage> Chat;
		// Tickets of the content requests the server said no to.
		std::vector<uint64_t> ContentRefused;
		bool AutomaticFreshAdmission = true;
		bool FreshAdmissionSent = false;

		// How long a link may take from the first attempt to the whole world, on a
		// machine every core of which is busy. Below the child server's life.
		static constexpr double JOIN_SECONDS = 24.0;

		// How every link is opened, and what a case adds to each: both are set
		// before `Start` or `Connect`, since a link may be opened more than once.
		engine::replication::ConnectorSettings Connecting;
		std::function<void(Connector &)> Prepare;

		// How many links were opened, and when the first and the last were.
		unsigned Opened = 0;
		double FirstOpenedAt = 0.0;
		double OpenedAt = 0.0;
		// Whether the server ended this link's first attempt itself.
		bool Answered = false;

		// Waits until the child holds its port, so nothing dials a server that is
		// still building its world. A connector gives QUIC three seconds and is
		// then refused the datagram wire for good, so a dial sent early on a
		// busy machine loses the join.
		//
		// @param port The port the child was told to listen on.
		// @return False when the child exited or never listened.
		bool WaitForListener(uint16_t port) {
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
			while (Child.Poll().Alive() && std::chrono::steady_clock::now() < deadline) {
				// A port that can no longer be bound here is one the child has.
				if (MakeUdpTransport(port) == nullptr) return Child.Poll().Alive();
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
			}
			return false;
		}

		// @param entities How many Parts the default scene builds.
		// @param game     A scene to host instead, or empty for the default Luau scene.
		// @param extra    Further arguments for the child, for a case that is
		//                 about a setting rather than about a world.
		bool Start(
			uint32_t entities,
			const std::string &game = {},
			const std::vector<std::string> &extra = {},
			const engine::assets::SigningKey *identity = nullptr
		) {
			RegisterTypes();

			for (int attempt = 0; attempt < 4 && !Child.Started(); attempt++) {
				const uint16_t port = FreePort();
				if (port == 0) {
					return false;
				}

				std::vector<std::string> arguments{
					"--listen",
					std::to_string(port),
					"--entities",
					std::to_string(entities),
					"--tick-rate",
					"60",
					"--seconds",
					"60",
				};
				if (!game.empty()) {
					arguments.emplace_back("--game");
					arguments.push_back(game);
				}

				arguments.insert(arguments.end(), extra.begin(), extra.end());

				if (!Child.Start(ServerProgram(), arguments)) {
					continue;
				}

				// The child may still exit - the port went to somebody else
				// between the probe and the bind - so another port is tried.
				if (!WaitForListener(port)) {
					Child = Process{};
					continue;
				}

				Connecting.ClientIdentity = identity;
				return Connect(port);
			}

			return false;
		}

		// A second client on somebody else's server. No child process: this one
		// is a socket and a connector, which is what a second player is.
		bool Connect(uint16_t port) {
			RegisterTypes();
			Port = port;
			return OpenLink();
		}

		// Opens a link to `Port` on a socket of its own, in place of any before it.
		bool OpenLink() {
			Link.reset();
			Socket = MakeUdpTransport(0);
			if (Socket == nullptr) {
				return false;
			}
			Now = OpenedAt = engine::core::Clock::Seconds();
			if (Opened++ == 0) FirstOpenedAt = Now;
			Answered = false;
			Link = std::make_unique<Connector>(*Socket, Endpoint::LoopbackIPv4(Port), Now, Connecting);
			Link->SetObservations(Name("replica"), Name("server"), {}, &Observations);
			ListenForJoinNotice();
			if (Prepare) Prepare(*Link);
			return true;
		}

		// Whether this link's first attempt just ended without an answer.
		//
		// **A busy machine's server listens a second or more after its process
		// starts, and what was sent before that is lost.** Only silence lasts the
		// whole attempt: a server that says no ends it early, and is not asked
		// again. Neither is one that admitted this client.
		bool FellSilent() const {
			return Link->Attempts() > 1 && !Link->Admitted() && !Answered;
		}

		// What `client::Client` does with the same message, in three lines.
		//
		// **The resource is written here and not by the caller**, because
		// `Client::SubmitMove` refuses to send anything until the replica knows
		// which player is its own - so a harness that recorded `Mine` and left
		// the store ignorant of it could not exercise the keyboard path at all.
		void ListenForJoinNotice() {
			Link->OnUserMessage([this](std::span<const std::byte> message) {
				engine::game::PlayerMotion motion;
				if (engine::game::DecodePlayerMotion(message, motion)) {
					NativeMotion = motion;
					return;
				}
				engine::script::TextChatMessage chat;
				if (engine::game::DecodeTextChatMessage(message, chat)) {
					Chat.push_back(std::move(chat));
					return;
				}
				engine::game::PortalSessionMessage admission;
				if (engine::game::DecodePortalSession(message, admission) &&
					admission.Kind == engine::game::PortalSessionKind::Ready && admission.Attempt == 1) {
					Mine = admission.Player;
					World.SetResource(engine::scene::LocalPlayer{Mine});
					return;
				}
				engine::game::JoinNotice notice;
				if (engine::game::DecodeJoinNotice(message, notice)) {
					Mine = notice.Player;
					World.SetResource(engine::scene::LocalPlayer{notice.Player});
					return;
				}
				if (engine::game::ContentRefusal refusal;
					engine::game::DecodeContentRefusal(message, refusal)) {
					ContentRefused.push_back(refusal.Ticket);
					return;
				}
				(void)engine::script::AcceptRemoteEvent(World, message);
			});
		}

		// Sends a move, exactly as `Client::SubmitMove` does.
		void Walk(const engine::core::Vector3 &direction, bool jump = false) {
			engine::game::MoveInput move;
			move.Direction = direction;
			move.Jump = jump;
			move.PossessionRevision = engine::scene::PossessionRevisionOf(World, Mine);
			Link->Submit(Link->Applied(), engine::game::EncodeMoveInput(move), Now);
		}

		// Holds a set of keys down on this client, as the default `ControlModule`
		// reads them: WASD into `Player:Move(direction, true)` and Space into
		// `Humanoid.Jump`. Everything not named is released.
		void Press(std::initializer_list<engine::scene::KeyCode> keys) {
			using engine::scene::KeyCode;
			engine::core::Vector3 move;
			bool jump = false;
			for (const KeyCode key : keys) {
				if (key == KeyCode::W) move = move + engine::core::Vector3{0.0f, 0.0f, -1.0f};
				if (key == KeyCode::S) move = move + engine::core::Vector3{0.0f, 0.0f, 1.0f};
				if (key == KeyCode::A) move = move + engine::core::Vector3{-1.0f, 0.0f, 0.0f};
				if (key == KeyCode::D) move = move + engine::core::Vector3{1.0f, 0.0f, 0.0f};
				jump = jump || key == KeyCode::Space;
			}
			REQUIRE(engine::scene::SetLocalMove(World, move, true));
			REQUIRE(engine::scene::SetLocalJump(World, jump));
		}

		// Where the camera is pointing, which is what W is measured against: the
		// active camera turned `yawRadians` about +Y from looking down -Z.
		void LookAlong(float yawRadians) {
			const auto *active = World.Resource<engine::scene::ActiveCamera>();
			engine::ecs::Entity camera = active == nullptr ? engine::ecs::NULL_ENTITY : active->Entity;
			if (camera == engine::ecs::NULL_ENTITY || !World.Alive(camera)) {
				camera = World.CreatePredictedInstance(engine::scene::CameraClass(), "Camera");
				World.SetResource(engine::scene::ActiveCamera{camera});
			}
			World.Set(camera, Transform{engine::core::CFrame::Angles(0.0f, yawRadians, 0.0f)});
		}

		// **`Client::SubmitMove`'s body, and deliberately not a paraphrase of
		// it.** `Walk` above takes a direction already decided; this sends what
		// the control script asked for: the same guard, the same
		// `game::ReadLocalMove`, the same codec, the same channel.
		void SubmitMove() {
			if (Mine == engine::ecs::NULL_ENTITY ||
				engine::scene::CharacterOf(World, Mine) == engine::ecs::NULL_ENTITY) {
				return;
			}

			const engine::game::MoveInput move = engine::game::ReadLocalMove(World, Mine);
			if (Link->Submit(Link->Applied(), engine::game::EncodeMoveInput(move), Now)) {
				// Once it is on the wire, and not before - the same rule
				// `Client::SubmitMove` follows, for the same reason: a tap
				// forgotten after a failed send is a jump the server never
				// heard about.
				engine::scene::ConsumeLocalJump(World);
			}
		}

		// Where this client believes its own character's body is.
		engine::core::Vector3 MyPosition() {
			const Character *rig = World.Get<Character>(engine::scene::CharacterOf(World, Mine));
			if (rig == nullptr) {
				return {};
			}
			const Transform *placement = World.Get<Transform>(rig->Root);
			return placement == nullptr ? engine::core::Vector3{} : placement->Frame.Position;
		}

		// Holds `keys` for `ticks` client frames and reports where the body ended
		// up. The keyboard is re-pressed every frame because that is what a held
		// key *is* to `Client::WriteInput` - it rewrites the whole state each
		// frame from the window.
		engine::core::Vector3
		Hold(std::initializer_list<engine::scene::KeyCode> keys, int ticks, Remote *other = nullptr) {
			for (int tick = 0; tick < ticks; tick++) {
				Press(keys);
				SubmitMove();
				Tick();
				if (other != nullptr) {
					other->Tick();
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(4));
			}
			return MyPosition();
		}

		// One client tick: say something so the server knows where to send, then
		// take whatever came back.
		void Tick() {
			// Network deadlines follow the real server process. A fixed step per
			// millisecond poll expires handshakes before a busy server can answer.
			Now = engine::core::Clock::Seconds();

			// Poll performs transport admission. The application then explicitly
			// asks for a fresh player, as the real client does; a portal resume
			// uses the same point without creating another character.
			Link->Poll(World, Now);
			Answered = Answered || (Link->Attempts() > 1 && Now - OpenedAt < Connecting.AttemptSeconds);
			if (FellSilent() && Now - FirstOpenedAt < JOIN_SECONDS) {
				REQUIRE(OpenLink());
				return;
			}
			if (AutomaticFreshAdmission && !FreshAdmissionSent && Link->Admitted()) {
				engine::game::PortalSessionMessage fresh{};
				fresh.Kind = engine::game::PortalSessionKind::Fresh;
				fresh.Attempt = 1;
				FreshAdmissionSent = Link->SendUser(engine::game::EncodePortalSession(fresh), Now);
			}
			Link->Advance(Now);
		}

		// Ticks until `ready`, giving up after what `ticks` is worth in real
		// time on a machine that is not busy.
		//
		// **The bound is a deadline and not a count of iterations, and that is
		// not a detail.** The far side is a process competing for the same
		// cores, so N iterations buys a different amount of *its* progress on a
		// loaded machine than on an idle one - the join `D00122`'s case waits
		// for finished inside 1200 iterations on a quiet box and needed about
		// 1400 under a saturating build, so the case passed or failed on what
		// else happened to be running. A count cannot express "long enough for
		// the server to have got there"; a clock can.
		//
		// The multiplier is the room a busy machine needs, and it costs nothing
		// on a quiet one because the loop stops the moment `ready` is true.
		//
		// @param ready What is being waited for.
		// @param ticks The wait's length in ticks, as an idle machine would run
		//        them.
		// @return Whether `ready` came true in that time.
		bool Wait(const std::function<bool()> &ready, int ticks) {
			constexpr int STEP_MILLISECONDS = 1;
			constexpr int SLACK = 4;

			const auto deadline = std::chrono::steady_clock::now() +
								  std::chrono::milliseconds(ticks * STEP_MILLISECONDS * SLACK);

			// Asked once a round and believed the first time it is true: a
			// predicate may act on the world each time it is asked, and one that
			// has come true may be false again a moment later.
			while (!ready()) {
				if (std::chrono::steady_clock::now() >= deadline) return false;
				Tick();

				// Real time, because the far side is a real process running at
				// its own rate rather than a function this loop calls.
				std::this_thread::sleep_for(std::chrono::milliseconds(STEP_MILLISECONDS));
			}

			return true;
		}

		// Ticks until `ready`, a refusal, the end of the server's process, or `seconds`.
		bool Reach(const std::function<bool()> &ready, double seconds) {
			const double deadline = engine::core::Clock::Seconds() + seconds;
			while (!ready() && !Link->Rejected() && engine::core::Clock::Seconds() < deadline) {
				if (Child.Started() && !Child.Poll().Alive()) {
					UNSCOPED_INFO("the server's process ended");
					break;
				}
				Tick();
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			if (!ready()) {
				UNSCOPED_INFO(
					"port " << Port << (Link->Rejected() ? ": refused over " : ": no world yet over ")
							<< engine::net::Describe(Link->Wire()) << ", link " << Opened << ", "
							<< engine::core::Clock::Seconds() - FirstOpenedAt << " s after the first"
				);
			}
			return ready();
		}

		// Ticks until the server let this client in, which is before any world.
		bool Admit() {
			return Reach([this] { return Link->Admitted(); }, JOIN_SECONDS);
		}

		// Ticks until the whole world is here. A refusal ends it at once.
		bool Join(double seconds = JOIN_SECONDS) {
			return Reach([this] { return Link->Joined(); }, seconds);
		}

		size_t Entities() {
			size_t count = 0;
			World.EachEntity([&count](Entity) { count++; });
			return count;
		}

		~Remote() {
			Link.reset();
			if (Socket != nullptr) {
				Socket->Close();
			}
			if (Child.Started()) {
				Child.Kill();
			}
		}
	};
}

using namespace server_replication_test;

namespace server_replication_test {
	// Client ticks until whatever the server just did has reached this replica.
	// Real sleeps, because the far side is a real process running at its own
	// rate rather than a function this loop calls.
	inline void Settle(Remote &remote) {
		for (int tick = 0; tick < 200; tick++) {
			remote.Tick();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
}

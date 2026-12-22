#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/replication/SnapshotBuffer.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/world/WallClock.hpp>

#include <cmath>
#include <loadtest/Session.hpp>
#include <numbers>
#include <utility>

namespace loadtest {

	namespace {
		// SplitMix64's finalizer. Fixed-width integer operations make this stable
		// across platforms without a process-wide generator or clock input.
		uint64_t Mix(uint64_t value) {
			value += 0x9E37'79B9'7F4A'7C15ull;
			value = (value ^ (value >> 30u)) * 0xBF58'476D'1CE4'E5B9ull;
			value = (value ^ (value >> 27u)) * 0x94D0'49BB'1331'11EBull;
			return value ^ (value >> 31u);
		}
	}

	float RandomHeadingRadians(uint64_t seed, uint32_t sessionOrdinal, uint64_t interval) {
		uint64_t value = Mix(seed);
		value = Mix(value ^ static_cast<uint64_t>(sessionOrdinal));
		value = Mix(value ^ interval);

		// The upper 24 bits fit exactly in a float, so this conversion has the
		// same result on every supported target.
		constexpr float TURN = static_cast<float>(2.0 * std::numbers::pi);
		constexpr float SCALE = 1.0f / static_cast<float>(1u << 24u);
		return static_cast<float>(value >> 40u) * SCALE * TURN;
	}

	const char *Describe(Stage stage) {
		switch (stage) {
		case Stage::Dialling:
			return "dialling";
		case Stage::Streaming:
			return "streaming";
		case Stage::Playing:
			return "playing";
		case Stage::Refused:
			return "gave up";
		case Stage::TimedOut:
			return "timed out";
		}
		return "?";
	}

	bool Terminal(Stage stage) {
		return stage == Stage::Refused || stage == Stage::TimedOut;
	}

	Stage NextStage(Stage current, const Progress &progress, double waitedSeconds, double deadlineSeconds) {
		if (Terminal(current)) {
			return current;
		}

		// Refusal first. A connector that was refused after being admitted is a
		// server that dropped this client, and reading the flags in the other
		// order would leave it looking as though it were still playing.
		if (progress.Rejected) {
			return Stage::Refused;
		}
		if (progress.Joined) {
			return Stage::Playing;
		}
		if (progress.Admitted) {
			return Stage::Streaming;
		}

		// Only a session that has not moved is written off, and only when a
		// deadline was asked for. A run being debugged passes zero.
		if (deadlineSeconds > 0.0 && waitedSeconds > deadlineSeconds) {
			return Stage::TimedOut;
		}

		return current;
	}

	void RegisterReplicaTypes() {
		engine::scene::RegisterSceneComponents();

		// **`scene`'s classes, for the reason `client::BuildReplicatedWorld`
		// gives at length.** Without them every instance a snapshot names
		// arrives untyped, `ecs.InstanceClass` crosses as an empty name, and the
		// audit disputes every group it looks at - which re-arms the recovery
		// walk for ever. This harness is what measured that: 91,507 B/s at rest
		// before, 16,964 after.
		engine::scene::RegisterSceneClasses();
		engine::game::RegisterGameClasses();
		engine::replication::RegisterReplicationComponents();
		// The server's clock is in every join, and a snapshot with one unknown
		// name is refused whole.
		engine::world::RegisterWallClockTypes();
	}

	Session::Session(const SessionSettings &settings, double nowSeconds)
		: Settings(settings), Store_("replica"), StartedAt(nowSeconds), StageChangedAt(nowSeconds) {
		// An ephemeral port per session, because a server on a datagram socket
		// tells its clients apart by address. Two hundred sessions sharing one
		// socket would be one client to the server, which is the shape this
		// harness exists not to measure.
		auto socket = Settings.MakeTransport ? Settings.MakeTransport() : engine::net::MakeUdpTransport(0);
		if (socket == nullptr) {
			Stage_ = Stage::Refused;
			return;
		}
		engine::net::LossSettings conditions =
			engine::net::SettingsFor(Settings.Network, engine::net::LinkEnd::Client, Settings.NetworkSeed);
		conditions.Now = Settings.Now;
		Wire = std::make_unique<engine::net::LossyTransport>(std::move(socket), conditions);

		engine::replication::ConnectorSettings joining;
		// A caller with a clock of its own wants the run to repeat, and the
		// transport's draws are part of it. Zero would draw them afresh.
		if (Settings.Now) joining.Quic.Connection.ScheduleSeed = Settings.NetworkSeed | 1u;
		Link = std::make_unique<engine::replication::Connector>(*Wire, Settings.Server, nowSeconds, joining);

		// What `client::Client` does with the same message. The player is the one
		// fact a replica cannot derive, and the resource is what the input path
		// reads to find out whether this client has a character yet.
		Link->OnUserMessage([this](std::span<const std::byte> message) {
			engine::game::PortalSessionMessage admission;
			const bool fresh = FreshAdmissionSent && engine::game::DecodePortalSession(message, admission) &&
							   admission.Kind == engine::game::PortalSessionKind::Ready &&
							   admission.Attempt == 1;
			engine::game::JoinNotice notice;
			if (fresh) notice.Player = admission.Player;
			if (fresh || engine::game::DecodeJoinNotice(message, notice)) {
				Mine = notice.Player;
				Store_.SetResource(engine::scene::LocalPlayer{notice.Player});
			}
		});
	}

	Session::~Session() {
		// The connector before the socket it borrows. A link outliving its
		// transport is a dangling reference in a destructor.
		Link.reset();
		if (Wire != nullptr) {
			Wire->Close();
		}
	}

	void Session::Tick(double nowSeconds, uint64_t tick) {
		if (Link == nullptr || Terminal(Stage_)) {
			return;
		}

		// **Nothing but `Poll` announces this client.** A server on a datagram
		// socket cannot stream to an address it has never heard from, so the
		// first thing a client does is speak - and `Poll` is what does it.
		const uint64_t before = engine::core::Clock::Nanoseconds();
		Link->Poll(Store_, nowSeconds);
		ApplyMicroseconds += static_cast<double>(engine::core::Clock::Nanoseconds() - before) / 1000.0;
		Polls++;
		if (Mine != engine::ecs::NULL_ENTITY) {
			const engine::ecs::Entity model = engine::scene::CharacterOf(Store_, Mine);
			const engine::scene::Character *character =
				model == engine::ecs::NULL_ENTITY ? nullptr : Store_.Get<engine::scene::Character>(model);
			const engine::scene::Transform *transform =
				character == nullptr ? nullptr : Store_.Get<engine::scene::Transform>(character->Root);
			if (transform != nullptr) {
				const engine::core::Vector3 position = transform->Frame.Position;
				if (HasLastCharacterPosition) {
					CharacterMovement += (position - LastCharacterPosition).Magnitude();
				}
				LastCharacterPosition = position;
				HasLastCharacterPosition = true;
			}
		}
		if (!FreshAdmissionSent && Link->Admitted()) {
			engine::game::PortalSessionMessage fresh;
			fresh.Kind = engine::game::PortalSessionKind::Fresh;
			fresh.Attempt = 1;
			FreshAdmissionSent = Link->SendUser(engine::game::EncodePortalSession(fresh), nowSeconds);
		}

		const Progress progress{
			.Rejected = Link->Rejected(),
			.Admitted = Link->Admitted(),
			.Joined = Link->Joined(),
		};

		const Stage moved = NextStage(Stage_, progress, nowSeconds - StageChangedAt, Settings.StallSeconds);
		if (moved != Stage_) {
			Stage_ = moved;
			StageChangedAt = nowSeconds;
			if (moved == Stage::Streaming && AdmittedAt == 0.0) {
				AdmittedAt = nowSeconds;
			}
			if (moved == Stage::Playing) {
				// A join that arrives inside one `Poll` never passes through
				// `Streaming`, so the admission time is taken here too rather
				// than left at zero for the fastest sessions.
				if (AdmittedAt == 0.0) {
					AdmittedAt = nowSeconds;
				}
				JoinedAt = nowSeconds;
			}
		}

		if (Stage_ == Stage::Playing && Settings.InputEveryTicks > 0 &&
			tick % Settings.InputEveryTicks == 0) {
			Submit(nowSeconds);
		}

		Link->Advance(nowSeconds);

		// The forgotten list is the server saying "stop drawing these". Nothing
		// here draws, but leaving it to grow would be a leak in the one
		// structure a replica keeps outside the store.
		Link->ClearForgotten();
	}

	void Session::Submit(double nowSeconds) {
		// Nothing to move until the server has said which player is ours and put
		// a character under it. Sending before that is an input the host drops,
		// which would make the refusal counters mean two different things.
		if (Mine == engine::ecs::NULL_ENTITY ||
			engine::scene::CharacterOf(Store_, Mine) == engine::ecs::NULL_ENTITY) {
			return;
		}

		engine::game::MoveInput move;
		float heading = Settings.HeadingRadians;
		if (Settings.RandomHeadingSeed != 0 && Settings.RandomHeadingEveryTicks != 0) {
			const uint64_t submitted = InputsSent + InputsRefused;
			const uint64_t interval = submitted / Settings.RandomHeadingEveryTicks;
			heading = RandomHeadingRadians(Settings.RandomHeadingSeed, Settings.SessionOrdinal, interval);
		}
		move.Direction = engine::core::Vector3{std::cos(heading), 0.0f, std::sin(heading)};
		move.PossessionRevision = engine::scene::PossessionRevisionOf(Store_, Mine);

		// The tick this client last applied, which is what the server rewinds
		// against. `Applied` and not a local count: a client's clock is the
		// server's, seen late.
		if (Link->Submit(Link->Applied(), engine::game::EncodeMoveInput(move), nowSeconds)) {
			InputsSent++;
		} else {
			InputsRefused++;
		}
	}

	SessionReport Session::Report() {
		SessionReport report;
		report.Final = Stage_;
		report.PlayerId = Mine.Id;
		report.Network = Settings.Network.Name;
		report.CharacterMovement = CharacterMovement;
		report.InputsSent = InputsSent;
		report.InputsRefused = InputsRefused;
		report.ApplyMicroseconds = ApplyMicroseconds;
		report.Polls = Polls;

		if (AdmittedAt > 0.0) {
			report.AdmitSeconds = AdmittedAt - StartedAt;
		}
		if (JoinedAt > 0.0) {
			report.JoinSeconds = JoinedAt - StartedAt;
		}

		if (Link != nullptr) {
			const engine::net::ConnectionStats stats = Link->LinkStats();
			report.BytesSent = stats.BytesSent;
			report.BytesReceived = stats.BytesReceived;
			report.PacketsSent = stats.PacketsSent;
			report.PacketsReceived = stats.PacketsReceived;
			report.PacketsLost = stats.PacketsLost;
			report.SendsLost = stats.SendsLost;
			report.RoundTripMilliseconds = stats.RoundTripMilliseconds;

			report.Applied = Link->Applied();
			report.Deltas = Link->ReplicaStats().Deltas;
			report.Rows = Link->ReplicaStats().Rows;
			report.Incomplete = Link->ReplicaStats().Incomplete;
			report.Refusals = Link->Stats().Refused;
		}

		Store_.EachEntity([&report](engine::ecs::Entity) { report.Entities++; });
		return report;
	}
}

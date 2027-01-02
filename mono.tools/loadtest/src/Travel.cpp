#include <engine/core/Clock.hpp>
#include <engine/core/Random.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Play.hpp>
#include <engine/game/ViewerLocale.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/net/Transport.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <loadtest/Session.hpp>
#include <loadtest/Statistics.hpp>
#include <loadtest/Travel.hpp>
#include <thread>
#include <utility>

namespace loadtest {

	using namespace engine;

	namespace {
		// How far in front of a door to line up, how far to the right of its
		// middle to pass, and how far off that line still counts as lined up. A
		// character collides as a capsule two studs wide and the hub's doors are
		// five, so people going opposite ways pass each other in the door.
		constexpr float LINE_UP = 4.5f;
		constexpr float KEEP_RIGHT = 1.05f;
		constexpr float OFF_LINE = 0.4f;

		// A character's radius and a little to spare.
		constexpr float BODY_RADIUS = 1.2f;

		// Less than this much ground in this long is being stuck.
		constexpr float STUCK_STUDS = 1.5f;
		constexpr double STUCK_SECONDS = 1.5;
		constexpr double DETOUR_SECONDS = 0.8;
		// Stuck this often and it tries a different door.
		constexpr uint32_t DETOURS_A_DOOR = 4;

		// How far a body walks out of the last door before it stops. Spread by
		// ordinal, or the first to stop make a wall in front of the door.
		constexpr float WALK_ON = 6.0f;
		constexpr float WALK_ON_SPREAD = 2.0f;
		constexpr uint32_t WALK_ON_ROWS = 5;

		// A body is first seen on the far side some ticks after it came through,
		// at 16 studs a second. Further than this and it came out elsewhere.
		constexpr float NEAR_THE_DOOR = 16.0f;
		constexpr float WALK_SPEED = 16.0f;

		bool Simulated(const std::vector<net::NetworkProfile> &networks) {
			return std::ranges::any_of(networks, [](const auto &network) { return network.Active(); });
		}

		// How long a body is walked on without being seen. Clear of the door on any
		// network, and well short of the far edge of a plaza.
		constexpr double UNSEEN_SECONDS = 1.5;

		// This far below where it last stood, a body is not coming back.
		constexpr float FALLEN_STUDS = 60.0f;

		// The source keeps a crossed body only until its next publication.
		constexpr double GHOST_SECONDS = 5.0;

		// How long after the last of them stopped everybody has to see everybody,
		// and how long a client on a simulated network has for it.
		constexpr double SETTLE_SECONDS = 2.0;
		constexpr double SETTLE_SECONDS_SIMULATED = 15.0;

		// What the end of a run keeps for that, and before it for a handover under
		// way on a bad network and the walk clear of the door.
		constexpr double STOP_SECONDS = 40.0;

		core::Vector3 Level(core::Vector3 of) {
			of.Y = 0.0f;
			const float length = of.Magnitude();
			return length > 1e-4f ? of * (1.0f / length) : core::Vector3{};
		}
	}

	float FurthestFromDoor(double secondsSince, bool simulated) {
		return NEAR_THE_DOOR + (simulated ? WALK_SPEED * static_cast<float>(secondsSince) : 0.0f);
	}

	double SecondsThrough(double now, double heardAt, double shownAt) {
		return now - std::min(heardAt, shownAt);
	}

	bool WalksOnUnseen(double secondsUnseen) {
		return secondsUnseen < UNSEEN_SECONDS;
	}

	bool TimeToStop(double elapsedSeconds, double runSeconds) {
		return elapsedSeconds >= runSeconds - std::min(STOP_SECONDS, runSeconds / 4.0);
	}

	std::string WhyUnfinished(const TravelReport &report, uint32_t crossings) {
		if (!report.State.empty()) return report.State;
		if (report.Crossings.size() < crossings)
			return "not through " + std::to_string(crossings) + " doors in time";
		return report.Finished ? "" : "still walking at the end";
	}

	std::optional<size_t> NextDoor(
		std::span<const std::string> doors, const std::map<std::string, uint32_t> &visits, uint32_t ordinal
	) {
		if (doors.empty()) return {};
		const auto been = [&](size_t door) {
			const auto found = visits.find(doors[door]);
			return found == visits.end() ? 0u : found->second;
		};
		size_t best = ordinal % doors.size();
		for (size_t step = 1; step < doors.size(); step++) {
			const size_t door = (ordinal + step) % doors.size();
			if (been(door) < been(best)) best = door;
		}
		return best;
	}

	core::Vector3
	DoorPoint(const core::Vector3 &at, const core::Vector3 &mouth, const core::Vector3 &normal) {
		const core::Vector3 out = Level(normal);
		core::Vector3 gap = at - mouth;
		gap.Y = 0.0f;
		const float ahead = gap.Dot(out);
		const float side = ahead < 0.0f ? -1.0f : 1.0f;
		const core::Vector3 right = core::Vector3{out.Z, 0.0f, -out.X} * (side * KEEP_RIGHT);
		const core::Vector3 aside = gap - out * ahead - right;
		const bool lined = aside.Magnitude() <= OFF_LINE || std::abs(ahead) <= 1.0f;
		core::Vector3 to =
			lined ? at - out * (ahead + side * LINE_UP) : mouth + right + out * (side * LINE_UP);
		to.Y = at.Y;
		return to;
	}

	core::Vector3
	RoundObstacles(const core::Vector3 &at, const core::Vector3 &to, std::span<const Obstacle> obstacles) {
		core::Vector3 gap = to - at;
		gap.Y = 0.0f;
		const float length = gap.Magnitude();
		const core::Vector3 straight = Level(gap);
		const Obstacle *first = nullptr;
		float nearest = length;
		for (const Obstacle &obstacle : obstacles) {
			core::Vector3 away = obstacle.Centre - at;
			away.Y = 0.0f;
			const float along = away.Dot(straight);
			const float aside = (away - straight * along).Magnitude();
			core::Vector3 left = obstacle.Centre - to;
			left.Y = 0.0f;
			// One that the goal is inside of cannot be gone round.
			if (along <= 0.0f || along >= nearest || aside >= obstacle.Radius ||
				left.Magnitude() < obstacle.Radius)
				continue;
			nearest = along;
			first = &obstacle;
		}
		core::Vector3 way = straight;
		if (first != nullptr) {
			// Along the tangent, on the side the goal is.
			core::Vector3 away = first->Centre - at;
			away.Y = 0.0f;
			const core::Vector3 inward = Level(away);
			core::Vector3 across{-inward.Z, 0.0f, inward.X};
			if (across.Dot(straight) < 0.0f) across = across * -1.0f;
			const float into = std::min(first->Radius / std::max(away.Magnitude(), 1e-3f), 1.0f);
			way = inward * std::sqrt(1.0f - into * into) + across * into;
		}
		// And out of any it is too near already, however it got there.
		for (const Obstacle &obstacle : obstacles) {
			core::Vector3 out = at - obstacle.Centre;
			out.Y = 0.0f;
			const float depth = obstacle.Radius - out.Magnitude();
			if (depth > 0.0f) way = way + Level(out) * std::min(depth * 2.0f, 2.0f);
		}
		const core::Vector3 level = Level(way);
		return level.Magnitude() > 0.5f ? level : straight;
	}

	core::Vector3
	WalkedOn(const core::Vector3 &at, std::span<const core::Vector3> moves, double stepSeconds) {
		core::Vector3 ahead = at;
		for (const core::Vector3 &move : moves)
			ahead = ahead + move * (WALK_SPEED * static_cast<float>(stepSeconds));
		return ahead;
	}

	core::Vector3 SteerToDoor(
		const core::Vector3 &at,
		const core::Vector3 &ahead,
		const core::Vector3 &mouth,
		const core::Vector3 &normal,
		std::span<const Obstacle> obstacles
	) {
		const core::Vector3 out = Level(normal);
		const float from = (at - mouth).Dot(out), to = (ahead - mouth).Dot(out);
		if (from * to < 0.0f) {
			core::Vector3 aside = at + (ahead - at) * (from / (from - to)) - mouth;
			aside.Y = 0.0f;
			if (aside.Magnitude() <= 2.0f * KEEP_RIGHT) return from < 0.0f ? out : -out;
		}
		return RoundObstacles(ahead, DoorPoint(ahead, mouth, normal), obstacles);
	}

	// One connection to one world, and the replica behind it.
	struct Traveller::Leg {
		std::unique_ptr<net::Transport> Socket;
		std::unique_ptr<replication::Connector> Link;
		ecs::Store World{"traveller"};
		std::vector<game::PortalSessionMessage> Messages;
		std::string Name;
		ecs::Entity Player;
		std::string PlayerName;
		float Health = 0.0f;
		bool Spoke = false;
		double LeftAt = 0.0;

		~Leg() {
			Link.reset();
			if (Socket != nullptr) Socket->Close();
		}

		const scene::Character *Rig() const {
			return Player == ecs::NULL_ENTITY
					   ? nullptr
					   : World.Get<scene::Character>(scene::CharacterOf(World, Player));
		}
		const scene::Transform *Body() const {
			const auto *rig = Rig();
			return rig == nullptr ? nullptr : World.Get<scene::Transform>(rig->Root);
		}
		float HealthNow() const {
			const auto *rig = Rig();
			const auto *humanoid = rig == nullptr ? nullptr : World.Get<scene::Humanoid>(rig->Humanoid);
			return humanoid == nullptr ? 0.0f : humanoid->Health;
		}
		bool Say(const game::PortalSessionMessage &message, double now) {
			return Link->SendUser(game::EncodePortalSession(message), now);
		}
		// Where the body will be when every move sent to this server has been played.
		core::Vector3 Ahead(double stepSeconds) const {
			std::vector<core::Vector3> moves;
			for (const replication::Input &input : Link->Unconfirmed())
				if (game::MoveInput move; game::DecodeMoveInput(input.Bytes, move))
					moves.push_back(move.Direction);
			return WalkedOn(Body()->Frame.Position, moves, stepSeconds);
		}
		void Submit(uint64_t number, const core::Vector3 &direction, double stepSeconds, double now) {
			if (Rig() == nullptr && LeftAt == 0.0) return;
			game::MoveInput move;
			move.Direction = direction;
			move.PossessionRevision = scene::PossessionRevisionOf(World, Player);
			move.StepSeconds = stepSeconds;
			(void)Link->Submit(number, game::EncodeMoveInput(move), now);
		}
	};

	namespace {
		// What stands in the way of a body at `at` within a plaza's width:
		// anything solid between its feet and its head. Not other people, who
		// move and can be shouldered past.
		std::vector<Obstacle> ObstaclesNear(ecs::Store &world, const core::Vector3 &at) {
			std::vector<Obstacle> found;
			world.Each<const scene::Collider, const scene::Transform>(
				[&](ecs::Entity entity, const scene::Collider &solid, const scene::Transform &placed) {
					const core::Vector3 centre = placed.Frame.Position;
					if (solid.Trigger || !solid.CanQuery || (centre - at).Magnitude() > 40.0f ||
						world.Has<scene::Character>(world.ParentOf(entity)))
						return;
					const auto *bounds = world.Get<scene::Bounds>(entity);
					const core::Vector3 half = bounds == nullptr ? solid.Extent : bounds->HalfExtent;
					const float tall = std::abs(placed.Frame.UpVector().Y) * half.Y +
									   std::abs(placed.Frame.RightVector().Y) * half.X +
									   std::abs(placed.Frame.ZVector().Y) * half.Z;
					const float wide =
						std::sqrt(half.MagnitudeSquared() - std::min(tall * tall, half.MagnitudeSquared()));
					if (centre.Y - tall > at.Y + 2.0f || centre.Y + tall < at.Y - 2.0f || wide > 20.0f)
						return;
					found.push_back({centre, wide + BODY_RADIUS});
				}
			);
			return found;
		}
	}

	std::unique_ptr<Traveller::Leg> Traveller::Dial(
		const net::Endpoint &to, const std::optional<assets::PublicKey> &pinned, double nowSeconds
	) {
		auto leg = std::make_unique<Leg>();
		leg->Socket = net::MakeUdpTransport(0);
		if (leg->Socket == nullptr) return nullptr;
		if (!Options.Networks.empty()) {
			leg->Socket = std::make_unique<net::LossyTransport>(
				std::move(leg->Socket),
				net::SettingsFor(
					Options.Networks[Ordinal % Options.Networks.size()],
					net::LinkEnd::Client,
					core::Random::Bits(Ordinal * 256 + Dialled++, Options.NetworkSeed)
				)
			);
		}
		replication::ConnectorSettings settings;
		settings.ClientIdentity = &*Identity;
		settings.ServerIdentity = pinned;
		leg->Link = std::make_unique<replication::Connector>(*leg->Socket, to, nowSeconds, settings);
		leg->Link->OnUserMessage([received = leg.get()](std::span<const std::byte> bytes) {
			game::PortalSessionMessage message;
			if (game::DecodePortalSession(bytes, message)) received->Messages.push_back(std::move(message));
		});
		return leg;
	}

	Traveller::Traveller(const TravelOptions &options, uint32_t ordinal, double nowSeconds)
		: Options(options), Ordinal(ordinal), LastProgress(nowSeconds) {
		// A server hands a player only to the key that holds it, so each client
		// has one of its own.
		std::array<std::byte, assets::SigningKey::SEED_BYTES> seed{};
		seed.fill(std::byte{0x5a});
		for (size_t byte = 0; byte < sizeof(ordinal); byte++)
			seed[byte] = std::byte(ordinal >> (8 * byte) & 0xff);
		Identity = assets::SigningKey::FromSeed(seed);
		const auto server = net::Endpoint::Parse(
			Options.Address + ":" + std::to_string(Options.Ports[ordinal % Options.Ports.size()])
		);
		if (!Identity || !server) {
			Fail("the server's address does not parse");
			return;
		}
		Here = Dial(*server, {}, nowSeconds);
		if (Here == nullptr) Fail("no socket could be opened");
	}

	Traveller::~Traveller() = default;

	bool Traveller::Done() const {
		return Failed || Result.Finished;
	}

	bool Traveller::Enough() const {
		return Done() || Result.Crossings.size() >= Options.Crossings;
	}

	void Traveller::Halt() {
		Halted = true;
	}

	bool Traveller::Trailing() const {
		return !Behind.empty();
	}

	void Traveller::Fail(std::string why) {
		Failed = true;
		Result.State = std::move(why);
	}

	void Traveller::Tick(double nowSeconds) {
		PumpTrailing(nowSeconds);
		if (Failed) return;

		Here->Link->Poll(Here->World, nowSeconds);
		if (Next != nullptr) Next->Link->Poll(Next->World, nowSeconds);
		if (Here->Link->Applied() != ShownTick && Here->Body() != nullptr) {
			ShownTick = Here->Link->Applied();
			if (ShownAt > 0.0) LongestUnseen = std::max(LongestUnseen, nowSeconds - ShownAt);
			ShownAt = nowSeconds;
		}

		if (!Here->Spoke && Here->Link->Admitted()) {
			game::PortalSessionMessage fresh;
			fresh.Kind = game::PortalSessionKind::Fresh;
			fresh.Attempt = 1;
			Here->Spoke = Here->Say(fresh, nowSeconds);
		}
		Offered(nowSeconds);
		if (Next != nullptr) HandOver(nowSeconds);
		if (!Failed) Walk(nowSeconds);

		Here->Link->Advance(nowSeconds);
		Here->Link->ClearForgotten();
		if (Next != nullptr) {
			Next->Link->Advance(nowSeconds);
			Next->Link->ClearForgotten();
		}

		if (Failed || Result.Finished) return;
		if (Here->Link->Rejected() || !Here->Link->Live())
			return Fail("lost its connection to '" + Here->Name + "'");
		if (nowSeconds - LastProgress > Options.StallSeconds) {
			const auto *body = Here->Body();
			std::string where = body == nullptr ? "no body"
												: "at " + std::to_string(body->Frame.Position.X) + ", " +
													  std::to_string(body->Frame.Position.Y) + ", " +
													  std::to_string(body->Frame.Position.Z);
			Fail(
				"stalled in '" + Here->Name + "', " + where +
				(Next == nullptr
					 ? ", walking"
					 : std::string(", handing over: admitted ") + (Next->Link->Admitted() ? "yes" : "no") +
						   ", joined " + (Next->Link->Joined() ? "yes" : "no") + ", proceeded " +
						   (Proceeded ? "yes" : "no") + ", crossed " + (CrossedAt > 0.0 ? "yes" : "no") +
						   ", resumed " + (Resumed ? "yes" : "no") + ", player " +
						   (Next->Player != ecs::NULL_ENTITY ? "yes" : "no") + ", body " +
						   (Next->Body() != nullptr ? "yes" : "no") + ", committing " +
						   (Committing ? "yes" : "no"))
			);
		}
	}

	// What the world it is in said: its player, an offer, or that offer's end.
	void Traveller::Offered(double nowSeconds) {
		for (auto &message : std::exchange(Here->Messages, {})) {
			switch (message.Kind) {
			case game::PortalSessionKind::Ready:
				if (Here->Player != ecs::NULL_ENTITY || message.Attempt != 1) break;
				Here->Player = message.Player;
				Here->Name = message.World;
				Visits[Here->Name]++;
				LastProgress = nowSeconds;
				break;
			case game::PortalSessionKind::Transfer: {
				if (Next != nullptr) {
					// Its word that this one is off can still be on the way.
					Following = std::move(message);
					break;
				}
				const auto far = net::Endpoint::Parse(
					(message.Address.empty() ? Options.Address : message.Address) + ":" +
					std::to_string(message.Port)
				);
				Next = far ? Dial(*far, message.Identity, nowSeconds) : nullptr;
				if (Next == nullptr) return Fail("could not dial the far server");
				Offer = std::move(message);
				OfferedAt = nowSeconds;
				CrossedAt = RetryAt = 0.0;
				Proceeded = Resumed = Committing = false;
				break;
			}
			case game::PortalSessionKind::Crossed:
				if (!Offer || message.Attempt != Offer->Attempt) break;
				CrossedAt = nowSeconds;
				Here->LeftAt = nowSeconds;
				break;
			case game::PortalSessionKind::Refused:
				Result.Refusals["source: " + message.Diagnostic]++;
				if (!Offer || message.Attempt != Offer->Attempt || CrossedAt > 0.0) break;
				Next.reset();
				Offer.reset();
				if (Following) Here->Messages.push_back(*std::exchange(Following, std::nullopt));
				break;
			default:
				break;
			}
		}
	}

	void Traveller::HandOver(double nowSeconds) {
		if (Next->Link->Rejected() || !Next->Link->Live()) {
			Result.Refusals["the far connection ended"]++;
			// Before the body has gone this is only an offer to turn down. After,
			// the destination holds the player for whoever proves the key.
			if (!Proceeded) {
				game::PortalSessionMessage refused;
				refused.Kind = game::PortalSessionKind::Refused;
				refused.Attempt = Offer->Attempt;
				refused.Diagnostic = "the far connection ended";
				(void)Here->Say(refused, nowSeconds);
				Next.reset();
				Offer.reset();
				if (Following) Here->Messages.push_back(*std::exchange(Following, std::nullopt));
				return;
			}
			const auto far = net::Endpoint::Parse(
				(Offer->Address.empty() ? Options.Address : Offer->Address) + ":" +
				std::to_string(Offer->Port)
			);
			Next = Dial(*far, Offer->Identity, nowSeconds);
			Resumed = Committing = false;
			return;
		}

		// A client speaks as soon as it is admitted. A silent one has its join
		// held for the player it may be about to ask for.
		if (!Next->Spoke && Next->Link->Admitted())
			Next->Spoke = Next->Link->SendUser(game::EncodeViewerLocale("en"), nowSeconds);

		game::PortalSessionMessage message;
		message.Attempt = Offer->Attempt;
		message.Claim = Offer->Claim;
		if (!Proceeded) {
			if (!Next->Link->Joined()) return;
			Here->PlayerName = std::string(Here->World.InstanceNameOf(Here->Player).Text());
			Here->Health = Here->HealthNow();
			message.Kind = game::PortalSessionKind::Proceed;
			Proceeded = Here->Say(message, nowSeconds);
			return;
		}
		if (CrossedAt == 0.0 || nowSeconds < RetryAt) return;

		for (const auto &reply : std::exchange(Next->Messages, {})) {
			if (reply.Attempt != Offer->Attempt) continue;
			if (reply.Kind == game::PortalSessionKind::Refused) {
				// The body is already there, so the claim is made again.
				Result.Refusals["destination: " + reply.Diagnostic]++;
				Resumed = Committing = false;
				RetryAt = nowSeconds + 0.25;
				return;
			}
			if (reply.Kind == game::PortalSessionKind::Ready) {
				Next->Player = reply.Player;
				Next->Name = reply.World;
			}
			if (reply.Kind == game::PortalSessionKind::Committed) return Arrive(nowSeconds);
		}
		if (!Resumed) {
			message.Kind = game::PortalSessionKind::Resume;
			Resumed = Next->Say(message, nowSeconds);
		} else if (Next->Player != ecs::NULL_ENTITY && Next->Body() != nullptr && !Committing) {
			message.Kind = game::PortalSessionKind::Commit;
			Committing = Next->Say(message, nowSeconds);
		}
	}

	// The far server has given this client its player.
	void Traveller::Arrive(double nowSeconds) {
		Crossing crossing;
		crossing.From = Here->Name;
		crossing.To = Next->Name;
		crossing.Door = Door;
		crossing.CrossedSeconds = CrossedAt - OfferedAt;
		crossing.HeldSeconds = nowSeconds - OfferedAt;

		const std::string between = crossing.From + " to " + crossing.To + ": ";
		if (Next->Name != Offer->Claim.Destination)
			Result.Faults.push_back(between + "the offer was for " + Offer->Claim.Destination);
		const std::string name(Next->World.InstanceNameOf(Next->Player).Text());
		if (name != Here->PlayerName)
			Result.Faults.push_back(between + "'" + Here->PlayerName + "' came out as '" + name + "'");
		if (Next->HealthNow() != Here->Health)
			Result.Faults.push_back(
				between + "health " + std::to_string(Here->Health) + " came out as " +
				std::to_string(Next->HealthNow())
			);

		const core::Vector3 position = Next->Body()->Frame.Position;
		if (ExitMouth) {
			crossing.ArrivalDistance = (position - *ExitMouth).Magnitude();
			// Still in the door it can be seen at either end of it.
			if (Next->World.Has<scene::WormholeRiding>(Next->Rig()->Root))
				crossing.ArrivalDistance =
					std::min(crossing.ArrivalDistance, (position - EntryMouth).Magnitude());
			crossing.ArrivalSeconds = SecondsThrough(nowSeconds, CrossedAt, ShownAt);
			const float allowed = FurthestFromDoor(crossing.ArrivalSeconds, Simulated(Options.Networks));
			if (crossing.ArrivalDistance > allowed)
				Result.Faults.push_back(
					between + "was " + std::to_string(crossing.ArrivalDistance) +
					" studs from the door, and " + std::to_string(allowed) +
					" are allowed: the source last showed it " + std::to_string(nowSeconds - ShownAt) +
					" s before, and word that it went through came " +
					std::to_string(nowSeconds - CrossedAt) + " s before"
				);
		}
		Free.reset();
		Stood.reset();
		LongestUnseen = 0.0;
		Aimed = false;
		Leaving = Beyond;
		// Not where it is first seen: on a slow link that can be nearer the next door.
		ArrivedAt = ExitMouth.value_or(position);
		ExitMouth.reset();
		ShownTick = 0;
		ProgressFrom = position;
		ProgressAt = nowSeconds;
		DetourUntil = 0.0;
		HaltedDetours = 0;
		Visits[Next->Name]++;
		LastProgress = nowSeconds;
		Result.Crossings.push_back(std::move(crossing));

		Here->LeftAt = nowSeconds;
		Behind.push_back(std::move(Here));
		Here = std::move(Next);
		Offer.reset();
		Following.reset();
	}

	// Watches each world it left until the body is gone from it.
	void Traveller::PumpTrailing(double nowSeconds) {
		std::erase_if(Behind, [&](const auto &leg) {
			leg->Link->Poll(leg->World, nowSeconds);
			leg->Link->Advance(nowSeconds);
			const bool gone = !leg->World.Alive(leg->Player);
			const bool ghost = !gone && nowSeconds - leg->LeftAt > GHOST_SECONDS;
			if (ghost) Result.Ghosts++;
			if (!gone && !ghost) return false;
			leg->Link->Disconnect(nowSeconds);
			return true;
		});
	}

	// Aims at one door from where the body stands: which way is through it, and
	// where and which way that comes out.
	void Traveller::Take(const scene::WormholeRoute &route, const core::Vector3 &from) {
		const core::Vector3 out = Level(route.MouthFrame.LookVector());
		Door = std::string(Here->World.InstanceNameOf(route.Mouth).Text());
		EntryMouth = route.MouthFrame.Position;
		ExitMouth = route.StandInFrame.Position;
		Through = (from - route.MouthFrame.Position).Dot(out) < 0.0f ? out : -out;
		Beyond = route.StandInFrame.VectorToWorldSpace(route.MouthFrame.VectorToObjectSpace(Through));
	}

	// Whether the body dropped out of the world, which ends this client. It says where
	// the ground ended, because a body that fell for minutes tells nobody.
	bool Traveller::Fell(const core::Vector3 &at, double nowSeconds) {
		// Only a new place says anything. The same one again is a silent link.
		if (ShownAt != nowSeconds) return false;
		if (!Stood || at.Y >= SeenHeight - 0.05f) {
			Stood = at;
			StoodAt = nowSeconds;
		}
		SeenHeight = at.Y;
		if (at.Y > Stood->Y - FALLEN_STUDS) return false;
		Fail(
			"fell out of '" + Here->Name + "' at " + std::to_string(Stood->X) + ", " +
			std::to_string(Stood->Y) + ", " + std::to_string(Stood->Z) + ", " +
			std::to_string(StoodAt - LastProgress) + " s after it came, unseen for up to " +
			std::to_string(LongestUnseen) + " s"
		);
		return true;
	}

	// Says which way to walk, or to stand still when the body has not been seen for too
	// long. The source steers a crossed body with what it is still sent.
	void Traveller::Go(const core::Vector3 &way, double nowSeconds) {
		const bool gone = Offer && CrossedAt > 0.0;
		const double unseen = SecondsThrough(nowSeconds, gone ? CrossedAt : nowSeconds, ShownAt);
		Here->Submit(
			++Moves, WalksOnUnseen(unseen) ? way : core::Vector3{}, 1.0 / Options.TickRate, nowSeconds
		);
	}

	void Traveller::Walk(double nowSeconds) {
		const auto *body = Here->Body();
		if (body == nullptr && Offer) return Go(Through, nowSeconds);
		if (body == nullptr) return;
		const core::Vector3 at = body->Frame.Position;

		// A door is steered through in the directions of the side it was entered
		// from, whichever of the two worlds holds the body, and out of it in the
		// other's. Straight, because a body that keeps to a slant goes round the
		// edge of the doorway and back into the world it came from.
		std::vector<scene::WormholeRoute> routes;
		scene::GatherWormholeRoutes(Here->World, routes);
		if (const auto *riding = Here->World.Get<scene::WormholeRiding>(Here->Rig()->Root)) {
			const ecs::Entity entered = riding->EntrySide == 0 ? riding->MouthA : riding->MouthB;
			for (const auto &route : routes) {
				if (route.Mouth != entered) continue;
				// A crowd can carry it into a door it was only going past, or
				// back into the one it is leaving, which it backs out of.
				if (Free)
					Take(route, *Free);
				else if (!Aimed)
					Take(route, route.MouthFrame.Position - Leaving);
				Aimed = true;
				Free.reset();
				break;
			}
			// It walked on into this door before word to stop got there, so it has to
			// come out and stop again.
			Result.Finished = false;
			Heading = Through;
			// In a door it can be drawn at the far end, which is no fall.
			Stood.reset();
			return Go(Heading, nowSeconds);
		}
		if (Fell(at, nowSeconds)) return;
		if (Offer) return Go(Through, nowSeconds);
		Free = at;
		Heading = Leaving;

		if (Halted) {
			// Clear of the door it came by, or never in one.
			const float on = WALK_ON + WALK_ON_SPREAD * float(Ordinal % WALK_ON_ROWS);
			if (Result.Finished || !ArrivedAt || (at - *ArrivedAt).Magnitude() >= on ||
				HaltedDetours >= DETOURS_A_DOOR) {
				// Said every tick, because the server walks it on with the last it heard.
				Result.Finished = true;
				return Go({}, nowSeconds);
			}
		} else {
			// On through another door, not back through the one it came out of.
			if (ArrivedAt && routes.size() > 1) {
				const auto from = [&](const scene::WormholeRoute &route) {
					return (route.MouthFrame.Position - *ArrivedAt).Magnitude();
				};
				routes.erase(std::ranges::min_element(routes, {}, from));
			}
			std::vector<std::string> doors;
			for (const auto &route : routes)
				doors.emplace_back(route.DestinationWorld.Text());
			const auto door = NextDoor(doors, Visits, Ordinal);
			if (!door) return;
			Toward = doors[*door];
			Take(routes[*door], at);
			const auto &mouth = routes[*door].MouthFrame;
			const core::Vector3 ahead = Here->Ahead(1.0 / Options.TickRate);
			Heading =
				SteerToDoor(at, ahead, mouth.Position, mouth.LookVector(), ObstaclesNear(Here->World, ahead));
		}

		// Something is in the way: a landmark, a gate post or somebody else. Go
		// round it, one side and then the other.
		if (nowSeconds - ProgressAt >= STUCK_SECONDS) {
			if ((at - ProgressFrom).Magnitude() < STUCK_STUDS) {
				DetourUntil = nowSeconds + DETOUR_SECONDS;
				Detours++;
				if (Halted) HaltedDetours++;
				if (Detours % DETOURS_A_DOOR == 0 && !Result.Finished) Visits[Toward]++;
			}
			ProgressFrom = at;
			ProgressAt = nowSeconds;
		}
		core::Vector3 going = Heading;
		if (nowSeconds < DetourUntil) {
			// To one side, then the other, then further back each time round.
			const float side = (Detours + Ordinal) % 2 == 0 ? 1.0f : -1.0f;
			// One that is only looking for room to stand never backs into the
			// door it came by, which would take it through again.
			const float back = Halted ? 0.0f : 0.3f + 0.4f * float(Detours / 2 % 4);
			going = Level(core::Vector3{-Heading.Z, 0.0f, Heading.X} * side - Heading * back);
		}
		Go(going, nowSeconds);
	}

	TravelReport Traveller::Report() const {
		TravelReport report = Result;
		if (Here == nullptr) return report;
		report.World = Here->Name;
		if (scene::PlayersOf(Here->World) == ecs::NULL_ENTITY) return report;
		report.PlayersSeen = scene::PlayerCount(Here->World);
		Here->World.EachChild(scene::PlayersOf(Here->World), [&](ecs::Entity player) {
			const auto *rig = Here->World.Get<scene::Character>(scene::CharacterOf(Here->World, player));
			if (rig != nullptr && Here->World.Has<scene::Transform>(rig->Root)) report.BodiesSeen++;
		});
		return report;
	}

	namespace {
		std::vector<TravelReport> ReportsOf(const std::vector<std::unique_ptr<Traveller>> &travellers) {
			std::vector<TravelReport> reports;
			for (const auto &traveller : travellers)
				reports.push_back(traveller->Report());
			return reports;
		}

		std::map<std::string, size_t> PopulationOf(const std::vector<TravelReport> &reports) {
			std::map<std::string, size_t> population;
			for (const TravelReport &report : reports)
				population[report.World]++;
			return population;
		}

		// The clients that see more or fewer people than are where they are.
		std::vector<size_t> Miscounted(const std::vector<TravelReport> &reports) {
			const auto population = PopulationOf(reports);
			std::vector<size_t> out;
			for (size_t index = 0; index < reports.size(); index++) {
				const size_t with = population.at(reports[index].World);
				if (reports[index].PlayersSeen != with || reports[index].BodiesSeen != with)
					out.push_back(index);
			}
			return out;
		}
	}

	bool RunTravel(const TravelOptions &options) {
		RegisterReplicaTypes();
		const auto clock = [] { return static_cast<double>(core::Clock::Nanoseconds()) / 1e9; };
		const double started = clock();
		const double step = 1.0 / options.TickRate;

		std::vector<std::unique_ptr<Traveller>> travellers;
		double settledAt = 0.0;
		const double lastWord = Simulated(options.Networks) ? SETTLE_SECONDS_SIMULATED : SETTLE_SECONDS;
		double nextTick = started;
		double busy = 0.0;
		uint64_t ticks = 0;
		while (true) {
			const double now = clock();
			// A few a tick, as people arrive.
			for (int dial = 0; dial < 4 && travellers.size() < options.Clients; dial++)
				travellers.push_back(
					std::make_unique<Traveller>(options, static_cast<uint32_t>(travellers.size()), now)
				);
			for (const auto &traveller : travellers)
				traveller->Tick(now);
			busy += clock() - now;
			ticks++;

			// Everybody keeps going until everybody has been through enough doors.
			// One that stopped early would stand in the way of the rest.
			if (travellers.size() == options.Clients &&
				(TimeToStop(now - started, options.Seconds) ||
				 std::ranges::all_of(travellers, [](const auto &one) { return one->Enough(); })))
				for (const auto &traveller : travellers)
					traveller->Halt();

			const bool settled =
				travellers.size() == options.Clients && std::ranges::all_of(travellers, [](const auto &one) {
					return one->Done() && !one->Trailing();
				});
			if (!settled)
				settledAt = 0.0;
			else if (settledAt == 0.0)
				settledAt = now;
			// Time for the last of them to reach everybody else's replica. A bad
			// network gets longer, and has to use it for that and nothing else.
			const double waited = now - settledAt;
			if (settled && waited > SETTLE_SECONDS &&
				(waited > lastWord || Miscounted(ReportsOf(travellers)).empty()))
				break;
			if (now - started > options.Seconds) break;

			nextTick = std::max(nextTick + step, now);
			const double wait = nextTick - clock();
			if (wait > 0.0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
		}

		const std::vector<TravelReport> reports = ReportsOf(travellers);
		const auto population = PopulationOf(reports);
		const std::vector<size_t> miscounted = Miscounted(reports);

		size_t finished = 0, crossings = 0, ghosts = 0, faults = 0;
		std::vector<double> crossed, held;
		std::pair<float, double> furthest{};
		std::map<std::string, size_t> doors;
		std::map<std::string, uint32_t> refusals;
		for (size_t index = 0; index < reports.size(); index++) {
			const TravelReport &report = reports[index];
			const std::string unfinished = WhyUnfinished(report, options.Crossings);
			finished += unfinished.empty() ? 1 : 0;
			ghosts += report.Ghosts;
			crossings += report.Crossings.size();
			for (const Crossing &crossing : report.Crossings) {
				doors[crossing.From + " " + crossing.Door + " -> " + crossing.To]++;
				crossed.push_back(crossing.CrossedSeconds);
				held.push_back(crossing.HeldSeconds);
				furthest = std::max(furthest, {crossing.ArrivalDistance, crossing.ArrivalSeconds});
			}
			for (const auto &[why, count] : report.Refusals)
				refusals[why] += count;
			for (const std::string &fault : report.Faults) {
				faults++;
				std::printf("FAULT client %zu: %s\n", index, fault.c_str());
			}
			if (!unfinished.empty())
				std::printf(
					"UNFINISHED client %zu after %zu crossing(s): %s\n",
					index,
					report.Crossings.size(),
					unfinished.c_str()
				);
		}
		for (const size_t index : miscounted)
			std::printf(
				"MISCOUNT client %zu in '%s' sees %zu player(s) and %zu bodies, and %zu are there\n",
				index,
				reports[index].World.c_str(),
				reports[index].PlayersSeen,
				reports[index].BodiesSeen,
				population.at(reports[index].World)
			);

		std::printf(
			"travel: %u client(s), %zu finished, %zu crossing(s) in %.1f s\n",
			options.Clients,
			finished,
			crossings,
			clock() - started
		);
		for (const auto &[door, count] : doors)
			std::printf("  %-46s %zu\n", door.c_str(), count);
		std::printf(
			"  offer to crossed   p50 %.2f s  p95 %.2f s  max %.2f s\n",
			Percentile(crossed, 0.5),
			Percentile(crossed, 0.95),
			Percentile(crossed, 1.0)
		);
		std::printf(
			"  offer to in hand   p50 %.2f s  p95 %.2f s  max %.2f s\n",
			Percentile(held, 0.5),
			Percentile(held, 0.95),
			Percentile(held, 1.0)
		);
		std::printf(
			"  furthest first seen from a door  %.1f studs, %.2f s after\n", furthest.first, furthest.second
		);
		std::printf("  harness tick  %.2f ms of %.2f\n", 1000.0 * busy / double(ticks), 1000.0 * step);
		for (const auto &[world, count] : population)
			std::printf("  ended in '%s'  %zu\n", world.c_str(), count);
		for (const auto &[why, count] : refusals)
			std::printf("  refused %u time(s): %s\n", count, why.c_str());
		std::printf("  ghosts %zu, faults %zu, miscounts %zu\n", ghosts, faults, miscounted.size());

		return finished == options.Clients && ghosts == 0 && faults == 0 && miscounted.empty();
	}
}

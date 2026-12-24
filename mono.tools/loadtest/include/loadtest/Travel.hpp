#pragma once

// arch-waiver public-header: the travelling half of the load test, driven by
// `app/main.cpp` and measured by `tests/Travel.cpp`.

// Virtual clients that walk through the wormhole doorways between worlds.
//
// Each world is its own server process, so a crossing is a handover: the source
// offers a transfer, the client dials the far server it names, tells the source
// to go ahead, and claims its player on the far side. These are the same
// messages `client::Client` sends, over the same connector.
//
// Everything a traveller knows about the doors it reads from its own replica,
// so any set of worlds joined by cross-world wormholes will do.
//
// @tier shared

#include <engine/assets/Signature.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/game/PortalSession.hpp>
#include <engine/net/Conditions.hpp>
#include <engine/net/Endpoint.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace loadtest {

	// Where a body will be when the moves on their way to the server have been played.
	//
	// A player steers by this and not by the place last heard, because a client
	// predicts its own body. One that steers by the heard place runs past its goal by
	// what it walks in a round trip, and circles it for ever on a slow, regular link.
	//
	// @param at          The place last heard.
	// @param moves       The directions sent since the last one that place has in it.
	// @param stepSeconds How long each of them is walked.
	engine::core::Vector3 WalkedOn(
		const engine::core::Vector3 &at, std::span<const engine::core::Vector3> moves, double stepSeconds
	);

	// How a cohort of travellers is shaped.
	struct TravelOptions {
		uint32_t Clients = 64;
		std::string Address = "127.0.0.1";

		// One server per world. Clients start in them in turn.
		std::vector<uint16_t> Ports;

		// How many doors each client goes through at least. All of them walk on
		// until the last has been through this many, or until it is `TimeToStop`.
		uint32_t Crossings = 6;

		double TickRate = 30.0;

		// A client that finishes no crossing in this long has failed. Well past
		// the half minute and more that somebody waits for a turn at a busy door.
		double StallSeconds = 120.0;

		// The whole run ends here whatever is still going on.
		double Seconds = 300.0;

		// As `Options::Networks`. Every server a client dials is reached through
		// the network of that client.
		//@{
		std::vector<engine::net::NetworkProfile> Networks;
		uint32_t NetworkSeed = 1;
		//@}
	};

	// The door to take next: the world least often been in, so a few crossings
	// see every world. Ties are split by `ordinal`, so a cohort spreads over the
	// doors rather than queueing at one.
	//
	// @param doors    The worlds the doors here lead to.
	// @param visits   How often this client has been in each world.
	// @param ordinal  This client's number.
	// @return An index into `doors`, or nothing when there are none.
	std::optional<size_t> NextDoor(
		std::span<const std::string> doors, const std::map<std::string, uint32_t> &visits, uint32_t ordinal
	);

	// How far from its door a body may be when its client first holds it there.
	//
	// It walks on while the client asks the far server for it, which takes two round
	// trips and one more for each message lost. So on a simulated network it may be
	// as far as it can have walked in that time. Further, and it came out elsewhere.
	//
	// @param secondsSince Since it can have gone through, as `SecondsThrough` counts.
	// @param simulated    Whether any client is on a simulated network.
	// @return The distance in studs.
	float FurthestFromDoor(double secondsSince, bool simulated);

	// The longest a body can have been through its door.
	//
	// Word of it can be late, because one lost message holds back the ones after it.
	// But it cannot have gone before the source sent the last tick that shows it there.
	//
	// @param now     The time now, in seconds, as the other two.
	// @param heardAt When the client heard that it went through.
	// @param shownAt When the client got the last tick with the body still in the source.
	double SecondsThrough(double now, double heardAt, double shownAt);

	// Whether a body its client cannot see is still told to walk on.
	//
	// For a moment it is, or it would stop in every doorway and in the way of everybody
	// else. But a player who sees nothing for longer lets go. One that does not walks
	// across the world on the far side and off its other edge.
	//
	// @param secondsUnseen Since the last place heard, or since it went through a door
	//                      as `SecondsThrough` counts.
	bool WalksOnUnseen(double secondsUnseen);

	// Where to walk to go through a door: to a point square in front of its
	// right-hand half first, then straight on and out of the other side.
	//
	// @param at     Where the body is.
	// @param mouth  The middle of the door.
	// @param normal The way the door looks. Either sign.
	// @return A point as high as `at`.
	engine::core::Vector3 DoorPoint(
		const engine::core::Vector3 &at,
		const engine::core::Vector3 &mouth,
		const engine::core::Vector3 &normal
	);

	// An upright round thing nobody can walk through, wide enough that a body's
	// centre on its edge just clears it.
	struct Obstacle {
		engine::core::Vector3 Centre;
		float Radius = 0.0f;
	};

	// Which way to walk to reach a point, round the first obstacle on the way.
	//
	// @return A level unit direction.
	engine::core::Vector3 RoundObstacles(
		const engine::core::Vector3 &at, const engine::core::Vector3 &to, std::span<const Obstacle> obstacles
	);

	// One finished crossing.
	struct Crossing {
		std::string From;
		std::string To;
		// The mouth it left by.
		std::string Door;

		// From the source's offer to the body having crossed, and to this client
		// holding its player on the far server.
		//@{
		double CrossedSeconds = 0.0;
		double HeldSeconds = 0.0;
		//@}

		// How far from the far door the body was when first seen there, and the
		// longest it can have been through it by then.
		//@{
		float ArrivalDistance = 0.0f;
		double ArrivalSeconds = 0.0;
		//@}
	};

	// What one traveller did.
	struct TravelReport {
		std::vector<Crossing> Crossings;

		// Offers the source or the destination took back, by what they said.
		std::map<std::string, uint32_t> Refusals;

		// Times the source still showed the body seconds after it had left.
		uint32_t Ghosts = 0;

		// Crossings after which the player had another name, another health or no
		// body, or stood nowhere near the door it came out of.
		std::vector<std::string> Faults;

		// Where it ended, and how many players and bodies it saw there.
		//@{
		std::string World;
		size_t PlayersSeen = 0;
		size_t BodiesSeen = 0;
		//@}

		// Whether it was told to stop and walked clear of the last door.
		bool Finished = false;

		// What ended it, for one that failed.
		std::string State;
	};

	// Whether everybody has to stop, though somebody has not been through enough
	// doors. What is left of the run is for coming to a stand and being counted, so
	// one slow client answers for itself and not for everyone who walked on with it.
	bool TimeToStop(double elapsedSeconds, double runSeconds);

	// Why one client did not do what was asked, or nothing when it did.
	//
	// @param crossings How many doors were asked for.
	std::string WhyUnfinished(const TravelReport &report, uint32_t crossings);

	// One virtual client, wherever it is.
	class Traveller {
	  public:
		Traveller(const TravelOptions &options, uint32_t ordinal, double nowSeconds);
		~Traveller();

		Traveller(const Traveller &) = delete;
		Traveller &operator=(const Traveller &) = delete;

		void Tick(double nowSeconds);

		// Whether there is nothing left for it to do, one way or the other.
		bool Done() const;

		// Whether it has made every crossing asked of it, or never will.
		bool Enough() const;

		// Takes no more doors: it comes out of the one it is in and stops.
		void Halt();

		// Whether it is still waiting to hear that a body it left is gone.
		bool Trailing() const;

		TravelReport Report() const;

	  private:
		struct Leg;

		std::unique_ptr<Leg> Dial(
			const engine::net::Endpoint &to,
			const std::optional<engine::assets::PublicKey> &pinned,
			double nowSeconds
		);
		void Walk(double nowSeconds);
		void Go(const engine::core::Vector3 &way, double nowSeconds);
		bool Fell(const engine::core::Vector3 &at, double nowSeconds);
		void Offered(double nowSeconds);
		void HandOver(double nowSeconds);
		void Arrive(double nowSeconds);
		void PumpTrailing(double nowSeconds);
		void Take(const engine::scene::WormholeRoute &route, const engine::core::Vector3 &from);
		void Fail(std::string why);

		TravelOptions Options;
		uint32_t Ordinal = 0;
		// Moves made so far, on whichever server. Each has its own number, so what
		// the server has played says which are still on their way.
		uint64_t Moves = 0;
		// Servers dialled so far, so no two links repeat each other's losses.
		uint32_t Dialled = 0;
		std::optional<engine::assets::SigningKey> Identity;

		std::unique_ptr<Leg> Here;
		std::unique_ptr<Leg> Next;
		std::vector<std::unique_ptr<Leg>> Behind;

		// The handover in hand.
		//@{
		std::optional<engine::game::PortalSessionMessage> Offer;
		// The offer after it, made before this one was known to be off.
		std::optional<engine::game::PortalSessionMessage> Following;
		double OfferedAt = 0.0;
		double CrossedAt = 0.0;
		double RetryAt = 0.0;
		// The last tick that showed the body in the world it is leaving, and when
		// it came.
		uint64_t ShownTick = 0;
		double ShownAt = 0.0;
		// Longest wait for such a tick since it came into this world.
		double LongestUnseen = 0.0;
		bool Proceeded = false;
		bool Resumed = false;
		bool Committing = false;
		//@}

		// Walking: the way it goes now, straight through its door on this side
		// and out of it on the far one, and the detour round what is in the way.
		//@{
		engine::core::Vector3 Heading;
		engine::core::Vector3 Through;
		engine::core::Vector3 Beyond;
		// The way out of the door it last came by.
		engine::core::Vector3 Leaving;
		engine::core::Vector3 ProgressFrom;
		double ProgressAt = 0.0;
		double DetourUntil = 0.0;
		uint32_t Detours = 0;
		// Of those, since it was last told to stop and came out of a door.
		uint32_t HaltedDetours = 0;
		// The world its chosen door leads to.
		std::string Toward;
		// The middle of the door it last came by.
		std::optional<engine::core::Vector3> ArrivedAt;
		engine::core::Vector3 EntryMouth;
		std::optional<engine::core::Vector3> ExitMouth;
		std::string Door;
		// Where the body last stood outside a door.
		std::optional<engine::core::Vector3> Free;
		// Where the body last stood and not fell, when that was, and how high it was
		// last seen.
		//@{
		std::optional<engine::core::Vector3> Stood;
		double StoodAt = 0.0;
		float SeenHeight = 0.0f;
		//@}
		// Whether the door it is in is one it entered from this world.
		bool Aimed = false;
		//@}

		std::map<std::string, uint32_t> Visits;
		TravelReport Result;
		double LastProgress = 0.0;
		bool Failed = false;
		bool Halted = false;
	};

	// Which way to walk to go through a door, for a body heard at one place that will
	// be at another. One that will be through already keeps straight on: a door it has
	// not been heard to enter yet is not one it missed.
	//
	// @param at     The place last heard.
	// @param ahead  Where it will be, as `WalkedOn` says.
	// @param mouth  The middle of the door.
	// @param normal The way the door looks. Either sign.
	// @return A level unit direction.
	engine::core::Vector3 SteerToDoor(
		const engine::core::Vector3 &at,
		const engine::core::Vector3 &ahead,
		const engine::core::Vector3 &mouth,
		const engine::core::Vector3 &normal,
		std::span<const Obstacle> obstacles
	);

	// Runs a cohort to the end and prints what happened.
	//
	// @return Whether every client made every crossing, nothing was left behind
	//         in a world, and every client sees the players that are with it.
	bool RunTravel(const TravelOptions &options);
}

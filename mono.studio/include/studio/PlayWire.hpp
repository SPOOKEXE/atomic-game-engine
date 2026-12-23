#pragma once

// The simulated network between the two halves of a Play run.
//
// A `PlayLink` hands its messages straight across while nothing is simulated.
// Once a profile is chosen they go through this instead: two real sessions of
// the default wire over a loopback, with a `LossyTransport` on the client's end,
// so an author meets the same resends, pacing and lateness a player would.
//
// The clock is its owner's. A frame says how much time passed, which keeps two
// runs of one test alike and lets a paused editor still settle its link.

#include <engine/net/Conditions.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/replication/LinkHistory.hpp>
#include <engine/replication/QuicSession.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <vector>

namespace studio {
	// Both ends of one simulated connection in this process.
	class PlayWire {
	  public:
		using Message = std::vector<std::byte>;

		// @param seed Tells the clients of one run apart, on top of the setup's.
		PlayWire(const engine::net::NetworkSetup &network, uint32_t seed);
		~PlayWire();

		// The sessions hold references into this object.
		PlayWire(const PlayWire &) = delete;
		PlayWire &operator=(const PlayWire &) = delete;

		void SetProfile(const engine::net::NetworkProfile &profile);
		void Interrupt(double seconds);

		// Moves the clock on and does what fell due: arrivals, resends, a new
		// tick's budget.
		void Advance(double seconds);

		// Queues a message for the authority, or for the client. Kept in order
		// until the session takes it, as a client keeps what its budget refused.
		//@{
		void Up(std::span<const std::byte> message);
		void Down(std::span<const std::byte> message);
		//@}

		// Sends one of the authority's own messages now or not at all.
		//
		// @return `false` when it did not fit, and the authority must be told.
		bool Offer(std::span<const std::byte> message);

		// How many of the unreliable messages `Offer` last took did not fit after
		// all, counted from the newest. Known after `Exchange`.
		size_t DroppedAtFlush() const;

		// Puts what was sent on the wire and takes in what has arrived.
		void Exchange();

		// What has arrived at each end, in the order it did.
		//@{
		std::vector<Message> TakeAtAuthority();
		std::vector<Message> TakeAtClient();
		//@}

		// What one publish may cost, as `Authority::SetAllowance` takes it. Zero
		// before the two ends have met.
		//@{
		size_t AllowanceBytes() const;
		size_t JoinAllowanceBytes() const;
		//@}

		double RoundTripSeconds() const;

		// The client's connection and what the simulated network did to it. The
		// messages are the caller's to count, because it counts them on a direct
		// link as well.
		engine::replication::LinkSample Sample() const;

	  private:
		static void
		SendQueued(std::deque<Message> &queue, engine::replication::QuicSession *through, double nowSeconds);
		void ReceiveAtAuthority();
		void ReceiveAtClient();

		double Now = 0.0;
		std::unique_ptr<engine::net::Transport> AuthorityEnd;
		std::unique_ptr<engine::net::LossyTransport> ClientEnd;
		engine::replication::QuicSessionSettings Accepting;
		std::unique_ptr<engine::replication::QuicSession> AuthoritySide;
		std::unique_ptr<engine::replication::QuicSession> ClientSide;

		std::deque<Message> QueuedUp;
		std::deque<Message> QueuedDown;
		std::vector<Message> AtAuthority;
		std::vector<Message> AtClient;
		std::vector<std::byte> Datagram;
	};
}

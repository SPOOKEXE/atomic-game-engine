#pragma once

// A real transport with a bad network in front of it.
//
// Every transport in this module either delivers or refuses **here and now**,
// and both answer `Ok` for anything they let go of. The third outcome - a
// datagram that left, was accepted and arrived late, twice or never - is the
// one the whole design above this layer is built around. This produces it,
// under the caller's control.
//
// **A wrapper, not a third implementation of the interface.** It holds another
// `Transport`, so what it mistreats is real datagrams carrying real framing. A
// third implementation would be a third set of bugs.
//
// **Two directions, each its own.** What arrives is judged in `Receive` and
// what leaves is judged in `Send`, so wrapping one end is enough to describe a
// whole link. `Send` still answers `Ok` for a datagram the conditions took: it
// left, and a sender on a real network is told nothing more. The statuses that
// are the sender's own business - `TooLarge`, `Unreachable`, `Closed` - are
// answered as before.
//
// **Each peer has its own link.** A server has one socket and many players,
// and the bandwidth, the queue and the numbering of one of them are not the
// others'.
//
// **Deterministic, and `Conditions.hpp` says exactly how far.** The nth
// datagram of a direction has the same loss, duplicate, reorder and jitter for
// one seed on every run. When it arrives follows the clock, which a test
// replaces. Nothing here has a thread or a timer: a delayed datagram moves when
// the owner next calls `Send` or `Receive`, so a delay is as fine as the
// owner's polling.
//
// **Nominating one datagram is worth more than a percentage** in a test of one
// behaviour. "The third datagram never arrived" is a test; "ten percent loss"
// is a condition to survive. `LossSettings::Drop` when the number is known in
// advance, `DropNext` when the test knows what it just made the server send.
//
// @tier L11 · shared

#include <engine/net/Conditions.hpp>
#include <engine/net/Transport.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::net {

	// How a link mistreats what crosses it.
	//
	// @since v0.5
	struct LossSettings {
		// Arrival numbers to discard, deliver twice, or deliver behind the
		// arrival after them. Numbers count every arrival at this end from
		// zero, whoever sent it.
		//
		// A held arrival with nothing behind it is released at the next poll
		// that finds nothing waiting, so it is late and never lost.
		//@{
		std::vector<uint64_t> Drop;
		std::vector<uint64_t> Duplicate;
		std::vector<uint64_t> Reorder;
		//@}

		// What happens to datagrams arriving at this end, and to those it sends.
		//@{
		DirectionConditions Inbound;
		DirectionConditions Outbound;
		//@}

		// The clock delays are measured on, in seconds. Empty uses a steady
		// clock; a test passes its own so a delay is a step it controls.
		std::function<double()> Now;

		// The seed every chance is drawn against. Each peer and each direction
		// draws its own numbers from it, and peers are told apart by the order
		// they were first heard of, so the ports of one run do not matter.
		uint32_t Seed = 0;
	};

	// Which end of the link a transport is, for reading a `NetworkProfile`.
	//
	// @since v0.28
	enum class LinkEnd : uint8_t {
		Client,
		Server,
	};

	// The settings that put a profile on one end of a link.
	//
	// **On one end only.** The profile describes both directions, so a client
	// and a server that both apply it make a link twice as bad.
	//
	// @since v0.28
	LossSettings SettingsFor(const NetworkProfile &profile, LinkEnd end, uint32_t seed);

	// What one direction did to the traffic offered to it.
	//
	// @since v0.5
	struct LossStatistics {
		// Datagrams offered: taken from the transport underneath on the way in,
		// or from the caller on the way out.
		uint64_t Arrived = 0;
		uint64_t ArrivedBytes = 0;

		// Datagrams handed on, counting a duplicate twice.
		uint64_t Delivered = 0;
		uint64_t DeliveredBytes = 0;

		// Datagrams lost, for any reason.
		//
		// **Assert this moved.** A case that meant to lose something and lost
		// nothing passes for the wrong reason.
		uint64_t Dropped = 0;

		// Of those, the ones lost in a burst, at a full queue and while the
		// link was interrupted. The rest were nominated or drawn one by one.
		//@{
		uint64_t DroppedInBurst = 0;
		uint64_t DroppedInQueue = 0;
		uint64_t DroppedInterrupted = 0;
		//@}

		// Datagrams delivered a second time.
		uint64_t Duplicated = 0;

		// Datagrams held back and delivered behind a later one.
		uint64_t Reordered = 0;

		// Datagrams that waited before they were handed on.
		uint64_t Delayed = 0;

		// Delayed datagrams the transport underneath then refused, which the
		// sender could not be told.
		uint64_t Refused = 0;

		// Datagrams and bytes waiting now.
		//@{
		uint64_t Waiting = 0;
		uint64_t WaitingBytes = 0;
		//@}
	};

	// A transport that mistreats what crosses it.
	//
	// Owns the transport underneath, because one that borrowed it would let a
	// caller keep a reference that bypasses the conditions, invisibly at the
	// call site that mattered.
	//
	// @since v0.5
	class LossyTransport final : public Transport {
	  public:
		// The most peers whose links are remembered, and the most bytes one
		// direction holds back. Past the first the least recently heard peer
		// starts again; past the second a datagram is lost as at a full queue.
		// Both exist because a stranger can send to an open port.
		//@{
		static constexpr size_t MAXIMUM_LINKS = 4096;
		static constexpr size_t MAXIMUM_WAITING_BYTES = 64 * 1024 * 1024;
		//@}

		// Wraps a transport.
		//
		// @param beneath The real link. Takes ownership; a null one makes every
		//        call answer `Closed`.
		// @param settings What to do to it. The default does nothing, and then
		//        this is the link underneath.
		explicit LossyTransport(std::unique_ptr<Transport> beneath, const LossSettings &settings = {});

		~LossyTransport() override;

		// Sends one datagram, as far as the conditions let it go.
		//
		// @return What the transport underneath answered, or `Ok` for a
		//         datagram that was lost or delayed on the way.
		TransportStatus Send(const Endpoint &to, std::span<const std::byte> datagram) override;

		// Hands the whole batch on while nothing is wrong with the link, and
		// offers them one at a time when something is.
		Handed SendAll(const Endpoint &to, std::span<const std::span<const std::byte>> datagrams) override;

		// Takes the next datagram that survived and is due.
		//
		// Drains past anything lost, so a caller polling until `Empty` sees
		// exactly the surviving traffic. Also sends what was delayed on the way
		// out and is due now.
		//
		// @param[out] datagram Filled with the bytes. Its contents are
		//        unspecified unless the status is `Ok`.
		Inbound Receive(std::vector<std::byte> &datagram) override;

		Endpoint Local() const override;
		bool Open() const override;

		// Closes this end. What had already been sent goes out now, because it
		// had left: a goodbye that was delayed is early and not lost.
		void Close() override;

		// Changes the conditions while the link runs. The numbering goes on, so
		// a change made at the same datagram gives the same run again. What is
		// already on its way arrives when it was going to, or after the longest
		// wait of the new conditions when that is sooner, and still in order.
		//
		// @since v0.28
		void SetConditions(const DirectionConditions &inbound, const DirectionConditions &outbound);

		// `SetConditions` with a profile's two directions, for this end.
		//
		// @since v0.28
		void SetProfile(const NetworkProfile &profile, LinkEnd end);

		// Loses everything in both directions for this long from now, whatever
		// the conditions say.
		//
		// @since v0.28
		void Interrupt(double seconds);

		// Loses, repeats or holds back the next arrivals, whatever their numbers
		// turn out to be. Adds to whatever is already armed.
		//
		// **The form most cases want.** A test knows it has just made the server
		// publish a creation; it does not know that the creation will be the
		// ninth thing to reach the client.
		//@{
		void DropNext(size_t datagrams);
		void DuplicateNext(size_t datagrams);
		void ReorderNext(size_t datagrams);
		//@}

		// Loses the arrival with this number, counting from zero.
		void DropAt(uint64_t number);

		// Datagrams taken from the transport underneath so far, which is the
		// number the next arrival will have.
		uint64_t Arrived() const {
			return In.Counters.Arrived;
		}

		// What happened to the traffic that arrived here.
		const LossStatistics &Stats() const {
			return In.Counters;
		}

		// What happened to the traffic sent from here.
		//
		// @since v0.28
		const LossStatistics &OutboundStats() const {
			return Out.Counters;
		}

	  private:
		// One datagram on its way, and the peer it is from or for.
		struct Waiting {
			Endpoint Peer;
			std::vector<std::byte> Bytes;
			double DueSeconds = 0.0;
			// Breaks ties, so equal delays keep their order.
			uint64_t Order = 0;
		};

		// One direction, over every peer.
		struct Lane {
			LossStatistics Counters;
			// Not due yet, a heap with the earliest first.
			std::vector<Waiting> Pending;
			// Held behind the next datagram of the same peer, in the order held.
			// `DueSeconds` is the earliest it may go.
			std::vector<Waiting> Held;
			uint64_t NextOrder = 0;
			// Whether this direction's conditions change anything.
			bool Active = false;

			bool Idle() const {
				return Pending.empty() && Held.empty();
			}
		};

		// One peer's link.
		struct PeerLink {
			LinkConditioner Inbound;
			LinkConditioner Outbound;
			// When the last datagram each way arrives. The next comes no sooner.
			double InboundDue = 0.0;
			double OutboundDue = 0.0;
			uint64_t UsedAt = 0;
		};

		double Clock() const;
		// Brings what waits forward to `latestSeconds`, in the order it has.
		static void Hasten(Lane &lane, double latestSeconds);
		bool Interrupted(double nowSeconds);
		PeerLink &LinkTo(const Endpoint &peer);
		// Holds `fate` against one datagram: loses it, queues its copies, or
		// answers that it goes straight on.
		bool PassesNow(
			Lane &lane,
			const Endpoint &peer,
			std::span<const std::byte> bytes,
			const DatagramFate &fate,
			double nowSeconds,
			double &latestDue
		);
		void SendDue(double nowSeconds);

		static void CountLoss(Lane &lane, LossCause cause);
		static void
		Queue(Lane &lane, const Endpoint &peer, std::span<const std::byte> bytes, double dueSeconds);
		// Queues what is held for one peer behind a datagram due at `after`, or
		// everything held when there is nothing behind it to wait for.
		static void Overtake(Lane &lane, const Endpoint &peer, double after);
		static void ReleaseHeld(Lane &lane);
		static bool TakeDue(Lane &lane, double nowSeconds, Waiting &out);

		std::unique_ptr<Transport> Inner;
		LossSettings Settings_;
		Lane In;
		Lane Out;
		std::map<Endpoint, PeerLink> Links;
		uint64_t LinksOpened = 0;
		uint64_t LinkUses = 0;
		// Set by `Interrupt` and cleared by the first datagram after it is over.
		std::optional<double> InterruptedUntil;

		// Arrivals to mistreat whatever their number. Counted down rather than
		// turned into numbers at the call, because the number the next arrival
		// will have is not the one it still has once something is dropped.
		size_t Arming = 0;
		size_t DuplicateArming = 0;
		size_t ReorderArming = 0;

		// Whether Close has already reported the counters.
		bool Reported = false;
	};
}

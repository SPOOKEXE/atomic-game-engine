#include <engine/core/Log.hpp>
#include <engine/core/Random.hpp>
#include <engine/net/LossyTransport.hpp>

#include <algorithm>
#include <chrono>
#include <limits>
#include <utility>

// `LinkConditioner` decides what happens to a datagram and this carries it out.
// The two loops worth reading twice are in `Receive`: a caller polls until
// `Empty`, so a datagram that was lost must not end its drain, and neither must
// one that is only late.

namespace engine::net {

	namespace {
		// Keeps a peer's two directions, and one peer from the next, on
		// different draws of one seed. The first peer's inbound draws are the
		// seed's own, so a seed written in a suite keeps its meaning.
		constexpr uint32_t OUTBOUND_SALT = 0x9B05688Cu;
		constexpr uint32_t PEER_SALT = 0x1F83D9ABu;

		// Orders a heap with the earliest due first, and first come first out
		// between equals.
		constexpr auto LATER = [](const auto &left, const auto &right) {
			return left.DueSeconds != right.DueSeconds ? left.DueSeconds > right.DueSeconds
													   : left.Order > right.Order;
		};

		bool Nominated(const std::vector<uint64_t> &numbers, uint64_t number) {
			return std::ranges::find(numbers, number) != numbers.end();
		}

		// Spends one armed count.
		bool Spend(size_t &armed) {
			if (armed == 0) return false;
			armed--;
			return true;
		}
	}

	LossSettings SettingsFor(const NetworkProfile &profile, LinkEnd end, uint32_t seed) {
		LossSettings settings;
		settings.Inbound = end == LinkEnd::Client ? profile.Down : profile.Up;
		settings.Outbound = end == LinkEnd::Client ? profile.Up : profile.Down;
		settings.Seed = seed;
		return settings;
	}

	LossyTransport::LossyTransport(std::unique_ptr<Transport> beneath, const LossSettings &settings)
		: Inner(std::move(beneath)), Settings_(settings) {
		In.Active = Settings_.Inbound.Active();
		Out.Active = Settings_.Outbound.Active();
	}

	LossyTransport::~LossyTransport() {
		Close();
	}

	double LossyTransport::Clock() const {
		if (Settings_.Now) return Settings_.Now();
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	bool LossyTransport::Interrupted(double nowSeconds) {
		if (InterruptedUntil && nowSeconds >= *InterruptedUntil) InterruptedUntil.reset();
		return InterruptedUntil.has_value();
	}

	LossyTransport::PeerLink &LossyTransport::LinkTo(const Endpoint &peer) {
		auto found = Links.find(peer);
		if (found == Links.end()) {
			if (Links.size() >= MAXIMUM_LINKS) {
				Links.erase(std::ranges::min_element(Links, {}, [](const auto &entry) {
					return entry.second.UsedAt;
				}));
			}
			const auto ordinal = static_cast<uint32_t>(LinksOpened++);
			const uint32_t seed =
				ordinal == 0 ? Settings_.Seed : core::Random::Bits(ordinal, Settings_.Seed ^ PEER_SALT);
			found = Links
						.emplace(
							peer,
							PeerLink{
								LinkConditioner(Settings_.Inbound, seed),
								LinkConditioner(Settings_.Outbound, seed ^ OUTBOUND_SALT),
								0,
							}
						)
						.first;
		}
		found->second.UsedAt = ++LinkUses;
		return found->second;
	}

	void LossyTransport::CountLoss(Lane &lane, LossCause cause) {
		lane.Counters.Dropped++;
		switch (cause) {
		case LossCause::Burst:
			lane.Counters.DroppedInBurst++;
			break;
		case LossCause::Queue:
			lane.Counters.DroppedInQueue++;
			break;
		case LossCause::Interrupted:
			lane.Counters.DroppedInterrupted++;
			break;
		case LossCause::None:
		case LossCause::Chance:
			break;
		}
	}

	void LossyTransport::Queue(
		Lane &lane, const Endpoint &peer, std::span<const std::byte> bytes, double dueSeconds
	) {
		if (lane.Counters.WaitingBytes + bytes.size() > MAXIMUM_WAITING_BYTES) {
			CountLoss(lane, LossCause::Queue);
			return;
		}
		lane.Pending.push_back({peer, {bytes.begin(), bytes.end()}, dueSeconds, lane.NextOrder++});
		std::ranges::push_heap(lane.Pending, LATER);
		lane.Counters.Waiting++;
		lane.Counters.WaitingBytes += bytes.size();
	}

	void LossyTransport::Overtake(Lane &lane, const Endpoint &peer, double after) {
		const auto held = std::ranges::find(lane.Held, peer, &Waiting::Peer);
		if (held == lane.Held.end()) return;
		held->DueSeconds = std::max(held->DueSeconds, after);
		held->Order = lane.NextOrder++;
		lane.Pending.push_back(std::move(*held));
		std::ranges::push_heap(lane.Pending, LATER);
		lane.Held.erase(held);
	}

	void LossyTransport::ReleaseHeld(Lane &lane) {
		for (Waiting &held : lane.Held) {
			held.Order = lane.NextOrder++;
			lane.Pending.push_back(std::move(held));
			std::ranges::push_heap(lane.Pending, LATER);
		}
		lane.Held.clear();
	}

	void LossyTransport::Hasten(Lane &lane, double latestSeconds) {
		for (std::vector<Waiting> *waiting : {&lane.Pending, &lane.Held})
			for (Waiting &datagram : *waiting)
				datagram.DueSeconds = std::min(datagram.DueSeconds, latestSeconds);
		// Those due at the same moment now go by their order.
		std::ranges::make_heap(lane.Pending, LATER);
	}

	bool LossyTransport::TakeDue(Lane &lane, double nowSeconds, Waiting &out) {
		if (lane.Pending.empty() || lane.Pending.front().DueSeconds > nowSeconds) return false;
		std::ranges::pop_heap(lane.Pending, LATER);
		out = std::move(lane.Pending.back());
		lane.Pending.pop_back();
		lane.Counters.Waiting--;
		lane.Counters.WaitingBytes -= out.Bytes.size();
		return true;
	}

	bool LossyTransport::PassesNow(
		Lane &lane,
		const Endpoint &peer,
		std::span<const std::byte> bytes,
		const DatagramFate &fate,
		double nowSeconds,
		double &latestDue
	) {
		if (fate.Lost != LossCause::None) {
			CountLoss(lane, fate.Lost);
			return false;
		}

		// Behind everything already on its way: a wait on a path is a queue, and
		// only `ReorderChance` lets one past another.
		const double due = std::max(nowSeconds + fate.DelaySeconds, latestDue);
		const bool holding = std::ranges::find(lane.Held, peer, &Waiting::Peer) != lane.Held.end();
		if (fate.Reorder && !holding) {
			lane.Held.push_back({peer, {bytes.begin(), bytes.end()}, due, 0});
			lane.Counters.Reordered++;
			lane.Counters.Waiting++;
			lane.Counters.WaitingBytes += bytes.size();
			return false;
		}

		latestDue = due;
		const bool delayed = due > nowSeconds;
		if (delayed) {
			Queue(lane, peer, bytes, due);
			lane.Counters.Delayed++;
		}
		if (fate.Duplicate) {
			// With no delay this is back to back, which is what a resend looks
			// like when the acknowledgement was the datagram that got lost.
			Queue(lane, peer, bytes, nowSeconds + fate.DuplicateDelaySeconds);
			lane.Counters.Duplicated++;
		}
		if (holding) Overtake(lane, peer, due);
		return !delayed;
	}

	void LossyTransport::SendDue(double nowSeconds) {
		Waiting next;
		while (TakeDue(Out, nowSeconds, next)) {
			if (Inner->Send(next.Peer, next.Bytes) == TransportStatus::Ok) {
				Out.Counters.Delivered++;
				Out.Counters.DeliveredBytes += next.Bytes.size();
			} else {
				Out.Counters.Refused++;
			}
		}
	}

	TransportStatus LossyTransport::Send(const Endpoint &to, std::span<const std::byte> datagram) {
		if (Inner == nullptr) return TransportStatus::Closed;

		Out.Counters.Arrived++;
		Out.Counters.ArrivedBytes += datagram.size();
		// What the sender got wrong is still the transport's to say, and it is
		// the same answer whether or not the datagram would have been delayed.
		const bool sendable = Inner->Open() && to.IsValid() && datagram.size() <= MAXIMUM_DATAGRAM_BYTES;
		const bool conditioned = sendable && (Out.Active || !Out.Idle() || InterruptedUntil);
		const double now = conditioned ? Clock() : 0.0;
		if (conditioned) {
			SendDue(now);
			DatagramFate fate;
			double unordered = 0.0;
			PeerLink *link = Out.Active ? &LinkTo(to) : nullptr;
			if (link != nullptr) fate = link->Outbound.Offer(datagram.size(), now);
			if (Interrupted(now)) fate.Lost = LossCause::Interrupted;
			double &latestDue = link != nullptr ? link->OutboundDue : unordered;
			if (!PassesNow(Out, to, datagram, fate, now, latestDue)) return TransportStatus::Ok;
		}

		const TransportStatus status = Inner->Send(to, datagram);
		if (status == TransportStatus::Ok) {
			Out.Counters.Delivered++;
			Out.Counters.DeliveredBytes += datagram.size();
		}
		// A duplicate of this one, or the one it overtook.
		if (conditioned) SendDue(now);
		return status;
	}

	Transport::Handed
	LossyTransport::SendAll(const Endpoint &to, std::span<const std::span<const std::byte>> datagrams) {
		if (Inner == nullptr || Out.Active || !Out.Idle() || InterruptedUntil)
			return Transport::SendAll(to, datagrams);

		const Handed handed = Inner->SendAll(to, datagrams);
		// The one that was refused was offered as well, as `Send` counts it.
		const size_t offered = std::min(handed.Count + 1, datagrams.size());
		for (size_t index = 0; index < offered; index++) {
			Out.Counters.Arrived++;
			Out.Counters.ArrivedBytes += datagrams[index].size();
			if (index == handed.Count) break;
			Out.Counters.Delivered++;
			Out.Counters.DeliveredBytes += datagrams[index].size();
		}
		return handed;
	}

	LossyTransport::Inbound LossyTransport::Receive(std::vector<std::byte> &datagram) {
		if (Inner == nullptr) return {TransportStatus::Closed, {}};

		const bool conditioned = In.Active || InterruptedUntil;
		const double now = conditioned || !In.Idle() || !Out.Idle() ? Clock() : 0.0;
		if (!Out.Idle()) {
			// A poll is the owner's tick turning over, so nothing more is coming
			// behind what was held on the way out.
			ReleaseHeld(Out);
			SendDue(now);
		}

		const auto hand = [this, &datagram](const Endpoint &from) {
			In.Counters.Delivered++;
			In.Counters.DeliveredBytes += datagram.size();
			return Inbound{TransportStatus::Ok, from};
		};

		while (true) {
			Waiting next;
			if (TakeDue(In, now, next)) {
				datagram = std::move(next.Bytes);
				return hand(next.Peer);
			}

			// Straight into the caller's buffer, so a link that does nothing
			// costs no copy the transport underneath was not already making.
			const Inbound inbound = Inner->Receive(datagram);
			if (inbound.Status != TransportStatus::Ok) {
				if (!In.Held.empty()) {
					ReleaseHeld(In);
					continue;
				}
				// `Empty` even while some are pending. The next poll that is due
				// has them.
				return inbound;
			}

			const uint64_t number = In.Counters.Arrived++;
			In.Counters.ArrivedBytes += datagram.size();
			DatagramFate fate;
			double unordered = 0.0;
			PeerLink *link = In.Active ? &LinkTo(inbound.From) : nullptr;
			if (link != nullptr) fate = link->Inbound.Offer(datagram.size(), now);
			if (Interrupted(now)) fate.Lost = LossCause::Interrupted;
			if (Spend(Arming) || Nominated(Settings_.Drop, number)) fate.Lost = LossCause::Chance;
			if (fate.Lost == LossCause::None) {
				fate.Reorder = Spend(ReorderArming) || Nominated(Settings_.Reorder, number) || fate.Reorder;
				if (!fate.Reorder) {
					fate.Duplicate =
						Spend(DuplicateArming) || Nominated(Settings_.Duplicate, number) || fate.Duplicate;
				}
			}
			double &latestDue = link != nullptr ? link->InboundDue : unordered;
			if (PassesNow(In, inbound.From, datagram, fate, now, latestDue)) return hand(inbound.From);
		}
	}

	Endpoint LossyTransport::Local() const {
		return Inner == nullptr ? Endpoint{} : Inner->Local();
	}

	bool LossyTransport::Open() const {
		return Inner != nullptr && Inner->Open();
	}

	void LossyTransport::Close() {
		if (Inner != nullptr && Inner->Open() && !Out.Idle()) {
			ReleaseHeld(Out);
			SendDue(std::numeric_limits<double>::infinity());
		}

		// A run under conditions reports what they did once, so it can show that
		// its losses and delays really happened. Nominated drops stay quiet;
		// their suites assert the counters.
		if ((In.Active || Out.Active) && !Reported) {
			Reported = true;
			const auto report = [](const char *direction, const LossStatistics &counters) {
				if (counters.Arrived == 0) return;
				ENGINE_INFO(
					"impaired link closed, {}: arrived={} delivered={} dropped={} (burst={} queue={} "
					"interrupted={}) duplicated={} reordered={} delayed={}",
					direction,
					counters.Arrived,
					counters.Delivered,
					counters.Dropped,
					counters.DroppedInBurst,
					counters.DroppedInQueue,
					counters.DroppedInterrupted,
					counters.Duplicated,
					counters.Reordered,
					counters.Delayed
				);
			};
			report("in", In.Counters);
			report("out", Out.Counters);
		}

		// What had not arrived never will, matching what a closed transport
		// underneath does with its own queue.
		In.Pending.clear();
		In.Held.clear();
		In.Counters.Waiting = 0;
		In.Counters.WaitingBytes = 0;
		if (Inner != nullptr) Inner->Close();
	}

	void
	LossyTransport::SetConditions(const DirectionConditions &inbound, const DirectionConditions &outbound) {
		Settings_.Inbound = inbound;
		Settings_.Outbound = outbound;
		In.Active = inbound.Active();
		Out.Active = outbound.Active();
		// Nothing passes what is ahead of it, so what a very slow link was to
		// deliver in hours would hold up everything sent after the change.
		const double now = Clock();
		const double inboundLatest = now + inbound.LongestWaitSeconds();
		const double outboundLatest = now + outbound.LongestWaitSeconds();
		Hasten(In, inboundLatest);
		Hasten(Out, outboundLatest);
		for (auto &[peer, link] : Links) {
			link.Inbound.SetConditions(inbound, now);
			link.Outbound.SetConditions(outbound, now);
			link.InboundDue = std::min(link.InboundDue, inboundLatest);
			link.OutboundDue = std::min(link.OutboundDue, outboundLatest);
		}
	}

	void LossyTransport::SetProfile(const NetworkProfile &profile, LinkEnd end) {
		const LossSettings settings = SettingsFor(profile, end, Settings_.Seed);
		SetConditions(settings.Inbound, settings.Outbound);
	}

	void LossyTransport::Interrupt(double seconds) {
		InterruptedUntil = Clock() + std::max(seconds, 0.0);
	}

	void LossyTransport::DropNext(size_t datagrams) {
		Arming += datagrams;
	}

	void LossyTransport::DuplicateNext(size_t datagrams) {
		DuplicateArming += datagrams;
	}

	void LossyTransport::ReorderNext(size_t datagrams) {
		ReorderArming += datagrams;
	}

	void LossyTransport::DropAt(uint64_t number) {
		Settings_.Drop.push_back(number);
	}
}

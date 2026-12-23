#include <engine/core/Log.hpp>
#include <engine/net/quic/Tls.hpp>

#include <studio/PlayWire.hpp>
#include <utility>

namespace studio {

	using engine::replication::QuicSession;

	PlayWire::PlayWire(const engine::net::NetworkSetup &network, uint32_t seed) {
		auto ends = engine::net::MakeLoopbackTransport(2);
		AuthorityEnd = std::move(ends[0]);
		engine::net::LossSettings conditions =
			engine::net::SettingsFor(network.Profile, engine::net::LinkEnd::Client, network.Seed ^ seed);
		conditions.Now = [this] { return Now; };
		ClientEnd = std::make_unique<engine::net::LossyTransport>(std::move(ends[1]), conditions);

		// **No idle timeout.** The two halves are one process, so neither can
		// vanish, and an author who breaks the link for a minute wants to see it
		// come back. Losing a session and joining again is the real client's.
		engine::replication::QuicSessionSettings joining;
		joining.Connection.IdleTimeoutMilliseconds = 0;
		// Both ends are this object, so there is nobody else to tell apart.
		joining.Connection.Tls.PinIdentity = false;
		// Room for the largest push a script may make, with its frame. One that
		// never fits would hold up everything behind it.
		joining.BytesPerTick = 128 * 1024;
		joining.Connection.ScheduleSeed = network.Seed ^ seed;
		Accepting = joining;
		Accepting.Connection.ScheduleSeed++;
		if (engine::net::quic::DrawIdentitySeed(Accepting.Connection.Tls.Seed))
			Accepting.Connection.Tls.HasSeed = true;

		ClientSide = QuicSession::Connect(*ClientEnd, AuthorityEnd->Local(), Now, joining);
		if (ClientSide == nullptr) ENGINE_ERROR("play: the simulated network could not open a session");
	}

	PlayWire::~PlayWire() = default;

	void PlayWire::SetProfile(const engine::net::NetworkProfile &profile) {
		ClientEnd->SetProfile(profile, engine::net::LinkEnd::Client);
	}

	void PlayWire::Interrupt(double seconds) {
		ClientEnd->Interrupt(seconds);
	}

	void PlayWire::Advance(double seconds) {
		Now += seconds;
		if (AuthoritySide) AuthoritySide->Advance(Now);
		if (ClientSide) ClientSide->Advance(Now);
		Exchange();
	}

	void PlayWire::Up(std::span<const std::byte> message) {
		QueuedUp.emplace_back(message.begin(), message.end());
	}

	void PlayWire::Down(std::span<const std::byte> message) {
		QueuedDown.emplace_back(message.begin(), message.end());
	}

	bool PlayWire::Offer(std::span<const std::byte> message) {
		return AuthoritySide != nullptr && AuthoritySide->Send(message, Now);
	}

	size_t PlayWire::DroppedAtFlush() const {
		return AuthoritySide ? AuthoritySide->DroppedAtFlush() : 0;
	}

	void PlayWire::SendQueued(std::deque<Message> &queue, QuicSession *through, double nowSeconds) {
		if (through == nullptr) return;
		while (!queue.empty() && through->Send(queue.front(), nowSeconds))
			queue.pop_front();
		(void)through->Flush(nowSeconds);
	}

	void PlayWire::ReceiveAtAuthority() {
		while (true) {
			const auto inbound = AuthorityEnd->Receive(Datagram);
			if (inbound.Status != engine::net::TransportStatus::Ok) break;
			if (AuthoritySide == nullptr) {
				AuthoritySide = QuicSession::Accept(*AuthorityEnd, inbound.From, Datagram, Now, Accepting);
				continue;
			}
			(void)AuthoritySide->Receive(Datagram, Now);
		}
		if (AuthoritySide == nullptr) return;
		for (const Message &message : AuthoritySide->Inbound())
			AtAuthority.push_back(message);
		AuthoritySide->ClearInbound();
	}

	void PlayWire::ReceiveAtClient() {
		while (ClientEnd->Receive(Datagram).Status == engine::net::TransportStatus::Ok)
			if (ClientSide) (void)ClientSide->Receive(Datagram, Now);
		if (ClientSide == nullptr) return;
		for (const Message &message : ClientSide->Inbound())
			AtClient.push_back(message);
		ClientSide->ClearInbound();
	}

	void PlayWire::Exchange() {
		SendQueued(QueuedUp, ClientSide.get(), Now);
		ReceiveAtAuthority();
		SendQueued(QueuedDown, AuthoritySide.get(), Now);
		ReceiveAtClient();
	}

	std::vector<PlayWire::Message> PlayWire::TakeAtAuthority() {
		return std::exchange(AtAuthority, {});
	}

	std::vector<PlayWire::Message> PlayWire::TakeAtClient() {
		return std::exchange(AtClient, {});
	}

	size_t PlayWire::AllowanceBytes() const {
		return AuthoritySide ? AuthoritySide->SendAllowanceBytes() : 0;
	}

	size_t PlayWire::JoinAllowanceBytes() const {
		return AuthoritySide ? AuthoritySide->JoinAllowanceBytes() : 0;
	}

	double PlayWire::RoundTripSeconds() const {
		return ClientSide ? static_cast<double>(ClientSide->RoundTripMilliseconds()) / 1000.0 : 0.0;
	}

	engine::replication::LinkSample PlayWire::Sample() const {
		engine::replication::LinkSample sample;
		if (ClientSide) sample.Link = ClientSide->LinkStats();
		sample.Arriving = ClientEnd->Stats();
		sample.Leaving = ClientEnd->OutboundStats();
		return sample;
	}
}

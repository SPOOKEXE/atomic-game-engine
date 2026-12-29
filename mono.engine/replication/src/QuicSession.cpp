#include <engine/core/Profiling.hpp>
#include <engine/replication/QuicSession.hpp>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace engine::replication {

	namespace {
		// The exporter label the identity binding is derived under.
		//
		// **The version is inside the string**, for the reason
		// `net/src/Handshake.cpp` puts it inside its salt: a v2 binding is a
		// different label and therefore a different value, so a v1 peer and a v2
		// peer fail to agree rather than half-agreeing.
		constexpr std::string_view BINDING_LABEL = "atomic-replication-identity-v1";

		// The most delay a caller can ask for. One minute, so a mistaken property
		// cannot retain an unbounded queue - `Session::SetSimulatedLatency`'s
		// cap, kept the same so the two wires behave the same under it.
		constexpr double MAXIMUM_LATENCY_SECONDS = 60.0;

		// How much of a join may wait on the stream of a path whose window is
		// still small: about one tick's offer.
		constexpr uint64_t MINIMUM_BULK_BACKLOG = 64 * 1024;

		// Input is repeated only while no more than this is in flight. BBR measures
		// the round trip every five seconds, and for a fifth of a second it lets
		// only a small window be in flight, four packets at the least. With more
		// than that sent already, the inputs themselves would wait.
		constexpr uint64_t REPEATS_IN_FLIGHT = 4 * net::Transport::MAXIMUM_DATAGRAM_BYTES;

		// What a repeat leaves free of the window as it is now. Without it the
		// repeats fill a small window, and the next tick's input waits.
		constexpr uint64_t ROOM_FOR_INPUTS = net::Transport::MAXIMUM_DATAGRAM_BYTES;
	}

	QuicRoute QuicRouteFor(MessageKind kind) {
		// `docs/CODE_ARCH.md` §10's table, read literally. A stream each for the
		// things whose loss is visible as an absence, and datagrams for the one
		// whose loss is covered by the next one arriving.
		switch (kind) {
		case MessageKind::Schemas:
		case MessageKind::SnapshotChunk:
			// **The one that pays for the whole exercise.** A join snapshot is
			// megabytes and it must not stall a door opening.
			return {0, true};
		case MessageKind::Structure:
			return {1, true};
		case MessageKind::Input:
			return {2, true};
		case MessageKind::Applied:
			return {3, true};
		case MessageKind::Identify:
		case MessageKind::User:
			// Together, because streams are not ordered against each other and
			// what a client says has to be read after the proof of who it is.
			return {4, true};

		case MessageKind::Delta:
			return {8, false};
		case MessageKind::GroupSignatures:
			return {9, false};
		case MessageKind::Disputed:
			return {10, false};
		case MessageKind::InputsAgain:
			// Not beside `Input`: a stream would keep it behind the very loss
			// it is there to fill.
			return {11, false};
		}
		return {1, true};
	}

	namespace {
		// A join snapshot is the one bulk channel. Marking it lets control
		// messages - input, acknowledgements, user and portal messages - go out
		// ahead of deltas while the snapshot takes turns with them.
		net::quic::ConnectionSettings ConnectionSettingsOf(const QuicSessionSettings &settings) {
			net::quic::ConnectionSettings connection = settings.Connection;
			// The handshake ends between two versions of `PROTOCOL_VERSION`. Past it
			// each end would drop every message of the other one, and say nothing.
			connection.Tls.Protocol += '.' + std::to_string(PROTOCOL_VERSION);
			connection.BulkChannels = static_cast<uint16_t>(
				connection.BulkChannels | (1u << QuicRouteFor(MessageKind::SnapshotChunk).Channel)
			);
			return connection;
		}
	}

	QuicSession::QuicSession(
		std::unique_ptr<net::quic::Connection> connection, const QuicSessionSettings &settings
	)
		: Connection_(std::move(connection)), Settings(settings), Remaining(settings.BytesPerTick) {
		SetSimulatedLatency(settings.SimulatedLatencyMilliseconds);
	}

	QuicSession::~QuicSession() = default;

	std::unique_ptr<QuicSession> QuicSession::Connect(
		net::Transport &transport,
		const net::Endpoint &peer,
		double nowSeconds,
		const QuicSessionSettings &settings
	) {
		std::unique_ptr<net::quic::Connection> connection =
			net::quic::Connection::Connect(transport, peer, nowSeconds, ConnectionSettingsOf(settings));
		if (connection == nullptr) {
			return nullptr;
		}
		return std::unique_ptr<QuicSession>(new QuicSession(std::move(connection), settings));
	}

	std::unique_ptr<QuicSession> QuicSession::Accept(
		net::Transport &transport,
		const net::Endpoint &peer,
		std::span<const std::byte> datagram,
		double nowSeconds,
		const QuicSessionSettings &settings,
		const std::optional<net::quic::RetryAnswer> &retried
	) {
		std::unique_ptr<net::quic::Connection> connection = net::quic::Connection::Accept(
			transport, peer, datagram, nowSeconds, ConnectionSettingsOf(settings), retried
		);
		if (connection == nullptr) {
			return nullptr;
		}
		return std::unique_ptr<QuicSession>(new QuicSession(std::move(connection), settings));
	}

	const net::Endpoint &QuicSession::Peer() const {
		return Connection_->Peer();
	}

	bool QuicSession::Send(std::span<const std::byte> message, double nowSeconds) {
		ENGINE_PROFILE_CAT("QuicSession::Send", core::ProfileCategory::Network);

		if (!Carrying()) {
			return false;
		}

		// **The ceiling is enforced here, not above.** A limiter in userland runs
		// after the payload has been built, which is the half that costs, and
		// `net/AGENTS.md` says so about `Link::Reserve` for the same reason.
		const std::optional<MessageKind> kind = PeekMessageKind(message);
		const bool join = kind == MessageKind::SnapshotChunk;
		const auto size = join ? 0u : static_cast<uint32_t>(std::min<size_t>(message.size(), Remaining + 1));
		if (size > Remaining) {
			return false;
		}

		if (!kind.has_value()) {
			// A message this module cannot name is one it cannot route, and
			// guessing a channel would put it on a stream whose ordering means
			// something else. Refused at the call site that made it.
			return false;
		}
		const QuicRoute route = QuicRouteFor(*kind);

		// A join offers more per tick than a slow path carries. What the path
		// has not taken stays with the authority, which offers it again, rather
		// than in a stream queue that outgrows the link.
		if (join && JoinAllowanceBytes() == 0) return false;

		if (SimulatedLatencySeconds > 0.0) {
			// Held before the connection rather than after it. See the note on
			// `Waiting` in the header: a packet framed now and released later
			// carries an acknowledgement that has gone stale.
			Waiting.push_back({nowSeconds + SimulatedLatencySeconds, {message.begin(), message.end()}});
			Remaining -= size;
			return true;
		}

		// **An acknowledgement goes at once as a datagram, and the stream repeats
		// the newest once the one before it is through.** Each one covers all before it, so a lost one is
		// answered by the next. On the stream alone a lost one holds back all
		// that follow it, and on a link that loses a quarter the server heard
		// nothing for seconds and sent the whole world again.
		if (*kind == MessageKind::Applied &&
			Connection_->SendUnreliable(route.Channel, message, nowSeconds)) {
			LatestApplied.assign(message.begin(), message.end());
			StateApplied(nowSeconds);
			Remaining -= size;
			return true;
		}

		if (*kind == MessageKind::InputsAgain) {
			const net::quic::Connection::Statistics link = Connection_->Stats();
			const uint64_t flight = link.BytesInFlight + message.size();
			if (flight > REPEATS_IN_FLIGHT || flight + ROOM_FOR_INPUTS > link.CongestionWindow) return false;
		}

		const bool taken = route.Reliable ? Connection_->Send(route.Channel, message, nowSeconds)
										  : Connection_->SendUnreliable(route.Channel, message, nowSeconds);
		if (taken) {
			Remaining -= size;
		}
		return taken;
	}

	void QuicSession::StateApplied(double nowSeconds) {
		const uint8_t channel = QuicRouteFor(MessageKind::Applied).Channel;
		if (LatestApplied.empty() || Connection_->QueuedBytes(channel) != 0) return;
		if (Connection_->Send(channel, LatestApplied, nowSeconds)) LatestApplied.clear();
	}

	size_t QuicSession::Flush(double nowSeconds) {
		ENGINE_PROFILE_CAT("QuicSession::Flush", core::ProfileCategory::Network);
		Write(nowSeconds);
		return SendWritten(nowSeconds);
	}

	void QuicSession::Write(double nowSeconds) {
		StateApplied(nowSeconds);

		while (!Waiting.empty() && Waiting.front().ReadyAtSeconds <= nowSeconds) {
			const Delayed &next = Waiting.front();
			const std::optional<MessageKind> held = PeekMessageKind(next.Bytes);
			const QuicRoute route = QuicRouteFor(held.value_or(MessageKind::Structure));
			if (route.Reliable) {
				Connection_->Send(route.Channel, next.Bytes, nowSeconds);
			} else {
				Connection_->SendUnreliable(route.Channel, next.Bytes, nowSeconds);
			}
			Waiting.pop_front();
		}

		Connection_->Write(nowSeconds);
	}

	size_t QuicSession::SendWritten(double) {
		return Connection_->SendWritten();
	}

	size_t QuicSession::DroppedAtFlush() const {
		// What a simulated delay held back is not what was sent last.
		return SimulatedLatencySeconds > 0.0 ? 0 : Connection_->DroppedAtFlush();
	}

	bool QuicSession::Receive(std::span<const std::byte> datagram, double nowSeconds) {
		const bool taken = Connection_->Receive(datagram, nowSeconds);
		Take();
		return taken;
	}

	void QuicSession::Take() {
		Connection_->TakeInbound(Arrived);
	}

	void QuicSession::ClearInbound() {
		Arrived.clear();
	}

	void QuicSession::Advance(double nowSeconds) {
		// **Reset at the barrier with everything else per-tick.** Resetting
		// anywhere else lets a connection spend two ticks' worth inside one -
		// `net/AGENTS.md` on budgets, which survives the change of transport
		// because it was never a fact about the framing.
		Remaining = Settings.BytesPerTick;

		// The transport's own timers are driven off the tick rather than off a
		// thread, so a session that is not otherwise sending still has to be
		// turned over or nothing retransmits and nothing times out.
		(void)Flush(nowSeconds);
		Take();
	}

	bool QuicSession::Carrying() const {
		return Connection_->State() == net::quic::ConnectionState::Established;
	}

	bool QuicSession::Live() const {
		return Connection_->State() != net::quic::ConnectionState::Closed;
	}

	void QuicSession::Disconnect(double nowSeconds) {
		Connection_->Close(nowSeconds);
	}

	float QuicSession::RoundTripMilliseconds() const {
		return static_cast<float>(Connection_->Stats().RoundTripMilliseconds);
	}

	net::ConnectionStats QuicSession::LinkStats() const {
		const net::quic::Connection::Statistics stats = Connection_->Stats();
		net::ConnectionStats out;
		out.BytesSent = stats.BytesSent;
		out.BytesReceived = stats.BytesReceived;
		out.PacketsSent = stats.Sent;
		out.PacketsReceived = stats.Received;
		out.PacketsRefused = stats.Refused;
		// What ngtcp2 gives up on is what this end sent. It cannot see what never
		// arrived from the far side, so `PacketsLost` stays zero.
		out.SendsLost = stats.PacketsLost;
		// A number somebody configured being enforced. The path refusing is
		// `SendsOverAllowance`, and the two want different answers.
		out.SendsOverBudget = stats.DatagramsRefused;
		out.SendAllowanceBytes = static_cast<uint32_t>(SendAllowanceBytes());
		out.RoundTripMilliseconds = static_cast<float>(stats.RoundTripMilliseconds);
		out.RoundTripVarianceMilliseconds = static_cast<float>(stats.RoundTripVarianceMilliseconds);
		if (stats.LeastRoundTripMilliseconds > 0.0)
			out.QueueMilliseconds =
				static_cast<float>(stats.RoundTripMilliseconds - stats.LeastRoundTripMilliseconds);
		return out;
	}

	size_t QuicSession::SendAllowanceBytes() const {
		// The smaller of what the operator will pay for and what the path will
		// take. Reporting only the first would have an authority build a tick's
		// worth of world for a link that cannot carry it; reporting only the
		// second would ignore the ceiling that exists precisely because a path's
		// capacity is not the question a bill is a function of.
		const uint64_t window = Connection_->Stats().CongestionWindow;
		const auto ceiling = static_cast<uint64_t>(Remaining);
		if (window == 0) {
			return static_cast<size_t>(ceiling);
		}
		return static_cast<size_t>(std::min(ceiling, window));
	}

	size_t QuicSession::JoinAllowanceBytes() const {
		const uint64_t backlog =
			std::max<uint64_t>(Connection_->Stats().CongestionWindow * 2, MINIMUM_BULK_BACKLOG);
		const uint64_t queued = Connection_->QueuedBytes(QuicRouteFor(MessageKind::SnapshotChunk).Channel);
		return queued >= backlog ? 0 : static_cast<size_t>(backlog - queued);
	}

	void QuicSession::SetSimulatedLatency(double milliseconds) {
		if (!std::isfinite(milliseconds) || milliseconds < 0.0) {
			SimulatedLatencySeconds = 0.0;
			return;
		}
		SimulatedLatencySeconds = std::min(milliseconds / 1000.0, MAXIMUM_LATENCY_SECONDS);
	}

	double QuicSession::SimulatedLatency() const {
		return SimulatedLatencySeconds * 1000.0;
	}

	bool QuicSession::Binding(std::span<std::byte> out) const {
		return Connection_->Export(BINDING_LABEL, out);
	}

	bool QuicSession::Refused() const {
		return Connection_->Refused();
	}

	bool QuicSession::OtherVersion() const {
		return Connection_->OtherProtocol();
	}

	std::string_view QuicSession::PeerVersion() const {
		const std::string_view name = Connection_->PeerProtocol();
		const size_t dot = name.rfind('.');
		return dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
	}

	net::quic::Connection::Statistics QuicSession::Stats() const {
		return Connection_->Stats();
	}
}

#include "Hub.hpp"

#include <algorithm>
#include <asio/connect.hpp>
#include <asio/error.hpp>
#include <asio/post.hpp>
#include <asio/write.hpp>
#include <cryptopp/osrng.h>
#include <cstring>
#include <utility>

namespace engine::net::websocket {
	using asio::ip::tcp;

	Endpoint FromTcp(const tcp::endpoint &endpoint) {
		const asio::ip::address address = endpoint.address();
		if (address.is_v4()) {
			return Endpoint::FromIPv4(address.to_v4().to_bytes(), endpoint.port());
		}
		return Endpoint::FromIPv6(address.to_v6().to_bytes(), endpoint.port());
	}

	tcp::endpoint ToTcp(const Endpoint &endpoint) {
		if (endpoint.Family == AddressFamily::IPv4) {
			asio::ip::address_v4::bytes_type bytes{};
			std::memcpy(bytes.data(), endpoint.Address.data(), bytes.size());
			return {asio::ip::address_v4(bytes), endpoint.Port};
		}
		asio::ip::address_v6::bytes_type bytes{};
		std::memcpy(bytes.data(), endpoint.Address.data(), bytes.size());
		return {asio::ip::address_v6(bytes), endpoint.Port};
	}

	Session::Session(Hub &owner, Role role, ConnectionId id, const ConnectionLimits &limits)
		: Limits(limits), Owner(owner), Self(role), Id(id), Socket(owner.Context), Deadline(owner.Context),
		  Reader(role, limits.MaximumMessageBytes) {}

	void Session::After(std::chrono::milliseconds delay, void (Session::*then)()) {
		const uint64_t round = ++DeadlineRound;
		Deadline.expires_after(delay);
		Deadline.async_wait([self = shared_from_this(), round, then](std::error_code failure) {
			if (!failure && round == self->DeadlineRound && self->At != Stage::Finished) {
				((*self).*then)();
			}
		});
	}

	void Session::StartHandshakeTimer(std::chrono::milliseconds timeout) {
		After(timeout, &Session::HandshakeExpired);
	}

	void Session::HandshakeExpired() {
		Finish("the connection took too long to open");
	}

	void Session::CloseExpired() {
		Finish("the peer did not finish closing");
	}

	void Session::Accept(tcp::socket socket) {
		Socket = std::move(socket);
		std::error_code ignored;
		Socket.set_option(tcp::no_delay(true), ignored);
		const tcp::endpoint remote = Socket.remote_endpoint(ignored);
		if (!ignored) {
			Remote = FromTcp(remote);
		}
		StartHandshakeTimer(Limits.HandshakeTimeout);
		Read();
	}

	void Session::Dial(const std::vector<tcp::endpoint> &endpoints, std::string request) {
		if (At == Stage::Finished) {
			return;
		}
		asio::async_connect(
			Socket,
			endpoints,
			[self = shared_from_this(),
			 request = std::move(request)](std::error_code failure, const tcp::endpoint &remote) {
				if (self->At == Stage::Finished) {
					return;
				}
				if (failure) {
					self->Finish("could not connect: " + failure.message());
					return;
				}
				std::error_code ignored;
				self->Socket.set_option(tcp::no_delay(true), ignored);
				self->Remote = FromTcp(remote);
				const auto bytes = std::as_bytes(std::span(request));
				self->Outbox.push_back({.Bytes = {bytes.begin(), bytes.end()}});
				self->Write();
				self->Read();
			}
		);
	}

	void Session::Read() {
		Socket.async_read_some(
			asio::buffer(ReadBuffer), [self = shared_from_this()](std::error_code failure, size_t bytes) {
				if (self->At == Stage::Finished) {
					return;
				}
				if (failure) {
					self->ReadEnded(failure);
					return;
				}
				self->Heard = true;
				const std::span<const std::byte> arrived = std::span(self->ReadBuffer).first(bytes);
				if (self->At == Stage::Opening) {
					self->ReadHandshake(arrived);
				} else if (self->WasOpen && !self->ReceivedClose) {
					self->ReadFrames(arrived);
				}
				if (self->At != Stage::Finished) {
					self->Read();
				}
			}
		);
	}

	void Session::ReadEnded(std::error_code failure) {
		// The end of the stream is how a finished close looks from here.
		if (EndAfterWrite && Outbox.empty() && !Writing) {
			Finish({});
			return;
		}
		if (At == Stage::Opening) {
			Finish("the peer hung up during the handshake");
			return;
		}
		Finish(
			failure == asio::error::eof ? "the peer hung up without a close frame"
										: "the connection was lost: " + failure.message()
		);
	}

	void Session::ReadHandshake(std::span<const std::byte> arrived) {
		Inbox.insert(Inbox.end(), arrived.begin(), arrived.end());
		HandshakeResult result = Self == Role::Server
									 ? ReadUpgradeRequest(Inbox, Limits.MaximumHandshakeBytes, Owner.Origins)
									 : ReadUpgradeResponse(Inbox, Limits.MaximumHandshakeBytes, Key);
		switch (result.What) {
		case HandshakeResult::Kind::NeedMore:
			return;
		case HandshakeResult::Kind::Refused:
			if (result.Reply.empty()) {
				Finish(std::move(result.Error));
				return;
			}
			break;
		case HandshakeResult::Kind::Accepted:
			break;
		}
		if (!result.Reply.empty()) {
			const auto bytes = std::as_bytes(std::span(result.Reply));
			Outbox.push_back({.Bytes = {bytes.begin(), bytes.end()}});
		}
		if (result.What == HandshakeResult::Kind::Refused) {
			BeginClosing();
			EndAfterWrite = true;
			Ending.Error = std::move(result.Error);
			Write();
			return;
		}

		const std::vector<std::byte> received = std::exchange(Inbox, {});
		Write();
		Opened(std::move(result.Info));
		// A peer may send its first frames behind the handshake.
		if (received.size() > result.Consumed) {
			ReadFrames(std::span(received).subspan(result.Consumed));
		}
	}

	void Session::Opened(OpenInfo info) {
		info.Remote = Remote;
		At = Stage::Open;
		WasOpen = true;
		IsOpen.store(true, std::memory_order_release);
		if (Limits.KeepAlive.count() > 0) {
			After(Limits.KeepAlive, &Session::KeepAlive);
		} else {
			DeadlineRound++;
			Deadline.cancel();
		}
		if (!Owner.ReportOpen(Id, info)) {
			TurnAway();
		}
	}

	void Session::TurnAway() {
		Abort(
			close::TRY_AGAIN_LATER,
			"too much is waiting here",
			"closed because too much was waiting to be read on this side"
		);
	}

	void Session::KeepAlive() {
		if (At != Stage::Open) {
			return;
		}
		if (Heard) {
			Heard = false;
			PingUnanswered = false;
		} else if (PingUnanswered) {
			Finish("the peer stopped answering");
			return;
		} else {
			PingUnanswered = true;
			Outbox.push_back({.Bytes = Encode(Opcode::Ping, {})});
			Write();
		}
		After(Limits.KeepAlive, &Session::KeepAlive);
	}

	void Session::ReadFrames(std::span<const std::byte> input) {
		while (At != Stage::Finished) {
			Incoming incoming = Reader.Read(input);
			switch (incoming.What) {
			case Incoming::Kind::NeedMore:
				return;
			case Incoming::Kind::Text:
			case Incoming::Kind::Binary:
				// Nothing is delivered once this side has said it is leaving.
				if (At == Stage::Open &&
					!Owner.ReportMessage(Id, incoming.Payload, incoming.What == Incoming::Kind::Binary)) {
					TurnAway();
				}
				break;
			case Incoming::Kind::Ping:
				if (!SentClose) {
					Pong = Encode(Opcode::Pong, incoming.Payload);
					Write();
				}
				break;
			case Incoming::Kind::Pong:
				break;
			case Incoming::Kind::Close:
				ReceivedClose = true;
				if (!SentClose) {
					BeginClosing();
					// The reason goes back too, so both ends report one ending.
					QueueClose(incoming.Code, incoming.Reason);
				}
				// An abort has already said why this ended.
				if (Ending.Error.empty()) {
					Ending.Code = incoming.Code;
					Ending.Reason = std::move(incoming.Reason);
				}
				EndAfterWrite = true;
				Write();
				return;
			case Incoming::Kind::Failed:
				Abort(
					incoming.Code,
					incoming.Reason,
					"the peer broke the WebSocket protocol: " + incoming.Reason
				);
				// The stream cannot be read as frames any more.
				ReceivedClose = true;
				return;
			}
		}
	}

	std::vector<std::byte> Session::Encode(Opcode opcode, std::span<const std::byte> payload) const {
		std::array<std::byte, 4> mask{};
		if (Self == Role::Client) {
			// Unpredictable, so that a script cannot choose the bytes a proxy on
			// the way sees and have it mistake them for a request.
			CryptoPP::OS_GenerateRandomBlock(
				false, reinterpret_cast<CryptoPP::byte *>(mask.data()), mask.size()
			);
		}
		return EncodeFrame(Self, opcode, payload, mask);
	}

	void Session::Uncount(size_t counted) {
		QueuedBytes.fetch_sub(counted, std::memory_order_relaxed);
		Owner.TotalQueuedBytes.fetch_sub(counted, std::memory_order_relaxed);
	}

	void Session::Queue(std::vector<std::byte> frame) {
		const size_t counted = frame.size();
		if (At != Stage::Open) {
			Uncount(counted);
			return;
		}
		Outbox.push_back({.Bytes = std::move(frame), .Counted = counted});
		Write();
	}

	void Session::Write() {
		if (Writing || At == Stage::Finished) {
			return;
		}
		if (Pong && !SentClose) {
			Current = {.Bytes = std::move(*Pong)};
			Pong.reset();
		} else if (!Outbox.empty()) {
			Current = std::move(Outbox.front());
			Outbox.pop_front();
		} else {
			if (EndAfterWrite) {
				// Closing at once would throw away what the peer has not read
				// yet. The stream ends when the peer has seen this, or the
				// deadline does it.
				std::error_code ignored;
				Socket.shutdown(tcp::socket::shutdown_send, ignored);
			}
			return;
		}

		Writing = true;
		asio::async_write(
			Socket,
			asio::buffer(Current.Bytes),
			[self = shared_from_this()](std::error_code failure, size_t) {
				if (self->At == Stage::Finished) {
					return;
				}
				self->Writing = false;
				const size_t counted = std::exchange(self->Current.Counted, 0);
				self->Uncount(counted);
				if (failure) {
					self->Finish("the connection was lost: " + failure.message());
					return;
				}
				// A peer working through a long backlog is alive. A ping that
				// only reached the kernel shows nothing.
				self->Heard = self->Heard || counted != 0;
				self->Write();
			}
		);
	}

	void Session::BeginClosing() {
		At = Stage::Closing;
		IsOpen.store(false, std::memory_order_release);
		After(Limits.CloseTimeout, &Session::CloseExpired);
	}

	void Session::QueueClose(uint16_t code, std::string_view reason) {
		SentClose = true;
		Outbox.push_back({.Bytes = Encode(Opcode::Close, ClosePayload(code, reason))});
	}

	void Session::Close(uint16_t code, std::string reason) {
		switch (At) {
		case Stage::Opening:
			Finish("closed before it opened");
			return;
		case Stage::Open:
			BeginClosing();
			QueueClose(code, reason);
			Write();
			return;
		case Stage::Closing:
		case Stage::Finished:
			return;
		}
	}

	void Session::Abort(uint16_t code, std::string reason, std::string error) {
		if (At == Stage::Finished || EndAfterWrite) {
			return;
		}
		if (!SentClose) {
			size_t dropped = 0;
			for (const Outgoing &waiting : Outbox) {
				dropped += waiting.Counted;
			}
			Uncount(dropped);
			Outbox.clear();
			BeginClosing();
			QueueClose(code, reason);
		}
		Ending = {.Code = code, .Reason = std::move(reason), .Clean = false, .Error = std::move(error)};
		EndAfterWrite = true;
		Write();
	}

	void Session::Finish(std::string error) {
		if (At == Stage::Finished) {
			return;
		}
		At = Stage::Finished;
		IsOpen.store(false, std::memory_order_release);
		std::error_code ignored;
		Deadline.cancel();
		Socket.close(ignored);

		size_t dropped = std::exchange(Current.Counted, 0);
		for (const Outgoing &waiting : Outbox) {
			dropped += waiting.Counted;
		}
		Outbox.clear();
		Uncount(dropped);

		Ending.Clean = SentClose && ReceivedClose && Ending.Error.empty();
		// A peer that said goodbye and then hung up early lost nothing.
		if (!Ending.Clean && Ending.Error.empty()) {
			Ending.Error = std::move(error);
		}
		Owner.Remove(Id, WasOpen || Self == Role::Client, Ending);
	}

	void Session::Drop() {
		if (At == Stage::Finished) {
			return;
		}
		std::error_code ignored;
		if (At == Stage::Open && !Writing) {
			// One small frame into the socket's own buffer. If there is no room,
			// the peer learns from the connection ending.
			const std::vector<std::byte> goodbye =
				Encode(Opcode::Close, ClosePayload(close::GOING_AWAY, "shutting down"));
			Socket.non_blocking(true, ignored);
			Socket.write_some(asio::buffer(goodbye), ignored);
			Socket.shutdown(tcp::socket::shutdown_send, ignored);
		}
		At = Stage::Finished;
		IsOpen.store(false, std::memory_order_release);
		Deadline.cancel();
		Socket.close(ignored);
	}

	Hub::Hub(Role role, Callbacks callbacks, size_t maximumConnections, const ConnectionLimits &limits)
		: Self(role), MaximumConnections(maximumConnections), Limits(limits), Handlers(std::move(callbacks)),
		  Work(asio::make_work_guard(Context)) {}

	Hub::~Hub() {
		Stop({});
	}

	void Hub::Start() {
		Worker = std::thread([this] { Context.run(); });
	}

	void Hub::Stop(const std::function<void()> &cancel) {
		if (!Worker.joinable()) {
			return;
		}
		asio::post(Context, [this, &cancel] {
			if (cancel) {
				cancel();
			}
			std::unordered_map<ConnectionId, std::shared_ptr<Session>> ending;
			{
				const std::lock_guard lock(Guard);
				ending.swap(Sessions);
			}
			for (const auto &[id, session] : ending) {
				session->Drop();
			}
			Context.stop();
		});
		Worker.join();
	}

	std::shared_ptr<Session> Hub::Make(const ConnectionLimits &limits, ConnectionId *id) {
		const std::lock_guard lock(Guard);
		if (Sessions.size() >= MaximumConnections) {
			return nullptr;
		}
		const ConnectionId made = NextId++;
		auto session = std::make_shared<Session>(*this, Self, made, limits);
		Sessions.emplace(made, session);
		SessionCount.store(Sessions.size(), std::memory_order_relaxed);
		if (id != nullptr) {
			*id = made;
		}
		return session;
	}

	std::shared_ptr<Session> Hub::Find(ConnectionId id) {
		const std::lock_guard lock(Guard);
		const auto found = Sessions.find(id);
		return found == Sessions.end() ? nullptr : found->second;
	}

	SendResult Hub::Send(ConnectionId id, std::span<const std::byte> payload, bool binary) {
		const std::shared_ptr<Session> session = Find(id);
		if (session == nullptr || !session->IsOpen.load(std::memory_order_acquire)) {
			return SendResult::NotOpen;
		}
		if (payload.size() > session->Limits.MaximumMessageBytes) {
			return SendResult::TooLarge;
		}
		if (!binary && !IsUtf8(payload)) {
			return SendResult::InvalidText;
		}

		// A peer with nothing waiting may always be sent one message, whatever
		// its size and whatever the others owe.
		const size_t waiting = session->QueuedBytes.load(std::memory_order_relaxed);
		const size_t total = TotalQueuedBytes.load(std::memory_order_relaxed);
		if (waiting != 0 && (waiting + payload.size() > session->Limits.MaximumQueuedBytes ||
							 total + payload.size() > session->Limits.MaximumTotalQueuedBytes)) {
			session->IsOpen.store(false, std::memory_order_release);
			asio::post(Context, [session] {
				session->Abort(close::TRY_AGAIN_LATER, "reading too slowly", "the peer reads too slowly");
			});
			return SendResult::QueueFull;
		}

		std::array<std::byte, 4> mask{};
		if (Self == Role::Client) {
			CryptoPP::OS_GenerateRandomBlock(
				false, reinterpret_cast<CryptoPP::byte *>(mask.data()), mask.size()
			);
		}
		std::vector<std::byte> frame =
			EncodeFrame(Self, binary ? Opcode::Binary : Opcode::Text, payload, mask);
		session->QueuedBytes.fetch_add(frame.size(), std::memory_order_relaxed);
		TotalQueuedBytes.fetch_add(frame.size(), std::memory_order_relaxed);
		asio::post(Context, [session, frame = std::move(frame)]() mutable {
			session->Queue(std::move(frame));
		});
		return SendResult::Sent;
	}

	void Hub::Close(ConnectionId id, uint16_t code, std::string_view reason) {
		const std::shared_ptr<Session> session = Find(id);
		if (session == nullptr) {
			return;
		}
		asio::post(Context, [session, code, reason = std::string(FitCloseReason(reason))]() mutable {
			session->Close(code, std::move(reason));
		});
	}

	bool Hub::ReportOpen(ConnectionId id, const OpenInfo &info) {
		return !Handlers.Open || Handlers.Open(id, info);
	}

	bool Hub::ReportMessage(ConnectionId id, std::span<const std::byte> payload, bool binary) {
		return !Handlers.Message || Handlers.Message(id, payload, binary);
	}

	void Hub::Remove(ConnectionId id, bool report, const CloseInfo &info) {
		{
			const std::lock_guard lock(Guard);
			Sessions.erase(id);
			SessionCount.store(Sessions.size(), std::memory_order_relaxed);
		}
		if (report && Handlers.Close) {
			Handlers.Close(id, info);
		}
	}
}

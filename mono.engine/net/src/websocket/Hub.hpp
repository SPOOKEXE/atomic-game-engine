#pragma once

// The connections of one WebSocket client or server, over sockets.
//
// **One thread runs everything here but `Send`, `Close` and the counts.** The
// Asio context has one worker, so a handler needs no lock against another
// handler. The other calls come from the owner's thread: they take `Guard` for
// the map and use atomics for the rest.
//
// @tier L11 · shared

#include "../Dial.hpp"
#include "../Stream.hpp"
#include "Frame.hpp"
#include "Handshake.hpp"

#include <engine/net/websocket/Connection.hpp>

#include <array>
#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/steady_timer.hpp>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

namespace engine::net::websocket {
	class Hub;

	// One connection, from its handshake to its last byte.
	class Session final : public std::enable_shared_from_this<Session> {
	  public:
		Session(Hub &owner, Role role, ConnectionId id, const ConnectionLimits &limits);

		// Reads and answers a client's request on an accepted socket.
		void Accept(asio::ip::tcp::socket socket);

		// Starts the clock that bounds everything up to `Open`.
		void StartHandshakeTimer(std::chrono::milliseconds timeout);

		// Connects to the first endpoint that answers, puts TLS over it when
		// `Trusted` is set, then sends `request`. Does nothing on a session that
		// has already ended.
		void Dial(const std::vector<asio::ip::tcp::endpoint> &endpoints, std::string request);

		// Queues an encoded frame that `Send` has already counted.
		void Queue(std::vector<std::byte> frame);

		// Starts the close handshake, or ends a connection still opening.
		void Close(uint16_t code, std::string reason);

		// Closes because of something the peer did: what is queued is dropped,
		// since a peer at fault is not owed the rest.
		void Abort(uint16_t code, std::string reason, std::string error);

		// Ends the connection now and reports it.
		void Finish(std::string error);

		// Says goodbye without waiting and reports nothing. For destruction.
		void Drop();

		// Whether `Send` may queue. Read from any thread.
		std::atomic<bool> IsOpen{false};

		// Bytes `Send` has accepted and the socket has not. Any thread.
		std::atomic<size_t> QueuedBytes{0};

		// The bounds this connection was made with.
		const ConnectionLimits Limits;

		// The key a client's request carries. Set before `Dial`.
		std::string Key;

		// Whose certificates a `wss` connection believes, null for a plain one,
		// and the host it is made to. Set before `Dial`.
		//@{
		std::shared_ptr<const tls::Trust> Trusted;
		std::string Host;
		//@}

	  private:
		enum class Stage : uint8_t { Opening, Open, Closing, Finished };

		struct Outgoing {
			std::vector<std::byte> Bytes;
			// How much of `QueuedBytes` this frame is.
			size_t Counted = 0;
		};

		void Ask(const std::string &request);
		void Read();
		void ReadEnded(std::error_code failure);
		void ReadHandshake(std::span<const std::byte> arrived);
		void ReadFrames(std::span<const std::byte> input);
		void Opened(OpenInfo info);
		// Ends a connection whose owner had no room for what it brought.
		void TurnAway();
		void Write();
		void BeginClosing();
		void QueueClose(uint16_t code, std::string_view reason);
		void KeepAlive();
		void After(std::chrono::milliseconds delay, void (Session::*then)());
		void HandshakeExpired();
		void CloseExpired();
		void Uncount(size_t counted);
		std::vector<std::byte> Encode(Opcode opcode, std::span<const std::byte> payload) const;

		Hub &Owner;
		const Role Self;
		const ConnectionId Id;
		Stream Wire;
		// One deadline at a time: the handshake, then the keep-alive, then the
		// close.
		asio::steady_timer Deadline;
		// Tells a wait that had already fired from the one that replaced it.
		uint64_t DeadlineRound = 0;

		Stage At = Stage::Opening;
		bool WasOpen = false;
		bool SentClose = false;
		bool ReceivedClose = false;
		// Nothing more will be written once the queue is empty.
		bool EndAfterWrite = false;
		bool Writing = false;
		bool Heard = false;
		bool PingUnanswered = false;

		std::array<std::byte, 16u * 1024u> ReadBuffer{};
		// The handshake while it arrives, and nothing after.
		std::vector<std::byte> Inbox;
		FrameReader Reader;
		std::deque<Outgoing> Outbox;
		Outgoing Current;
		// The newest ping's answer. RFC 6455 lets one pong answer a run of
		// pings, which is what stops a flood of them growing `Outbox`.
		std::optional<std::vector<std::byte>> Pong;

		Endpoint Remote;
		CloseInfo Ending;
	};

	// Owns the sessions, the worker thread and the callbacks.
	class Hub {
	  public:
		Hub(Role role, Callbacks callbacks, size_t maximumConnections, const ConnectionLimits &limits);
		virtual ~Hub();

		Hub(const Hub &) = delete;
		Hub &operator=(const Hub &) = delete;

		size_t Count() const {
			return SessionCount.load(std::memory_order_relaxed);
		}

		SendResult Send(ConnectionId id, std::span<const std::byte> payload, bool binary);
		void Close(ConnectionId id, uint16_t code, std::string_view reason);

		// Makes a session, or returns null at the connection limit.
		std::shared_ptr<Session> Make(const ConnectionLimits &limits, ConnectionId *id = nullptr);

		// Starts the worker thread.
		void Start();

		// Runs `cancel` on the worker, closes every session and joins. Nothing is
		// called back after it returns.
		void Stop(const std::function<void()> &cancel);

		// What sessions use, on the worker.
		//@{
		bool ReportOpen(ConnectionId id, const OpenInfo &info);
		bool ReportMessage(ConnectionId id, std::span<const std::byte> payload, bool binary);
		void Remove(ConnectionId id, bool report, const CloseInfo &info);
		std::vector<std::string> Origins;
		//@}

		// Bytes waiting across every session. Any thread.
		std::atomic<size_t> TotalQueuedBytes{0};

		asio::io_context Context;

	  private:
		std::shared_ptr<Session> Find(ConnectionId id);

		const Role Self;
		const size_t MaximumConnections;
		const ConnectionLimits Limits;
		Callbacks Handlers;
		asio::executor_work_guard<asio::io_context::executor_type> Work;

		std::mutex Guard;
		std::unordered_map<ConnectionId, std::shared_ptr<Session>> Sessions;
		ConnectionId NextId = 1;
		std::atomic<size_t> SessionCount{0};

		// A raw thread, because it blocks in the socket poll for the hub's whole
		// life.
		std::thread Worker;
	};
}

#pragma once

// A TCP connection that may have TLS over it, for the clients of this module.
//
// The owner reads and writes plain bytes either way. One thread runs an
// `io_context` and everything here.
//
// @tier L11 · shared

#include "tls/Session.hpp"

#include <array>
#include <asio/buffer.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/write.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::net {

	// The bytes of one connection.
	//
	// **At most one `Read` and one `Write` at a time**, and what they are given
	// must live until `done`. A handler holds its owner, so an owner that lets go
	// of everything else still outlives what is in flight.
	class Stream {
	  public:
		using ReadDone = std::function<void(std::error_code, size_t)>;
		using WriteDone = std::function<void(std::error_code, size_t)>;

		explicit Stream(asio::io_context &context) : Raw(context) {}
		~Stream();

		Stream(const Stream &) = delete;
		Stream &operator=(const Stream &) = delete;

		// The connection under any TLS, to accept or connect it.
		asio::ip::tcp::socket &Socket() {
			return Raw;
		}

		// Puts TLS over a connected socket and checks who answers.
		//
		// @param done Gets why it failed, or an empty string.
		void Secure(
			std::shared_ptr<const tls::Trust> trust,
			const std::string &host,
			std::function<void(const std::string &)> done
		);

		// Reads some bytes. `asio::error::eof` is the end of them.
		template <class Done> void Read(std::span<std::byte> into, Done done) {
			if (Over == nullptr) {
				Raw.async_read_some(asio::buffer(into.data(), into.size()), std::move(done));
			} else {
				ReadSecure(Over, into, std::move(done));
			}
		}

		// Writes all the bytes.
		template <class Done> void Write(std::span<const std::byte> bytes, Done done) {
			if (Over == nullptr) {
				asio::async_write(Raw, asio::buffer(bytes.data(), bytes.size()), std::move(done));
			} else {
				WriteSecure(Over, bytes, std::move(done));
			}
		}

		// Whether the peer said, under TLS, that it had sent everything. A plain
		// connection that ends says nothing about whether it was cut.
		bool EndedByPeer() const {
			return Over != nullptr && Over->PeerEnded;
		}

		// Says that nothing more follows and shuts this direction. What a `Write`
		// has not finished is lost.
		void EndWriting();

		// Puts a last few bytes into the socket without waiting for room, then
		// ends writing. For a goodbye on destruction.
		void WriteLast(std::span<const std::byte> bytes);

		// Ends the connection now.
		void Close();

	  private:
		// Shared with the handlers in flight, because an alert is written with no
		// owner waiting for it.
		struct Layer {
			Layer(
				asio::ip::tcp::socket &raw, std::shared_ptr<const tls::Trust> trust, const std::string &host
			)
				: Raw(raw), Held(std::move(trust), host) {}

			asio::ip::tcp::socket &Raw;
			tls::Session Held;
			std::array<std::byte, 16u * 1024u> Arrived{};

			std::vector<std::byte> Sending;
			bool IsSending = false;
			// What `Write` has not encrypted yet, and who waits for it.
			std::span<const std::byte> Plain;
			WriteDone Written;

			bool PeerEnded = false;
			// The socket may be gone. A handler that finds this set touches it no
			// more.
			bool IsClosed = false;
		};

		static void Greet(const std::shared_ptr<Layer> &layer, std::function<void(const std::string &)> done);
		static void ReadSecure(const std::shared_ptr<Layer> &layer, std::span<std::byte> into, ReadDone done);
		static void
		WriteSecure(const std::shared_ptr<Layer> &layer, std::span<const std::byte> bytes, WriteDone done);
		// Takes more from the socket, then calls `then` with whether there is a
		// connection still.
		static void Receive(const std::shared_ptr<Layer> &layer, std::function<void(std::error_code)> then);
		// Moves encrypted bytes towards the socket.
		static void Send(const std::shared_ptr<Layer> &layer);
		// Offers the socket what is waiting, once and without waiting for room.
		void SendNow();

		asio::ip::tcp::socket Raw;
		std::shared_ptr<Layer> Over;
	};
}

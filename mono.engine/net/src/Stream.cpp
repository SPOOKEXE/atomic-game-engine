#include "Stream.hpp"

#include <algorithm>
#include <asio/error.hpp>
#include <asio/post.hpp>

namespace engine::net {
	using asio::ip::tcp;

	namespace {
		// Plain bytes encrypted before the socket has taken the last ones.
		constexpr size_t WRITE_CHUNK_BYTES = 64u * 1024u;

		// Alerts a peer may make this side owe it. A peer that sends what has to
		// be answered and reads nothing ends here.
		constexpr size_t MAXIMUM_OWED_BYTES = 256u * 1024u;
	}

	Stream::~Stream() {
		Close();
	}

	void Stream::Secure(
		std::shared_ptr<const tls::Trust> trust,
		const std::string &host,
		std::function<void(const std::string &)> done
	) {
		Over = std::make_shared<Layer>(Raw, std::move(trust), host);
		Greet(Over, std::move(done));
	}

	void Stream::Greet(const std::shared_ptr<Layer> &layer, std::function<void(const std::string &)> done) {
		const tls::Progress progress = layer->Held.Handshake();
		Send(layer);
		switch (progress) {
		case tls::Progress::Done:
			done({});
			return;
		case tls::Progress::NeedInput:
			break;
		default:
			done(layer->Held.Error());
			return;
		}
		Receive(layer, [layer, done = std::move(done)](std::error_code failure) mutable {
			if (failure) {
				done("the connection was lost during the TLS handshake: " + failure.message());
				return;
			}
			Greet(layer, std::move(done));
		});
	}

	void Stream::Receive(const std::shared_ptr<Layer> &layer, std::function<void(std::error_code)> then) {
		layer->Raw.async_read_some(
			asio::buffer(layer->Arrived),
			[layer, then = std::move(then)](std::error_code failure, size_t bytes) {
				if (layer->IsClosed) {
					failure = asio::error::operation_aborted;
				} else if (failure == asio::error::eof) {
					layer->Held.FeedEnd();
					failure = {};
				} else if (!failure) {
					layer->Held.Feed(std::span(layer->Arrived).first(bytes));
				}
				then(failure);
			}
		);
	}

	void Stream::ReadSecure(const std::shared_ptr<Layer> &layer, std::span<std::byte> into, ReadDone done) {
		size_t bytes = 0;
		std::error_code failure;
		switch (layer->Held.Read(into, bytes)) {
		case tls::Progress::Done:
			break;
		case tls::Progress::NeedInput:
			Send(layer);
			if (layer->Held.WaitingOutput() > MAXIMUM_OWED_BYTES) {
				failure = std::make_error_code(std::errc::no_buffer_space);
				break;
			}
			Receive(layer, [layer, into, done = std::move(done)](std::error_code lost) mutable {
				if (lost) {
					done(lost, 0);
					return;
				}
				ReadSecure(layer, into, std::move(done));
			});
			return;
		case tls::Progress::Closed:
			layer->PeerEnded = true;
			failure = asio::error::eof;
			break;
		case tls::Progress::Cut:
			failure = asio::error::eof;
			break;
		case tls::Progress::Failed:
			failure = std::make_error_code(std::errc::bad_message);
			break;
		}
		Send(layer);
		// Posted, so that a full buffer of small records is a loop and not a
		// recursion.
		asio::post(layer->Raw.get_executor(), [layer, bytes, failure, done = std::move(done)] {
			done(failure, bytes);
		});
	}

	void Stream::WriteSecure(
		const std::shared_ptr<Layer> &layer, std::span<const std::byte> bytes, WriteDone done
	) {
		layer->Plain = bytes;
		layer->Written = [size = bytes.size(), done = std::move(done)](std::error_code failure, size_t) {
			done(failure, failure ? 0 : size);
		};
		if (!layer->IsSending) {
			Send(layer);
		}
	}

	void Stream::Send(const std::shared_ptr<Layer> &layer) {
		if (layer->IsSending || layer->IsClosed) {
			return;
		}
		std::error_code broken;
		if (layer->Held.WaitingOutput() == 0 && !layer->Plain.empty()) {
			const auto chunk = layer->Plain.first(std::min(layer->Plain.size(), WRITE_CHUNK_BYTES));
			layer->Plain = layer->Plain.subspan(chunk.size());
			if (layer->Held.Write(chunk) != tls::Progress::Done) {
				broken = std::make_error_code(std::errc::bad_message);
			}
		}
		if (!broken && layer->Held.WaitingOutput() != 0) {
			layer->IsSending = true;
			layer->Sending = layer->Held.TakeOutput();
			asio::async_write(
				layer->Raw, asio::buffer(layer->Sending), [layer](std::error_code failure, size_t) {
					layer->IsSending = false;
					if (failure || layer->IsClosed) {
						layer->Plain = {};
						if (const WriteDone written = std::exchange(layer->Written, nullptr)) {
							written(failure ? failure : asio::error::operation_aborted, 0);
						}
						return;
					}
					Send(layer);
				}
			);
			return;
		}
		if (broken) {
			layer->Plain = {};
		}
		if (layer->Written && layer->Plain.empty()) {
			// Posted, because `Write` may have led here.
			asio::post(
				layer->Raw.get_executor(),
				[layer, broken, written = std::exchange(layer->Written, nullptr)] { written(broken, 0); }
			);
		}
	}

	void Stream::SendNow() {
		// A write in progress has part of a record out. More in the middle of it
		// would break the stream.
		if (Over->IsSending) {
			return;
		}
		const std::vector<std::byte> last = Over->Held.TakeOutput();
		std::error_code ignored;
		Raw.non_blocking(true, ignored);
		Raw.write_some(asio::buffer(last), ignored);
	}

	void Stream::EndWriting() {
		if (Over != nullptr && !Over->IsClosed) {
			Over->Held.SayGoodbye();
			SendNow();
		}
		std::error_code ignored;
		Raw.shutdown(tcp::socket::shutdown_send, ignored);
	}

	void Stream::WriteLast(std::span<const std::byte> bytes) {
		std::error_code ignored;
		if (Over == nullptr) {
			Raw.non_blocking(true, ignored);
			Raw.write_some(asio::buffer(bytes.data(), bytes.size()), ignored);
		} else if (!Over->IsSending) {
			Over->Held.Write(bytes);
		}
		EndWriting();
	}

	void Stream::Close() {
		if (Over != nullptr) {
			Over->IsClosed = true;
			// It holds the owner, the owner holds this and this holds the layer. A
			// context that has stopped runs no handler that would let go of it.
			// Posted, because the last owner may be the one that called.
			if (Over->Written) {
				asio::post(Raw.get_executor(), [written = std::exchange(Over->Written, nullptr)] {});
			}
		}
		std::error_code ignored;
		Raw.close(ignored);
	}
}

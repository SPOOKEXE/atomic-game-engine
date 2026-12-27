#include "../Dial.hpp"
#include "../Stream.hpp"
#include "Answer.hpp"

#include <engine/net/fetch/Client.hpp>

#include <algorithm>
#include <array>
#include <asio/connect.hpp>
#include <asio/error.hpp>
#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <atomic>
#include <deque>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

namespace engine::net::fetch {
	namespace {
		using asio::ip::tcp;

		constexpr std::array<std::string_view, 7> METHODS{
			"GET", "HEAD", "POST", "PUT", "PATCH", "DELETE", "OPTIONS"
		};

		// Fields that say how the message is framed or what the connection does.
		// The writer sets the ones it wants.
		constexpr std::array<std::string_view, 14> OWNED_FIELDS{
			"host",
			"content-length",
			"transfer-encoding",
			"connection",
			"keep-alive",
			"te",
			"trailer",
			"upgrade",
			"expect",
			"accept-encoding",
			"http2-settings",
			"proxy-connection",
			"proxy-authenticate",
			"proxy-authorization",
		};

		bool SameName(std::string_view left, std::string_view right) {
			const auto lower = [](char c) {
				return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
			};
			return std::ranges::equal(left, right, {}, lower, lower);
		}

		// Why a request cannot be sent, or an empty string.
		std::string FindFault(const Request &request, const ClientSettings &settings) {
			if (std::ranges::find(METHODS, request.Method) == METHODS.end()) {
				return "the method must be GET, HEAD, POST, PUT, PATCH, DELETE or OPTIONS";
			}
			if (!IsHost(request.Host)) {
				return "the host is neither a name nor an address";
			}
			if (request.Port == 0) {
				return "the port is zero";
			}
			if (!IsTarget(request.Target)) {
				return "the path has characters a request cannot carry";
			}
			if (request.Secure && settings.Trust == nullptr) {
				return "no certificate authorities were set for https";
			}
			if (!request.Body.empty() && (request.Method == "GET" || request.Method == "HEAD")) {
				return "a " + request.Method + " request takes no body";
			}
			if (request.Body.size() > settings.MaximumRequestBodyBytes) {
				return "the body is larger than " + std::to_string(settings.MaximumRequestBodyBytes) +
					   " bytes";
			}
			size_t bytes = request.Target.size();
			for (size_t index = 0; index < request.Headers.size(); index++) {
				const http::Header &header = request.Headers[index];
				bytes += header.Name.size() + header.Value.size() + 4;
				// Before the rest, which compares each name with every other.
				if (bytes > settings.MaximumRequestHeaderBytes) {
					break;
				}
				if (!IsFieldName(header.Name)) {
					return "a header name is empty or has characters a request cannot carry";
				}
				if (!IsFieldValue(header.Value)) {
					return "the header '" + header.Name + "' has a line break or another control character";
				}
				if (std::ranges::any_of(OWNED_FIELDS, [&](std::string_view owned) {
						return SameName(owned, header.Name);
					})) {
					return "the header '" + header.Name + "' is set by the connection";
				}
				for (size_t earlier = 0; earlier < index; earlier++) {
					if (SameName(request.Headers[earlier].Name, header.Name)) {
						return "the header '" + header.Name + "' is given twice";
					}
				}
			}
			if (bytes > settings.MaximumRequestHeaderBytes) {
				return "the headers and the path are larger than " +
					   std::to_string(settings.MaximumRequestHeaderBytes) + " bytes";
			}
			return {};
		}

		std::vector<std::byte> WriteRequest(const Request &request) {
			std::string head = request.Method + " " + request.Target + " HTTP/1.1\r\nHost: " +
							   WriteAuthority(request.Host, request.Port, request.Secure ? 443 : 80) +
							   "\r\nConnection: close\r\nAccept-Encoding: identity\r\n";
			const auto isGiven = [&](std::string_view name) {
				return std::ranges::any_of(request.Headers, [&](const http::Header &header) {
					return SameName(name, header.Name);
				});
			};
			if (!isGiven("accept")) {
				head += "Accept: */*\r\n";
			}
			if (!isGiven("user-agent")) {
				head += "User-Agent: atomic-game-engine\r\n";
			}
			const bool usuallyHasBody =
				request.Method == "POST" || request.Method == "PUT" || request.Method == "PATCH";
			if (usuallyHasBody || !request.Body.empty()) {
				head += "Content-Length: " + std::to_string(request.Body.size()) + "\r\n";
			}
			for (const http::Header &header : request.Headers) {
				head += header.Name + ": " + header.Value + "\r\n";
			}
			head += "\r\n";
			const auto bytes = std::as_bytes(std::span(head));
			std::vector<std::byte> written;
			written.reserve(bytes.size() + request.Body.size());
			written.insert(written.end(), bytes.begin(), bytes.end());
			written.insert(written.end(), request.Body.begin(), request.Body.end());
			return written;
		}

		class Exchange;

		// Where finished requests go. Shared by the owner's thread and the worker.
		struct Shelf {
			std::mutex Guard;
			std::deque<Outcome> Finished;
			// Every request with no outcome taken yet.
			std::unordered_map<RequestId, std::shared_ptr<Exchange>> Known;
		};

		// What the exchanges need of their client. The worker's thread runs all of
		// it but the count.
		class Desk {
		  public:
			virtual ~Desk() = default;
			virtual void Finished(Exchange &exchange, Outcome outcome) = 0;

			// Before the context, whose last handlers count down on it.
			std::atomic<size_t> HeldBytes{0};
			asio::io_context Context;
		};

		// One request, from the queue to its outcome. Runs on the worker.
		class Exchange final : public std::enable_shared_from_this<Exchange> {
		  public:
			Exchange(Desk &owner, RequestId id, Request request, const ClientSettings &settings)
				: Id(id), Owner(owner), Settings(settings), Asked(std::move(request)),
				  Held(Asked.Body.size()), Wire(owner.Context), Resolver(owner.Context),
				  Deadline(owner.Context), Opening(owner.Context),
				  Reader(settings.Answers, Asked.Method == "HEAD") {
				Owner.HeldBytes += Held;
			}

			~Exchange() {
				Owner.HeldBytes -= Held;
			}

			// Starts the clock over everything that follows, queueing included.
			void StartClock() {
				const auto limit =
					Asked.Timeout.count() > 0 ? std::min(Asked.Timeout, Settings.Timeout) : Settings.Timeout;
				Deadline.expires_after(limit);
				Deadline.async_wait([self = shared_from_this()](std::error_code failure) {
					if (!failure) {
						self->Fail("the request took too long");
					}
				});
			}

			void Run() {
				Opening.expires_after(Settings.ConnectTimeout);
				Opening.async_wait([self = shared_from_this()](std::error_code failure) {
					if (!failure && !self->IsConnected) {
						self->Fail("could not connect in time");
					}
				});
				FindEndpoints(
					Resolver,
					Asked.Host,
					Asked.Port,
					[self = shared_from_this()](
						const std::string &failure, const std::vector<tcp::endpoint> &endpoints
					) {
						if (!failure.empty()) {
							self->Fail(failure);
						} else if (!self->IsOver) {
							self->Connect(endpoints);
						}
					}
				);
			}

			// Ends the request with no outcome.
			void Drop() {
				IsOver = true;
				Deadline.cancel();
				Opening.cancel();
				Resolver.cancel();
				Wire.Close();
			}

			const RequestId Id;

			// Whether it counts as in flight.
			bool HasSlot = false;

		  private:
			void Connect(const std::vector<tcp::endpoint> &endpoints) {
				asio::async_connect(
					Wire.Socket(),
					endpoints,
					[self = shared_from_this()](std::error_code failure, const tcp::endpoint &) {
						if (self->IsOver) {
							return;
						}
						if (failure) {
							self->Fail("could not connect: " + failure.message());
							return;
						}
						std::error_code ignored;
						self->Wire.Socket().set_option(tcp::no_delay(true), ignored);
						if (!self->Asked.Secure) {
							self->Converse();
							return;
						}
						self->Wire.Secure(
							self->Settings.Trust, self->Asked.Host, [self](const std::string &refused) {
								if (!refused.empty()) {
									self->Fail("no secure connection: " + refused);
								} else if (!self->IsOver) {
									self->Converse();
								}
							}
						);
					}
				);
			}

			void Converse() {
				IsConnected = true;
				Opening.cancel();
				Sent = WriteRequest(Asked);
				Asked.Body = {};
				Wire.Write(Sent, [self = shared_from_this()](std::error_code, size_t) {
					// A server may answer and hang up without reading the whole
					// body, so the reader says how this ends.
					self->Sent = {};
				});
				Read();
			}

			void Read() {
				Wire.Read(Arrived, [self = shared_from_this()](std::error_code failure, size_t bytes) {
					if (self->IsOver) {
						return;
					}
					using State = AnswerReader::State;
					State state = State::Failed;
					if (!failure) {
						state = self->Reader.Read(std::span(self->Arrived).first(bytes));
					} else if (failure == asio::error::eof) {
						state = self->Reader.End(self->Wire.EndedByPeer());
					} else {
						self->Fail("the connection was lost: " + failure.message());
						return;
					}
					if (state != State::Failed && !self->Hold()) {
						self->Fail("too many bytes of other requests are waiting here");
						return;
					}
					switch (state) {
					case State::Done:
						self->Finish({.Id = self->Id, .Error = {}, .Got = self->Reader.Take()});
						return;
					case State::Failed:
						self->Fail(self->Reader.Error());
						return;
					case State::NeedMore:
						self->Read();
						return;
					}
				});
			}

			// Counts what this request holds. Returns false past the client's limit.
			bool Hold() {
				const size_t holding = std::max(Held, Sent.size() + Reader.BodyBytes());
				Owner.HeldBytes += holding - Held;
				Held = holding;
				return Owner.HeldBytes <= Settings.MaximumHeldBytes;
			}

			void Fail(std::string why) {
				Finish({.Id = Id, .Error = std::move(why), .Got = {}});
			}

			void Finish(Outcome outcome) {
				if (IsOver) {
					return;
				}
				if (IsConnected) {
					Wire.EndWriting();
				}
				Drop();
				Owner.HeldBytes -= std::exchange(Held, 0);
				Owner.Finished(*this, std::move(outcome));
			}

			Desk &Owner;
			const ClientSettings &Settings;
			Request Asked;
			size_t Held = 0;
			Stream Wire;
			tcp::resolver Resolver;
			asio::steady_timer Deadline;
			asio::steady_timer Opening;
			AnswerReader Reader;
			std::vector<std::byte> Sent;
			std::array<std::byte, 16u * 1024u> Arrived{};
			bool IsConnected = false;
			bool IsOver = false;
		};

		class WorkerClient final : public Client, private Desk {
		  public:
			explicit WorkerClient(const ClientSettings &settings)
				: Settings(settings), Work(asio::make_work_guard(Context)),
				  Worker([this] { Context.run(); }) {}

			~WorkerClient() override {
				asio::post(Context, [this] {
					std::unordered_map<RequestId, std::shared_ptr<Exchange>> ending;
					{
						const std::lock_guard lock(Shared.Guard);
						ending.swap(Shared.Known);
					}
					Waiting.clear();
					for (const auto &[id, exchange] : ending) {
						if (exchange != nullptr) {
							exchange->Drop();
						}
					}
					Context.stop();
				});
				Worker.join();
			}

			RequestId Start(Request request, std::string *error) override {
				const auto refuse = [&](std::string why) -> RequestId {
					if (error != nullptr) {
						*error = std::move(why);
					}
					return 0;
				};
				if (std::string fault = FindFault(request, Settings); !fault.empty()) {
					return refuse(std::move(fault));
				}
				if (HeldBytes + request.Body.size() > Settings.MaximumHeldBytes) {
					return refuse("too many bytes of other requests are waiting here");
				}
				std::shared_ptr<Exchange> exchange;
				{
					const std::lock_guard lock(Shared.Guard);
					if (Shared.Known.size() >= Settings.MaximumInFlight + Settings.MaximumQueued) {
						return refuse("too many requests are waiting");
					}
					exchange = std::make_shared<Exchange>(
						static_cast<Desk &>(*this), NextId++, std::move(request), Settings
					);
					Shared.Known.emplace(exchange->Id, exchange);
				}
				const RequestId id = exchange->Id;
				asio::post(Context, [this, exchange = std::move(exchange)]() mutable {
					exchange->StartClock();
					Waiting.push_back(std::move(exchange));
					RunWaiting();
				});
				return id;
			}

			void Cancel(RequestId id) override {
				std::shared_ptr<Exchange> exchange;
				{
					const std::lock_guard lock(Shared.Guard);
					const auto found = Shared.Known.find(id);
					if (found == Shared.Known.end()) {
						return;
					}
					exchange = std::move(found->second);
					Shared.Known.erase(found);
					std::erase_if(Shared.Finished, [&](const Outcome &outcome) {
						if (outcome.Id != id) {
							return false;
						}
						HeldBytes -= outcome.Got.Body.size();
						return true;
					});
				}
				if (exchange != nullptr) {
					asio::post(Context, [this, exchange = std::move(exchange)] {
						exchange->Drop();
						Leave(*exchange);
					});
				}
			}

			bool Take(Outcome &outcome) override {
				const std::lock_guard lock(Shared.Guard);
				if (Shared.Finished.empty()) {
					return false;
				}
				outcome = std::move(Shared.Finished.front());
				Shared.Finished.pop_front();
				Shared.Known.erase(outcome.Id);
				HeldBytes -= outcome.Got.Body.size();
				return true;
			}

			size_t Requests() const override {
				const std::lock_guard lock(Shared.Guard);
				return Shared.Known.size();
			}

		  private:
			void Finished(Exchange &exchange, Outcome outcome) override {
				{
					const std::lock_guard lock(Shared.Guard);
					const auto found = Shared.Known.find(exchange.Id);
					// Cancelled on the owner's thread a moment ago.
					if (found != Shared.Known.end()) {
						// The row stays, so that an answer nobody takes still counts
						// against the limit.
						found->second = nullptr;
						HeldBytes += outcome.Got.Body.size();
						Shared.Finished.push_back(std::move(outcome));
					}
				}
				Leave(exchange);
			}

			// Gives an ended request's place to the next one.
			void Leave(Exchange &exchange) {
				if (std::exchange(exchange.HasSlot, false)) {
					Running--;
				} else {
					std::erase_if(Waiting, [&](const std::shared_ptr<Exchange> &waiting) {
						return waiting.get() == &exchange;
					});
				}
				RunWaiting();
			}

			void RunWaiting() {
				while (Running < Settings.MaximumInFlight && !Waiting.empty()) {
					const std::shared_ptr<Exchange> next = std::move(Waiting.front());
					Waiting.pop_front();
					Running++;
					next->HasSlot = true;
					next->Run();
				}
			}

			const ClientSettings Settings;
			mutable Shelf Shared;
			RequestId NextId = 1;

			// The worker's alone.
			std::deque<std::shared_ptr<Exchange>> Waiting;
			size_t Running = 0;

			asio::executor_work_guard<asio::io_context::executor_type> Work;
			// A raw thread, because it blocks in the socket poll for the client's
			// whole life.
			std::thread Worker;
		};
	}

	std::unique_ptr<Client> MakeClient(const ClientSettings &settings) {
		return std::make_unique<WorkerClient>(settings);
	}
}

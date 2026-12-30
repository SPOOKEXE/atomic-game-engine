#include "Gate.hpp"

#include "Http3.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/net/Cookie.hpp>
#include <engine/net/quic/Certificate.hpp>
#include <engine/net/quic/Connection.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <map>
#include <utility>
#include <vector>

namespace engine::net::webtransport {
	namespace {
		using Id = std::array<std::byte, quic::CONNECTION_ID_BYTES>;

		// The channels of a session's connection. One is this end's settings, on a stream of its own.
		// The other answers the page's request, on the stream it came on.
		//@{
		constexpr uint8_t SETTINGS_CHANNEL = 0;
		constexpr uint8_t ANSWER_CHANNEL = 1;
		//@}

		// Handshakes from addresses that have proved nothing, before the next one has to answer a Retry.
		constexpr size_t MAXIMUM_UNPROVEN = 8;

		// How long a page may hold a connection without opening a session on it.
		constexpr double OPENING_SECONDS = 10.0;

		// What a page may say on streams: its settings and one request.
		//@{
		constexpr uint64_t STREAM_BYTES = 16u * 1024u;
		constexpr uint64_t CONNECTION_BYTES = 64u * 1024u;
		//@}

		// `::ffff:0:a.b.c.d`, the form RFC 2765 gives an IPv4 host that is spoken to through something.
		constexpr std::array<std::byte, 12> BEHIND{
			std::byte{0},
			std::byte{0},
			std::byte{0},
			std::byte{0},
			std::byte{0},
			std::byte{0},
			std::byte{0},
			std::byte{0},
			std::byte{0xff},
			std::byte{0xff},
			std::byte{0},
			std::byte{0}
		};

		Endpoint Behind(const Endpoint &remote) {
			if (remote.Family != AddressFamily::IPv4) return remote;
			Endpoint page{{}, remote.Port, AddressFamily::IPv6};
			std::memcpy(page.Address.data(), BEHIND.data(), BEHIND.size());
			std::memcpy(page.Address.data() + BEHIND.size(), remote.Address.data(), 4);
			return page;
		}

		// Whether a datagram is the first of a browser's connection: an Initial packet of QUIC version 1
		// whose sender names itself with something other than this engine's eight bytes.
		bool OpensFromBrowser(std::span<const std::byte> datagram) {
			constexpr std::array<std::byte, 4> VERSION{
				std::byte{0}, std::byte{0}, std::byte{0}, std::byte{1}
			};
			if (datagram.size() < 7 || (datagram[0] & std::byte{0xf0}) != std::byte{0xc0} ||
				!std::ranges::equal(datagram.subspan(1, VERSION.size()), VERSION))
				return false;
			const size_t source = 6 + std::to_integer<size_t>(datagram[5]);
			return source < datagram.size() &&
				   std::to_integer<size_t>(datagram[source]) != quic::CONNECTION_ID_BYTES &&
				   quic::Accepts(datagram);
		}

		// One page's connection.
		struct Session {
			std::unique_ptr<quic::Connection> Wire;
			Endpoint From;
			Endpoint Page;
			// The connection ids that lead here, as `Gate::Routes` has them.
			std::vector<Id> Ids;
			RequestReader Reader;
			// The stream the session was asked for on, whose quarter every datagram starts with.
			int64_t Stream = -1;
			double Since = 0.0;
			bool Open = false;
			bool Ended = false;
		};

		class Gate final : public Transport {
		  public:
			Gate(std::unique_ptr<Transport> datagrams, const PageSettings &settings, Cookie cookie)
				: Datagrams(std::move(datagrams)), Limits(settings), Challenge(std::move(cookie)) {}

			~Gate() override {
				Close();
			}

			// Makes the certificate of this moment, unless it is the one held.
			bool Certify() {
				const int64_t now = Limits.Datagrams->UnixSeconds();
				if (Certificate != nullptr && now < Certificate->ShownUntil() &&
					now >= Certificate->ShownUntil() - quic::PageCertificate::PERIOD_SECONDS)
					return true;
				if (auto made = quic::PageCertificate::Make(Limits.Datagrams->Seed, now); made != nullptr)
					Certificate = std::move(made);
				return Certificate != nullptr;
			}

			TransportStatus Send(const Endpoint &to, std::span<const std::byte> datagram) override {
				if (!IsBehindGate(to)) return Datagrams->Send(to, datagram);
				const std::array<std::span<const std::byte>, 1> one{datagram};
				return SendToPage(to, one).Status;
			}

			Handed
			SendAll(const Endpoint &to, std::span<const std::span<const std::byte>> datagrams) override {
				return IsBehindGate(to) ? SendToPage(to, datagrams) : Datagrams->SendAll(to, datagrams);
			}

			Inbound Receive(std::vector<std::byte> &datagram) override {
				for (size_t taken = 0; taken < MAXIMUM_DATAGRAMS_PER_POLL; taken++) {
					if (!Waiting.empty()) return Next(datagram);
					const Inbound inbound = Datagrams->Receive(datagram);
					if (inbound.Status != TransportStatus::Ok) {
						Tend();
						return Waiting.empty() ? inbound : Next(datagram);
					}
					if (Take(inbound.From, datagram)) continue;
					// Only a wrapped one may be this large.
					if (datagram.size() <= MAXIMUM_DATAGRAM_BYTES) return inbound;
				}
				Tend();
				return {};
			}

			Endpoint Local() const override {
				return Datagrams->Local();
			}

			bool Open() const override {
				return Datagrams->Open();
			}

			void Close() override {
				if (Datagrams->Open())
					for (const auto &session : Sessions)
						session->Wire->Close(Limits.Datagrams->Seconds());
				Sessions.clear();
				Routes.clear();
				Pages.clear();
				Datagrams->Close();
			}

		  private:
			struct Arrival {
				Endpoint From;
				std::vector<std::byte> Bytes;
			};

			Inbound Next(std::vector<std::byte> &datagram) {
				Arrival arrival = std::move(Waiting.front());
				Waiting.pop_front();
				WaitingBytes -= arrival.Bytes.size();
				datagram = std::move(arrival.Bytes);
				return {TransportStatus::Ok, arrival.From};
			}

			Handed SendToPage(const Endpoint &to, std::span<const std::span<const std::byte>> datagrams) {
				if (!Open()) return {0, TransportStatus::Closed};
				Handed handed;
				const auto page = Pages.find(to);
				// A page that went away is a datagram that got lost.
				if (page == Pages.end()) return {datagrams.size(), TransportStatus::Ok};
				Session &session = *page->second;
				const double now = Limits.Datagrams->Seconds();
				for (const std::span<const std::byte> datagram : datagrams) {
					if (datagram.size() > MAXIMUM_DATAGRAM_BYTES) {
						handed.Status = TransportStatus::TooLarge;
						break;
					}
					Wrapped.clear();
					PutNumber(Wrapped, uint64_t(session.Stream) / 4);
					Wrapped.insert(Wrapped.end(), datagram.begin(), datagram.end());
					session.Wire->SendUnreliable(0, Wrapped, now);
					handed.Count++;
				}
				session.Wire->Flush(now);
				// Those the congestion window has no room for are given back, the last ones first, so
				// that the sender holds them rather than believes them sent.
				if (const size_t left = std::min(session.Wire->DroppedAtFlush(), handed.Count); left != 0) {
					handed.Count -= left;
					handed.Status = TransportStatus::Full;
				}
				return handed;
			}

			// Whether a datagram was a page's, and then it has been dealt with.
			bool Take(const Endpoint &from, std::span<const std::byte> datagram) {
				Id id{};
				if (!Routes.empty() && quic::RouteOf(datagram, id)) {
					if (const auto route = Routes.find(id); route != Routes.end()) {
						Hear(*route->second, datagram);
						return true;
					}
				}
				if (!OpensFromBrowser(datagram)) return false;
				// The rest of a hello that took more than one packet, under an id the browser made up
				// and `Routes` cannot hold.
				if (const auto page = std::ranges::find_if(
						Sessions,
						[&from](const auto &session) {
							return session->From == from &&
								   session->Wire->State() == quic::ConnectionState::Handshaking;
						}
					);
					page != Sessions.end())
					Hear(**page, datagram);
				else
					Arrive(from, datagram);
				return true;
			}

			// Stands a connection up for a stranger, or asks it to prove its address first.
			void Arrive(const Endpoint &from, std::span<const std::byte> datagram) {
				if (Sessions.size() >= Limits.MaximumPages || !Certify()) {
					core::Metrics::Count("net.webtransport.turned", 1.0);
					return;
				}
				const double now = Limits.Datagrams->Seconds();
				const std::optional<quic::RetryAnswer> retried =
					quic::AnswersRetry(datagram, from, now, Challenge);
				const auto unproven = std::ranges::count_if(Sessions, [](const auto &session) {
					return session->Wire->State() == quic::ConnectionState::Handshaking;
				});
				if (!retried.has_value() &&
					size_t(unproven) >= std::min(MAXIMUM_UNPROVEN, Limits.MaximumPages / 4)) {
					std::array<std::byte, quic::RETRY_BYTES> packet{};
					const size_t written = quic::WriteRetry(datagram, from, now, Challenge, packet);
					if (written != 0)
						Datagrams->Send(from, std::span<const std::byte>(packet).first(written));
					return;
				}

				quic::ConnectionSettings settings;
				settings.Tls.Protocol = "h3";
				settings.Tls.Certificate = Certificate;
				settings.RawStreams = true;
				settings.MaximumStreamData = STREAM_BYTES;
				settings.MaximumConnectionData = CONNECTION_BYTES;
				auto session = std::make_unique<Session>();
				session->Wire =
					quic::Connection::Accept(*Datagrams, from, datagram, now, std::move(settings), retried);
				if (session->Wire == nullptr) return;
				session->From = from;
				session->Page = Behind(from);
				session->Since = now;
				session->Wire->Send(SETTINGS_CHANNEL, ServerSettings(), now);
				Sessions.push_back(std::move(session));
				Digest(*Sessions.back());
			}

			void Hear(Session &session, std::span<const std::byte> datagram) {
				session.Wire->Receive(datagram, Limits.Datagrams->Seconds());
				Digest(session);
			}

			// Acts on what a session's connection has taken in.
			void Digest(Session &session) {
				for (const quic::Arrival &arrival : session.Wire->Inbound()) {
					if (!arrival.Reliable) {
						Unwrap(session, arrival.Bytes);
					} else if (arrival.Stream % 4 == 0) {
						// The one stream the page opened both ways. What it says on its others is
						// its settings and tables, which nothing here depends on.
						if (!session.Open && !session.Ended)
							Judge(session, arrival.Stream, session.Reader.Read(arrival.Bytes));
						session.Ended = session.Ended || arrival.Ended;
					}
				}
				session.Wire->ClearInbound();

				const auto ids = session.Wire->LocalIds();
				if (std::ranges::equal(ids, session.Ids)) return;
				for (const Id &id : session.Ids)
					Routes.erase(id);
				session.Ids.assign(ids.begin(), ids.end());
				for (const Id &id : session.Ids)
					Routes[id] = &session;
			}

			void Unwrap(const Session &session, std::span<const std::byte> bytes) {
				const std::optional<uint64_t> quarter = TakeNumber(bytes);
				// One before the session opened is lost, as is one past what may wait.
				if (!session.Open || quarter != uint64_t(session.Stream) / 4 ||
					bytes.size() > MAXIMUM_DATAGRAM_BYTES ||
					WaitingBytes + bytes.size() > Limits.MaximumReceivedBytes)
					return;
				WaitingBytes += bytes.size();
				Waiting.push_back({session.Page, {bytes.begin(), bytes.end()}});
			}

			// Opens a session or turns the page away, once its request is whole.
			void Judge(Session &session, int64_t stream, RequestReader::State state) {
				if (state == RequestReader::State::NeedMore) return;
				const Request &request = session.Reader.Taken();
				const bool asksForSession = state == RequestReader::State::Ready &&
											request.Method == "CONNECT" &&
											request.Protocol == "webtransport" && request.Scheme == "https";
				const bool admitted = asksForSession && Admits(Limits.Origins, request.Origin);
				const double now = Limits.Datagrams->Seconds();
				if (session.Wire->UseTwoWayStream(ANSWER_CHANNEL, stream) != stream) {
					session.Ended = true;
					return;
				}
				session.Wire->Send(ANSWER_CHANNEL, Answer(admitted), now);
				if (!admitted) {
					ENGINE_INFO(
						"turned away a page at {}: {}",
						session.From.Text(),
						asksForSession ? "its origin is not allowed" : "it asked for no WebTransport session"
					);
					session.Wire->Flush(now);
					session.Ended = true;
					return;
				}
				session.Stream = stream;
				session.Open = true;
				// The page may be back from the port of a connection it lost.
				Pages[session.Page] = &session;
				ENGINE_INFO("a page at {} opened a WebTransport session", session.From.Text());
			}

			// Sends what is due and lets go of what has ended. Once for each time the socket runs dry.
			void Tend() {
				if (Sessions.empty()) return;
				ENGINE_PROFILE_CAT("webtransport::Gate::Tend", core::ProfileCategory::Network);
				const double now = Limits.Datagrams->Seconds();
				std::erase_if(Sessions, [&](const std::unique_ptr<Session> &held) {
					Session &session = *held;
					session.Wire->Flush(now);
					const bool late = !session.Open && now - session.Since > OPENING_SECONDS;
					if (session.Wire->State() != quic::ConnectionState::Closed && !session.Ended && !late) {
						return false;
					}
					session.Wire->Close(now);
					for (const Id &id : session.Ids)
						if (const auto route = Routes.find(id);
							route != Routes.end() && route->second == &session)
							Routes.erase(route);
					if (const auto page = Pages.find(session.Page);
						page != Pages.end() && page->second == &session)
						Pages.erase(page);
					return true;
				});
			}

			const std::unique_ptr<Transport> Datagrams;
			const PageSettings Limits;
			Cookie Challenge;
			std::shared_ptr<const quic::PageCertificate> Certificate;

			std::vector<std::unique_ptr<Session>> Sessions;
			std::map<Id, Session *> Routes;
			std::map<Endpoint, Session *> Pages;

			std::deque<Arrival> Waiting;
			size_t WaitingBytes = 0;
			std::vector<std::byte> Wrapped;
		};
	}

	bool IsBehindGate(const Endpoint &endpoint) {
		return endpoint.Family == AddressFamily::IPv6 &&
			   std::ranges::equal(std::span(endpoint.Address).first(BEHIND.size()), BEHIND);
	}

	std::unique_ptr<Transport> MakeGate(std::unique_ptr<Transport> datagrams, const PageSettings &settings) {
		if (datagrams == nullptr || !settings.Datagrams.has_value() || !settings.Datagrams->Seconds ||
			!settings.Datagrams->UnixSeconds)
			return nullptr;
		std::optional<Cookie> cookie = Cookie::Begin();
		if (!cookie.has_value()) return nullptr;
		auto gate = std::make_unique<Gate>(std::move(datagrams), settings, std::move(*cookie));
		return gate->Certify() ? std::move(gate) : nullptr;
	}
}

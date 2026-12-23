#include "Hub.hpp"

#include <engine/net/websocket/Client.hpp>

#include <algorithm>
#include <asio/post.hpp>
#include <cryptopp/osrng.h>
#include <optional>
#include <utility>

namespace engine::net::websocket {
	namespace {
		using asio::ip::tcp;

		// The endpoints a host written out names, without asking DNS. The first
		// loopback answer varies between machines, so `localhost` is not asked
		// about either.
		std::optional<std::vector<tcp::endpoint>> WrittenEndpoints(std::string_view host, uint16_t port) {
			constexpr std::string_view LOCALHOST = "localhost";
			const bool local =
				std::equal(host.begin(), host.end(), LOCALHOST.begin(), LOCALHOST.end(), [](char a, char b) {
					return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b;
				});
			if (local) {
				return std::vector<tcp::endpoint>{
					{asio::ip::address_v4::loopback(), port}, {asio::ip::address_v6::loopback(), port}
				};
			}
			std::error_code failure;
			const asio::ip::address address = asio::ip::make_address(std::string(host), failure);
			if (failure) {
				return std::nullopt;
			}
			return std::vector<tcp::endpoint>{{address, port}};
		}

		class TcpClient final : public Client {
		  public:
			TcpClient(Callbacks callbacks, const ClientSettings &settings)
				: Peers(Role::Client, std::move(callbacks), settings.MaximumConnections, settings.Limits),
				  Limits(settings.Limits), Resolver(Peers.Context) {
				Peers.Start();
			}

			~TcpClient() override {
				Peers.Stop([this] { Resolver.cancel(); });
			}

			ConnectionId Connect(const ConnectRequest &request, std::string *error) override {
				const auto refuse = [&](std::string why) -> ConnectionId {
					if (error != nullptr) {
						*error = std::move(why);
					}
					return 0;
				};
				if (!IsHost(request.Host)) {
					return refuse("the host is neither a name nor an address");
				}
				if (request.Port == 0) {
					return refuse("the port is zero");
				}
				if (!IsTarget(request.Target) || request.Target.size() > Limits.MaximumHandshakeBytes / 2) {
					return refuse("the path has characters a request cannot carry, or is too long");
				}

				ConnectionLimits limits = Limits;
				if (request.MaximumMessageBytes != 0) {
					limits.MaximumMessageBytes = request.MaximumMessageBytes;
				}
				ConnectionId id = 0;
				const std::shared_ptr<Session> session = Peers.Make(limits, &id);
				if (session == nullptr) {
					return refuse("too many connections are open");
				}
				std::array<std::byte, 16> random{};
				CryptoPP::OS_GenerateRandomBlock(
					false, reinterpret_cast<CryptoPP::byte *>(random.data()), random.size()
				);
				session->Key = MakeKey(random);

				const auto timeout = request.Timeout.count() > 0 ? request.Timeout : limits.HandshakeTimeout;
				asio::post(
					Peers.Context,
					[this,
					 session,
					 timeout,
					 host = request.Host,
					 port = request.Port,
					 target = request.Target] {
						session->StartHandshakeTimer(timeout);
						Dial(session, host, port, WriteUpgradeRequest(host, port, target, session->Key));
					}
				);
				return id;
			}

			size_t Connections() const override {
				return Peers.Count();
			}

			SendResult Send(ConnectionId id, std::span<const std::byte> payload, bool binary) override {
				return Peers.Send(id, payload, binary);
			}

			void Close(ConnectionId id, uint16_t code, std::string_view reason) override {
				Peers.Close(id, code, reason);
			}

		  private:
			void Dial(
				const std::shared_ptr<Session> &session,
				const std::string &host,
				uint16_t port,
				std::string request
			) {
				if (const auto written = WrittenEndpoints(host, port)) {
					session->Dial(*written, std::move(request));
					return;
				}
				// Resolved once, and connected to exactly the answers judged here.
				// A second lookup could get a different answer.
				Resolver.async_resolve(
					host,
					std::to_string(port),
					tcp::resolver::numeric_service,
					[session, host, request = std::move(request)](
						std::error_code failure, const tcp::resolver::results_type &found
					) mutable {
						if (failure) {
							session->Finish("could not resolve '" + host + "': " + failure.message());
							return;
						}
						std::vector<tcp::endpoint> usable;
						for (const auto &entry : found) {
							if (IsOrdinaryAddress(FromTcp(entry.endpoint()))) {
								usable.push_back(entry.endpoint());
							}
						}
						if (usable.empty()) {
							session->Finish(
								"'" + host +
								"' resolves to an address of this machine or its own network link"
							);
							return;
						}
						session->Dial(usable, std::move(request));
					}
				);
			}

			Hub Peers;
			const ConnectionLimits Limits;
			tcp::resolver Resolver;
		};
	}

	std::unique_ptr<Client> MakeClient(Callbacks callbacks, const ClientSettings &settings) {
		return std::make_unique<TcpClient>(std::move(callbacks), settings);
	}
}

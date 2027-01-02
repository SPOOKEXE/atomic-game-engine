#include "Hub.hpp"

#include <engine/net/websocket/Client.hpp>

#include <array>
#include <asio/post.hpp>
#include <cryptopp/osrng.h>
#include <utility>

namespace engine::net::websocket {
	namespace {
		using asio::ip::tcp;

		class TcpClient final : public Client {
		  public:
			TcpClient(Callbacks callbacks, const ClientSettings &settings)
				: Peers(Role::Client, std::move(callbacks), settings.MaximumConnections, settings.Limits),
				  Limits(settings.Limits), Trusted(settings.Trust), Resolver(Peers.Context) {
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
				if (request.Secure && Trusted == nullptr) {
					return refuse("no certificate authorities were set for a secure connection");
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
				session->Host = request.Host;
				session->Trusted = request.Secure ? Trusted : nullptr;

				const auto timeout = request.Timeout.count() > 0 ? request.Timeout : limits.HandshakeTimeout;
				asio::post(
					Peers.Context, [this, session, timeout, port = request.Port, target = request.Target] {
						session->StartHandshakeTimer(timeout);
						const uint16_t usual = session->Trusted == nullptr ? 80 : 443;
						Dial(
							session,
							port,
							WriteUpgradeRequest(
								WriteAuthority(session->Host, port, usual), target, session->Key
							)
						);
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
			void Dial(const std::shared_ptr<Session> &session, uint16_t port, std::string request) {
				FindEndpoints(
					Resolver,
					session->Host,
					port,
					[session, request = std::move(request)](
						const std::string &failure, const std::vector<tcp::endpoint> &endpoints
					) {
						if (failure.empty()) {
							session->Dial(endpoints, request);
						} else {
							session->Finish(failure);
						}
					}
				);
			}

			Hub Peers;
			const ConnectionLimits Limits;
			const std::shared_ptr<const tls::Trust> Trusted;
			tcp::resolver Resolver;
		};
	}

	std::unique_ptr<Client> MakeClient(Callbacks callbacks, const ClientSettings &settings) {
		return std::make_unique<TcpClient>(std::move(callbacks), settings);
	}
}

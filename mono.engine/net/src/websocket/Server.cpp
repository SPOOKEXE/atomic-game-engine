#include "Hub.hpp"

#include <engine/net/websocket/Server.hpp>

#include <asio/ip/v6_only.hpp>
#include <chrono>
#include <utility>

namespace engine::net::websocket {
	namespace {
		using asio::ip::tcp;

		// How long accepting rests after a failure. Out of file descriptors fails
		// again at once, and retrying at once spins a core until one is free.
		constexpr std::chrono::milliseconds ACCEPT_REST{100};

		class TcpServer final : public Server {
		  public:
			TcpServer(Callbacks callbacks, const ServerSettings &settings)
				: Peers(Role::Server, std::move(callbacks), settings.MaximumConnections, settings.Limits),
				  Limits(settings.Limits), Acceptor(Peers.Context), Rest(Peers.Context) {
				Peers.Origins = settings.Origins;
			}

			~TcpServer() override {
				Peers.Stop([this] {
					std::error_code ignored;
					Acceptor.close(ignored);
					Rest.cancel();
				});
			}

			bool Bind(const Endpoint &local, std::error_code &failure) {
				const tcp::endpoint wanted = ToTcp(local);
				Acceptor.open(wanted.protocol(), failure);
#ifndef _WIN32
				// On Windows the same option lets another process take the port.
				if (!failure) {
					Acceptor.set_option(asio::socket_base::reuse_address(true), failure);
				}
#endif
				if (!failure && wanted.address().is_v6()) {
					Acceptor.set_option(asio::ip::v6_only(true), failure);
				}
				if (!failure) {
					Acceptor.bind(wanted, failure);
				}
				if (!failure) {
					Acceptor.listen(asio::socket_base::max_listen_connections, failure);
				}
				if (!failure) {
					Address = FromTcp(Acceptor.local_endpoint(failure));
				}
				if (failure) {
					return false;
				}
				Accept();
				Peers.Start();
				return true;
			}

			Endpoint Local() const override {
				return Address;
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
			void Accept() {
				Acceptor.async_accept([this](std::error_code failure, tcp::socket socket) {
					if (!Acceptor.is_open()) {
						return;
					}
					if (failure) {
						Rest.expires_after(ACCEPT_REST);
						Rest.async_wait([this](std::error_code cancelled) {
							if (!cancelled && Acceptor.is_open()) {
								Accept();
							}
						});
						return;
					}
					// At the limit the socket goes out of scope, which closes it.
					if (const std::shared_ptr<Session> session = Peers.Make(Limits)) {
						session->Accept(std::move(socket));
					}
					Accept();
				});
			}

			Hub Peers;
			const ConnectionLimits Limits;
			tcp::acceptor Acceptor;
			asio::steady_timer Rest;
			Endpoint Address;
		};
	}

	std::unique_ptr<Server>
	Listen(const Endpoint &local, Callbacks callbacks, const ServerSettings &settings, std::string *error) {
		std::error_code failure;
		auto server = std::make_unique<TcpServer>(std::move(callbacks), settings);
		if (!local.IsValid()) {
			failure = std::make_error_code(std::errc::address_not_available);
		} else if (server->Bind(local, failure)) {
			return server;
		}
		if (error != nullptr) {
			*error = "could not listen on " + local.Text() + ": " + failure.message();
		}
		return nullptr;
	}
}

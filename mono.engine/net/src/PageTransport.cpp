#include "webtransport/Gate.hpp"

#include <engine/net/PageTransport.hpp>
#include <engine/net/websocket/Server.hpp>

#include <array>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <utility>

namespace engine::net {
	namespace {
		// `::ffff:a.b.c.d` for an IPv4 address, and any other address as it is.
		Endpoint Mapped(const Endpoint &remote) {
			if (remote.Family != AddressFamily::IPv4) return remote;
			std::array<uint8_t, 16> address{};
			address[10] = 0xFF;
			address[11] = 0xFF;
			std::memcpy(address.data() + 12, remote.Address.data(), 4);
			return Endpoint::FromIPv6(address, remote.Port);
		}

		bool OnWebSocket(const Endpoint &to) {
			return to.Family == AddressFamily::IPv6 && !webtransport::IsBehindGate(to);
		}

		class PageTransport final : public Transport {
		  public:
			PageTransport(std::unique_ptr<Transport> datagrams, const PageSettings &settings)
				: Datagrams(std::move(datagrams)), Limits(settings) {}

			~PageTransport() override {
				Close();
			}

			bool Listen(std::string *error) {
				websocket::ServerSettings settings;
				settings.MaximumConnections = Limits.MaximumPages;
				settings.Origins = Limits.Origins;
				settings.Limits.MaximumMessageBytes = MAXIMUM_DATAGRAM_BYTES;
				settings.Limits.MaximumQueuedBytes = Limits.MaximumQueuedBytes;
				settings.Limits.RefuseWhenFull = true;

				websocket::Callbacks callbacks;
				callbacks.Open = [this](websocket::ConnectionId id, const websocket::OpenInfo &info) {
					const std::lock_guard lock(Guard);
					const Endpoint from = Mapped(info.Remote);
					Pages.insert_or_assign(id, from);
					Reached.insert_or_assign(from, id);
					return true;
				};
				callbacks.Message = [this](
										websocket::ConnectionId id, std::span<const std::byte> bytes, bool
									) {
					const std::lock_guard lock(Guard);
					const auto page = Pages.find(id);
					if (page != Pages.end() && WaitingBytes + bytes.size() <= Limits.MaximumReceivedBytes) {
						WaitingBytes += bytes.size();
						Waiting.push_back({page->second, {bytes.begin(), bytes.end()}});
					}
					return true;
				};
				callbacks.Close = [this](websocket::ConnectionId id, const websocket::CloseInfo &) {
					const std::lock_guard lock(Guard);
					const auto page = Pages.find(id);
					if (page == Pages.end()) return;
					// The port may already belong to the page's next connection.
					if (const auto reached = Reached.find(page->second);
						reached != Reached.end() && reached->second == id)
						Reached.erase(reached);
					Pages.erase(page);
				};
				Server = websocket::Listen(
					Endpoint::FromIPv4({0, 0, 0, 0}, Datagrams->Local().Port),
					std::move(callbacks),
					settings,
					error
				);
				return Server != nullptr;
			}

			TransportStatus Send(const Endpoint &to, std::span<const std::byte> datagram) override {
				if (!OnWebSocket(to)) return Datagrams->Send(to, datagram);
				if (!Open()) return TransportStatus::Closed;
				if (datagram.size() > MAXIMUM_DATAGRAM_BYTES) return TransportStatus::TooLarge;
				websocket::ConnectionId id = 0;
				{
					const std::lock_guard lock(Guard);
					const auto page = Reached.find(to);
					// A page that went away is a datagram that got lost.
					if (page == Reached.end()) return TransportStatus::Ok;
					id = page->second;
				}
				return Server->Send(id, datagram, true) == websocket::SendResult::QueueFull
						   ? TransportStatus::Full
						   : TransportStatus::Ok;
			}

			Handed
			SendAll(const Endpoint &to, std::span<const std::span<const std::byte>> datagrams) override {
				return OnWebSocket(to) ? Transport::SendAll(to, datagrams)
									   : Datagrams->SendAll(to, datagrams);
			}

			// Takes from the two in turn, so neither can hold up the other.
			Inbound Receive(std::vector<std::byte> &datagram) override {
				PagesNext = !PagesNext;
				if (PagesNext) {
					const Inbound page = FromPage(datagram);
					return page.Status == TransportStatus::Ok ? page : Datagrams->Receive(datagram);
				}
				const Inbound inbound = Datagrams->Receive(datagram);
				return inbound.Status == TransportStatus::Empty ? FromPage(datagram) : inbound;
			}

			Endpoint Local() const override {
				return Datagrams->Local();
			}

			bool Open() const override {
				return Datagrams->Open();
			}

			void Close() override {
				// Joins the thread that calls back, so it goes before what the callbacks touch.
				Server.reset();
				Datagrams->Close();
			}

		  private:
			struct Arrival {
				Endpoint From;
				std::vector<std::byte> Bytes;
			};

			Inbound FromPage(std::vector<std::byte> &datagram) {
				const std::lock_guard lock(Guard);
				if (Waiting.empty()) return {};
				Arrival arrival = std::move(Waiting.front());
				Waiting.pop_front();
				WaitingBytes -= arrival.Bytes.size();
				datagram.assign(arrival.Bytes.begin(), arrival.Bytes.end());
				return {TransportStatus::Ok, arrival.From};
			}

			const std::unique_ptr<Transport> Datagrams;
			const PageSettings Limits;
			bool PagesNext = false;

			// What the listener's thread and the owner share.
			std::mutex Guard;
			std::map<websocket::ConnectionId, Endpoint> Pages;
			std::map<Endpoint, websocket::ConnectionId> Reached;
			std::deque<Arrival> Waiting;
			size_t WaitingBytes = 0;

			// Last, so that it ends first.
			std::unique_ptr<websocket::Server> Server;
		};
	}

	std::unique_ptr<Transport> MakePageTransport(
		std::unique_ptr<Transport> datagrams, const PageSettings &settings, std::string *error
	) {
		if (datagrams == nullptr) return nullptr;
		if (settings.Datagrams.has_value()) {
			datagrams = webtransport::MakeGate(std::move(datagrams), settings);
			if (datagrams == nullptr) {
				if (error != nullptr) *error = "WebTransport has no certificate, no clock or no entropy";
				return nullptr;
			}
		}
		auto both = std::make_unique<PageTransport>(std::move(datagrams), settings);
		return both->Listen(error) ? std::move(both) : nullptr;
	}
}

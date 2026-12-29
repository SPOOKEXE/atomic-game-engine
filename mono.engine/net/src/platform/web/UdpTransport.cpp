#include <engine/net/Transport.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <emscripten/em_js.h>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A page has no UDP, so each server gets a WebSocket that carries one datagram a message. A server
// answers them on the TCP port of the same number, as `MakePageTransport` says.
//
// The sockets live in the worker of the thread that made them, and their events arrive when that
// thread returns to the browser, which it does at every frame.

// clang-format off
EM_JS(int, AtomicSocketsMake, (int receiveBytes), {
	const all = (globalThis.atomicSockets ??= { next: 1, held: new Map() });
	all.held.set(all.next, { peers: new Map(), arrived: [], waiting: 0, receiveBytes });
	return all.next++;
});

EM_JS(void, AtomicSocketsClose, (int id), {
	const held = globalThis.atomicSockets?.held.get(id);
	if (!held) return;
	globalThis.atomicSockets.held.delete(id);
	for (const peer of held.peers.values()) peer.wire.close();
});

// 0 when the datagram is on its way, or lost as one may be. 1 when too much waits. 2 when closed.
EM_JS(int, AtomicSocketsSend, (int id, int peerId, const char *url, const void *bytes, int size), {
	const held = globalThis.atomicSockets?.held.get(id);
	if (!held) return 2;
	let peer = held.peers.get(peerId);
	// A server that hung up or never answered is tried again, and not at every datagram.
	if (!peer || (peer.wire.readyState > 1 && performance.now() - peer.since > 1000)) {
		peer = { wire: null, since: performance.now(), early: [] };
		try {
			peer.wire = new WebSocket(UTF8ToString(url));
		} catch (error) {
			console.error(`[error] [net] ${error.message}`);
			held.peers.set(peerId, { wire: { readyState: 3, close() {} }, since: performance.now(), early: [] });
			return 0;
		}
		peer.wire.binaryType = "arraybuffer";
		const mine = peer;
		mine.wire.onopen = () => {
			for (const datagram of mine.early) mine.wire.send(datagram);
			mine.early = [];
		};
		mine.wire.onmessage = ({ data }) => {
			if (!(data instanceof ArrayBuffer) || held.waiting + data.byteLength > held.receiveBytes) return;
			held.waiting += data.byteLength;
			held.arrived.push([peerId, new Uint8Array(data)]);
		};
		held.peers.set(peerId, mine);
	}
	const datagram = HEAPU8.slice(bytes, bytes + size);
	if (peer.wire.readyState === 0) {
		if (peer.early.length < 64) peer.early.push(datagram);
	} else if (peer.wire.readyState === 1) {
		// What waits here is late when it leaves. The sender has to hear that soon.
		if (peer.wire.bufferedAmount > 131072) return 1;
		peer.wire.send(datagram);
	}
	return 0;
});

// The size of the next datagram, now at `bytes`, or -1 when none waits and -2 when closed.
EM_JS(int, AtomicSocketsReceive, (int id, int *peerId, void *bytes, int capacity), {
	const held = globalThis.atomicSockets?.held.get(id);
	if (!held) return -2;
	for (;;) {
		const next = held.arrived.shift();
		if (!next) return -1;
		held.waiting -= next[1].length;
		if (next[1].length > capacity) continue;
		HEAPU8.set(next[1], bytes);
		HEAP32[peerId >> 2] = next[0];
		return next[1].length;
	}
});
// clang-format on

namespace engine::net {
	namespace {
		// Where `to` is reached. The page can give one server another address, such as `wss://` and a
		// name, which an `Endpoint` cannot hold: $ATOMIC_SERVER_URL is `ENDPOINT=URL`.
		std::string AddressOf(const Endpoint &to) {
			const std::string text = to.Text();
			if (const char *const given = std::getenv("ATOMIC_SERVER_URL"); given != nullptr) {
				const std::string_view words(given);
				if (words.starts_with(text) && words.substr(text.size()).starts_with('='))
					return std::string(words.substr(text.size() + 1));
			}
			return "ws://" + text + "/";
		}

		class PageSocket final : public Transport {
		  public:
			PageSocket(uint16_t port, const TransportSettings &settings)
				: Id(AtomicSocketsMake(int(settings.ReceiveQueueBytes))),
				  Largest(std::min(settings.MaximumDatagram, MAXIMUM_DATAGRAM_BYTES)),
				  Address(Endpoint::FromIPv4({0, 0, 0, 0}, port != 0 ? port : uint16_t(49152 + Id % 16384))) {
			}

			~PageSocket() override {
				Close();
			}

			TransportStatus Send(const Endpoint &to, std::span<const std::byte> datagram) override {
				if (!Open()) return TransportStatus::Closed;
				if (datagram.size() > Largest) return TransportStatus::TooLarge;
				if (!to.IsValid() || to.Port == 0 || to == Endpoint::BroadcastIPv4(to.Port))
					return TransportStatus::Unreachable;
				auto known = Peers.find(to);
				if (known == Peers.end()) {
					known = Peers.emplace(to, Peer{int(Reached.size()), AddressOf(to)}).first;
					Reached.push_back(to);
				}
				switch (AtomicSocketsSend(
					Id, known->second.Id, known->second.Url.c_str(), datagram.data(), int(datagram.size())
				)) {
				case 0:
					return TransportStatus::Ok;
				case 1:
					return TransportStatus::Full;
				default:
					return TransportStatus::Closed;
				}
			}

			Inbound Receive(std::vector<std::byte> &datagram) override {
				if (!Open()) return {TransportStatus::Closed, {}};
				int peer = 0;
				const int size = AtomicSocketsReceive(Id, &peer, Scratch.data(), int(Scratch.size()));
				if (size < 0) return {size == -1 ? TransportStatus::Empty : TransportStatus::Closed, {}};
				datagram.assign(Scratch.begin(), Scratch.begin() + size);
				return {TransportStatus::Ok, Reached[size_t(peer)]};
			}

			Endpoint Local() const override {
				return Open() ? Address : Endpoint{};
			}

			bool Open() const override {
				return Id != 0;
			}

			void Close() override {
				if (Id != 0) AtomicSocketsClose(Id);
				Id = 0;
			}

		  private:
			struct Peer {
				int Id = 0;
				std::string Url;
			};

			int Id = 0;
			size_t Largest = 0;
			Endpoint Address;
			std::map<Endpoint, Peer> Peers;
			std::vector<Endpoint> Reached;
			std::array<std::byte, MAXIMUM_DATAGRAM_BYTES> Scratch{};
		};
	}

	std::unique_ptr<Transport> MakeUdpTransport(uint16_t port, const TransportSettings &settings) {
		return std::make_unique<PageSocket>(port, settings);
	}
}

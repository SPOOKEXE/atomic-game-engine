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

// A page has no UDP. A server whose certificate the page was told gets a WebTransport session, which
// carries each datagram as one. Any other, and one that lets no such session open, gets a WebSocket that
// carries one datagram a message: a server answers those on the TCP port of the same number, as
// `MakePageTransport` says.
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
	for (const peer of held.peers.values()) peer.close();
});

// 0 when the datagram is on its way, or lost as one may be. 1 when too much waits. 2 when closed.
EM_JS(int, AtomicSocketsSend, (int id, int peerId, const char *url, const char *hashes, const void *bytes, int size), {
	const held = globalThis.atomicSockets?.held.get(id);
	if (!held) return 2;
	let peer = held.peers.get(peerId);
	// A server that hung up or never answered is tried again, and not at every datagram.
	if (!peer || (peer.ended && performance.now() - peer.since > 1000)) {
		// `send` is there once the way is open, and answers as this function does.
		const mine = { since: performance.now(), early: [], send: null, close() {}, ended: false };
		const hear = (data) => {
			if (held.waiting + data.length > held.receiveBytes) return;
			held.waiting += data.length;
			held.arrived.push([peerId, data]);
		};
		const opened = (send) => {
			mine.send = send;
			for (const datagram of mine.early) send(datagram);
			mine.early = [];
		};
		const useWebSocket = (address) => {
			let wire;
			try {
				wire = new WebSocket(address);
			} catch (error) {
				console.error(`[error] [net] ${error.message}`);
				mine.ended = true;
				return;
			}
			wire.binaryType = "arraybuffer";
			mine.close = () => wire.close();
			wire.onopen = () =>
				opened((datagram) => {
					// What waits here is late when it leaves. The sender has to hear that soon.
					if (wire.bufferedAmount > 131072) return 1;
					if (wire.readyState === 1) wire.send(datagram);
					return 0;
				});
			wire.onclose = () => (mine.ended = true);
			wire.onmessage = ({ data }) => data instanceof ArrayBuffer && hear(new Uint8Array(data));
		};
		const useWebTransport = async (address, certificates) => {
			const session = new WebTransport(address, {
				serverCertificateHashes: certificates.map((hex) => ({
					algorithm: "sha-256",
					value: Uint8Array.from(hex.match(/../g), (byte) => parseInt(byte, 16)),
				})),
			});
			let over = false;
			const ends = () => (over = true);
			session.closed.then(ends, ends);
			mine.close = () => session.close();
			// A network that lets no UDP through says nothing about it.
			const patience = setTimeout(mine.close, 3000);
			await session.ready.finally(() => clearTimeout(patience));
			const { datagrams } = session;
			// The defaults hold one datagram, and what comes while a frame is drawn is dozens. The
			// first pair of names is what browsers had before the second.
			datagrams.incomingHighWaterMark = 1024;
			datagrams.outgoingHighWaterMark = 64;
			datagrams.incomingMaxBufferedDatagrams = 1024;
			datagrams.outgoingMaxBufferedDatagrams = 64;
			const writer = (datagrams.createWritable?.() ?? datagrams.writable).getWriter();
			const reader = datagrams.readable.getReader();
			const end = () => (mine.ended = true);
			session.closed.then(end, end);
			// Those the browser has not taken yet. The stream's own count is one after the first.
			let unsent = 0;
			opened((datagram) => {
				if (over) return 0;
				if (unsent >= 64) return 1;
				++unsent;
				writer.write(datagram).then(() => --unsent, end);
				return 0;
			});
			console.log(`[info] [net] the server is reached over WebTransport, ${datagrams.maxDatagramSize} bytes a datagram`);
			for (;;) {
				const { value, done } = await reader.read();
				if (done) break;
				hear(value);
			}
			end();
		};
		const address = UTF8ToString(url);
		const certificates = UTF8ToString(hashes).split(",").filter((hex) => /^[0-9a-f]{64}$/i.test(hex));
		if (certificates.length !== 0 && globalThis.WebTransport) {
			useWebTransport(address.replace(/^ws+:/, "https:"), certificates).catch((error) => {
				if (mine.send) {
					mine.ended = true;
					return;
				}
				console.log(`[info] [net] no WebTransport to the server, so a WebSocket: ${error.message}`);
				useWebSocket(address);
			});
		} else {
			useWebSocket(address);
		}
		held.peers.set(peerId, mine);
		peer = mine;
	}
	if (peer.ended) return 0;
	const datagram = HEAPU8.slice(bytes, bytes + size);
	if (peer.send) return peer.send(datagram);
	if (peer.early.length < 64) peer.early.push(datagram);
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

		// The certificates that a server may show, as SHA-256 hashes in hex with commas between:
		// $ATOMIC_SERVER_CERTIFICATES is `ENDPOINT=HASHES`. Empty for a server the page knows none of.
		std::string CertificatesOf(const Endpoint &to) {
			const char *const given = std::getenv("ATOMIC_SERVER_CERTIFICATES");
			const std::string text = to.Text() + "=";
			if (given == nullptr || !std::string_view(given).starts_with(text)) return {};
			return given + text.size();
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
					known =
						Peers.emplace(to, Peer{int(Reached.size()), AddressOf(to), CertificatesOf(to)}).first;
					Reached.push_back(to);
				}
				switch (AtomicSocketsSend(
					Id,
					known->second.Id,
					known->second.Url.c_str(),
					known->second.Certificates.c_str(),
					datagram.data(),
					int(datagram.size())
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
				std::string Certificates;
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

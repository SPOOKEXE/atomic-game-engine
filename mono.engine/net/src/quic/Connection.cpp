#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/Random.hpp>
#include <engine/net/quic/Connection.hpp>
#include <engine/net/quic/Crypto.hpp>

#include <algorithm>
#include <array>
#include <cryptopp/osrng.h>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <ngtcp2/ngtcp2.h>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::net::quic {

	namespace {
		// The one QUIC version this speaks. Version 2 (RFC 9369) is the same
		// protocol with different salts and different packet-type numbers, and
		// supporting it would be a second set of constants exercised by nobody.
		constexpr uint32_t VERSION = NGTCP2_PROTO_VER_V1;

		// A stamp is never zero, because ngtcp2 reads zero as "no time yet" in
		// several places and `UINT64_MAX` as "no expiry". One second of headroom
		// costs nothing and removes both edges.
		constexpr uint64_t STAMP_BASE = 1000000000ULL;

		// The length prefix in front of every message on a stream. A QUIC stream
		// is bytes; a caller above sends messages, and this is where the two
		// meet.
		constexpr size_t LENGTH_BYTES = 4;

		// The longest name of an application protocol said or heard in a refusal.
		constexpr size_t MAXIMUM_PROTOCOL_NAME = 64;

		// Something non-null to hang off `ngtcp2_crypto_aead::native_handle` and
		// its friends. ngtcp2's core only reads `max_overhead` from an aead, but
		// its own code treats a null handle as "no context installed", so the
		// field has to be something. The suite itself travels in the *context*,
		// which is where a key already is.
		const int SUITE_TAG = 0;

		// The most packets one flush writes for one connection.
		constexpr size_t MAXIMUM_PACKETS_PER_FLUSH = 256;

		// The most queued messages one frame carries. A tick sends many small
		// ones, and each frame costs a header of its own.
		constexpr size_t MAXIMUM_PIECES = 16;

		// A burst larger than this gives its memory back once it has gone. A join
		// writes hundreds of packets and the ticks after it a handful.
		constexpr size_t KEPT_PACKET_BYTES = 32 * Transport::MAXIMUM_DATAGRAM_BYTES;

		// What stands behind one `ngtcp2_crypto_aead_ctx` is a `PacketCipher`, and
		// behind one `ngtcp2_crypto_cipher_ctx` a `HeaderMasker`: a key with its
		// schedule made once, for every packet of its key phase.
		//
		// Allocated per installed key and freed in `delete_crypto_aead_ctx`,
		// which is the lifetime ngtcp2 owns. Holding the key here rather than in
		// the connection is what makes a key update a swap of one pointer.

		ngtcp2_tstamp Stamp(double seconds) {
			if (!(seconds > 0.0)) {
				return STAMP_BASE;
			}
			return STAMP_BASE + static_cast<uint64_t>(seconds * 1e9);
		}

		// The inverse of `Stamp`. Kept for `Connection::ExpirySeconds`, which
		// has no caller yet.
		double Unstamp(ngtcp2_tstamp stamp) {
			if (stamp <= STAMP_BASE) {
				return 0.0;
			}
			return static_cast<double>(stamp - STAMP_BASE) / 1e9;
		}

		Level LevelOf(ngtcp2_encryption_level level) {
			switch (level) {
			case NGTCP2_ENCRYPTION_LEVEL_INITIAL:
				return Level::Initial;
			case NGTCP2_ENCRYPTION_LEVEL_HANDSHAKE:
				return Level::Handshake;
			default:
				return Level::Application;
			}
		}

		ngtcp2_encryption_level LevelOf(Level level) {
			switch (level) {
			case Level::Initial:
				return NGTCP2_ENCRYPTION_LEVEL_INITIAL;
			case Level::Handshake:
				return NGTCP2_ENCRYPTION_LEVEL_HANDSHAKE;
			case Level::Application:
				return NGTCP2_ENCRYPTION_LEVEL_1RTT;
			}
			return NGTCP2_ENCRYPTION_LEVEL_1RTT;
		}

		// RFC 9001 §6.6's confidentiality and integrity limits.
		//
		// **Not decoration.** They are the point at which a key must be retired,
		// and ngtcp2 enforces them for us once they are stated - so leaving them
		// at zero would be asking for the one failure mode a key update exists to
		// prevent.
		uint64_t EncryptionLimit(Aead suite) {
			return suite == Aead::ChaCha20Poly1305 ? (1ULL << 62) : (1ULL << 23);
		}

		uint64_t DecryptionFailureLimit(Aead suite) {
			return suite == Aead::ChaCha20Poly1305 ? (1ULL << 36) : (1ULL << 52);
		}

		// The largest packet of a connection, sent or taken.
		size_t LargestPacket(const ConnectionSettings &settings) {
			return settings.RawStreams ? Transport::MAXIMUM_WRAPPED_BYTES : Transport::MAXIMUM_DATAGRAM_BYTES;
		}

		bool RandomBytes(std::span<std::byte> out) {
			try {
				CryptoPP::OS_GenerateRandomBlock(
					false, reinterpret_cast<CryptoPP::byte *>(out.data()), out.size()
				);
			} catch (const CryptoPP::Exception &) {
				core::Metrics::Count("net.quic.no_entropy", 1.0);
				// Nothing that needs to be unpredictable can be produced, so
				// every connection from here fails. An operator has to see this
				// rather than a counter nobody drained.
				ENGINE_ERROR("the operating system refused entropy; no connection can be made");
				return false;
			}
			return true;
		}

		// An address ngtcp2 can compare, built from one this module already had.
		//
		// ngtcp2 identifies a path by these bytes so that it can notice a peer
		// moving. Nothing here migrates - `disable_active_migration` is set - so
		// what matters is only that the same endpoint always produces the same
		// bytes.
		ngtcp2_socklen ToSockaddr(const Endpoint &endpoint, ngtcp2_sockaddr_union &out) {
			std::memset(&out, 0, sizeof(out));
			if (endpoint.Family == AddressFamily::IPv6) {
				out.in6.sin6_family = NGTCP2_AF_INET6;
				out.in6.sin6_port = static_cast<uint16_t>((endpoint.Port >> 8) | (endpoint.Port << 8));
				std::memcpy(&out.in6.sin6_addr, endpoint.Address.data(), 16);
				return sizeof(out.in6);
			}
			out.in.sin_family = NGTCP2_AF_INET;
			out.in.sin_port = static_cast<uint16_t>((endpoint.Port >> 8) | (endpoint.Port << 8));
			std::memcpy(&out.in.sin_addr, endpoint.Address.data(), 4);
			return sizeof(out.in);
		}
	}

	// Everything ngtcp2-shaped, so that no vendor type reaches a public header.
	// `net/AGENTS.md`'s rule for asio, kept for this.
	namespace {
		// Counted draws under one seed, for `ConnectionSettings::ScheduleSeed`.
		struct ScheduleDraws {
			uint32_t Seed = 0;
			uint32_t Drawn = 0;
		};
	}

	struct Connection::Internals {
		ngtcp2_conn *Conn = nullptr;
		ngtcp2_callbacks Callbacks{};
		ngtcp2_settings Options{};
		// What `Options.rand_ctx` points at when the schedule is seeded.
		ScheduleDraws Schedule;
		ngtcp2_transport_params Params{};
		ngtcp2_path_storage Path{};
		ngtcp2_crypto_ctx InitialContext{};
		ngtcp2_crypto_ctx Context{};

		Tls Handshake;
		ConnectionSettings Config;
		std::vector<Arrival> Arrived;
		bool Server = false;
		bool ContextSet = false;
		ConnectionState Phase = ConnectionState::Handshaking;
		const char *Reason = "";

		// Whether the far end said, in as many words, that it does not speak
		// this. A Version Negotiation packet is the only thing that says so, and
		// keeping it apart from `Reason` is what lets a caller tell a refusal
		// from a timeout without parsing a string.
		bool Turned = false;

		// Whether it was for the application protocol, and the name the far end gave for
		// its own. See `Connection::OtherProtocol`.
		//@{
		bool OtherProtocol = false;
		std::string PeerProtocol;
		//@}
		ngtcp2_tstamp Last = STAMP_BASE;
		// Whether packets went out at `Last` that ngtcp2 does not pace yet.
		bool BurstOpen = false;

		// Whether the last write left nothing to say. Until something is queued,
		// something arrives or a timer falls due, the next one has nothing to
		// add and is skipped: a host flushes more than once a tick.
		bool Quiet = false;

		// One outbound stream per channel, opened lazily.
		//
		// **The chunks are a deque and never a vector**, and that is load-bearing
		// rather than a preference: ngtcp2 does not copy stream data, it keeps
		// pointers into what it was handed until the peer acknowledges it. A
		// container that moved its elements on a push or a pop would leave those
		// pointers aimed at freed memory, and the failure would be a corrupted
		// retransmission rather than a crash.
		struct Outbound {
			int64_t Stream = -1;
			std::deque<std::vector<std::byte>> Chunks;

			// The stream offset the front chunk starts at.
			uint64_t Base = 0;

			// The first chunk with bytes ngtcp2 has not been handed, and how many
			// of its bytes it has. Everything before it waits for the peer only,
			// and is not walked again for every packet.
			size_t NextChunk = 0;
			size_t NextOffset = 0;

			// The stream offset everything below which the peer has
			// acknowledged.
			uint64_t Acknowledged = 0;

			// The size of every chunk.
			uint64_t Queued = 0;

			// Whether the channel byte has been queued.
			bool Opened = false;

			void Push(std::vector<std::byte> chunk) {
				Queued += chunk.size();
				Chunks.push_back(std::move(chunk));
			}

			// Names what has not been handed over, from the first byte of it.
			//
			// @return How many of `pieces` were filled.
			size_t Gather(std::span<ngtcp2_vec> pieces) const {
				size_t count = 0;
				size_t from = NextOffset;
				for (size_t index = NextChunk; index < Chunks.size() && count < pieces.size(); index++) {
					const std::vector<std::byte> &chunk = Chunks[index];
					pieces[count].base =
						reinterpret_cast<uint8_t *>(const_cast<std::byte *>(chunk.data() + from));
					pieces[count].len = chunk.size() - from;
					count++;
					from = 0;
				}
				return count;
			}

			// Moves past bytes ngtcp2 took.
			void Submit(size_t bytes) {
				NextOffset += bytes;
				while (NextChunk < Chunks.size() && NextOffset >= Chunks[NextChunk].size()) {
					NextOffset -= Chunks[NextChunk].size();
					NextChunk++;
				}
			}
		};

		std::array<Outbound, MAXIMUM_CHANNELS> Channels;

		// The size of every chunk in `Channels`, against `MAXIMUM_BACKLOG_BYTES`.
		uint64_t Backlog = 0;
		std::map<int64_t, uint8_t> StreamChannel;

		// Where the next packet's scan for something to send starts.
		//
		// **Round-robin, and it is the point rather than a nicety.** Scanning
		// from zero every time lets the lowest-numbered channel with anything
		// queued take every packet, so a megabyte snapshot would still hold up a
		// door opening - through scheduling instead of through ordering, which
		// is the same stall wearing a different hat. Separate streams remove the
		// head-of-line blocking; taking turns is what makes the removal visible.
		uint8_t NextChannel = 0;

		// One inbound stream per stream the peer opened.
		struct Inbound {
			bool KnowsChannel = false;
			uint8_t Channel = 0;
			std::vector<std::byte> Bytes;
		};

		std::map<int64_t, Inbound> Reading;

		// Unreliable messages waiting for a packet with room.
		std::deque<std::vector<std::byte>> PendingDatagrams;
		uint64_t NextDatagramId = 1;
		size_t DroppedAtFlush = 0;

		// Handshake bytes handed to ngtcp2, kept alive for the connection.
		//
		// ngtcp2 does not copy CRYPTO data either, and a handshake is a few
		// kilobytes that live as long as the connection anyway - so this is a
		// deque that is never popped rather than a lifetime to reason about.
		std::deque<std::vector<std::byte>> CryptoHeld;

		std::vector<std::array<std::byte, CONNECTION_ID_BYTES>> Ids;
		// Packets written and not yet taken by the wire: `PacketSizes` of them,
		// end to end over the first `WrittenBytes` of `Written`.
		//@{
		std::vector<std::byte> Written;
		size_t WrittenBytes = 0;
		std::vector<size_t> PacketSizes;
		//@}

		// `PacketSizes` as views, for one `Transport::SendAll`.
		std::vector<std::span<const std::byte>> Packets;
		Statistics Counters;

		Internals(Tls::Role role, ConnectionSettings settings)
			: Handshake(role, settings.Tls), Config(std::move(settings)) {}

		~Internals() {
			if (Conn != nullptr) {
				ngtcp2_conn_del(Conn);
			}
		}

		// Moves the connection's clock on, never back, because ngtcp2 takes no
		// earlier time than the last.
		//
		// **All that is sent at one instant is one burst**, and the next packet's
		// time is set when the clock leaves it. Set after each flush, it held back
		// a later flush of the same tick: a client that acknowledges when it polls
		// sent its input a tick late, and dropped what was unreliable beside it.
		void MoveTo(double nowSeconds) {
			const ngtcp2_tstamp now = std::max(Last, Stamp(nowSeconds));
			if (BurstOpen && now > Last) {
				ngtcp2_conn_update_pkt_tx_time(Conn, Last);
				BurstOpen = false;
			}
			Last = now;
		}

		void Fail(const char *reason) {
			if (Phase != ConnectionState::Closed) {
				Phase = ConnectionState::Closed;
				Reason = reason;
				core::Metrics::Count("net.quic.failed", 1.0);

				// **The one place every QUIC teardown reason passes through.**
				// Without this line a connection that stops working produces one
				// counter tick and nothing that says whether the peer went away,
				// spoke the wrong version, or handed ngtcp2 something fatal.
				ENGINE_WARN("connection failed: {}", reason);
			}
		}

		// Sends the peer one CONNECTION_CLOSE that says why.
		//
		// **A goodbye is not a formality.** Skipping it makes a peer that left
		// politely indistinguishable from one that crashed, and costs the other end
		// a full idle timeout.
		void SendClose(const ngtcp2_ccerr &error, Transport &wire, const Endpoint &to) {
			std::vector<std::byte> packet(LargestPacket(Config));
			ngtcp2_pkt_info info{};
			const ngtcp2_ssize written = ngtcp2_conn_write_connection_close(
				Conn, nullptr, &info, reinterpret_cast<uint8_t *>(packet.data()), packet.size(), &error, Last
			);
			if (written <= 0) return;
			wire.Send(to, {packet.data(), static_cast<size_t>(written)});
			Counters.Sent++;
		}

		// Fills packets with what is queued, into `Written`.
		void WritePackets();

		// Forgets the first `taken` packets of `Written`.
		void ForgetPackets(size_t taken);

		// Installs one direction's keys at one level.
		int InstallKey(Level level, bool reading, std::span<const std::byte> secret);

		// Acts on everything the handshake asked for, in the order it asked.
		int ApplyHandshake();

		bool DeriveInitial(std::span<const std::byte> destination);
	};

	namespace {
		bool SetLocalParameters(ngtcp2_conn *conn, Connection::Internals *inside);

		Connection::Internals *Of(void *user) {
			return static_cast<Connection::Internals *>(user);
		}

		// --- the crypto callbacks, which are the whole seam ------------------

		int OnEncrypt(
			uint8_t *dest,
			const ngtcp2_crypto_aead *aead,
			const ngtcp2_crypto_aead_ctx *context,
			const uint8_t *plaintext,
			size_t plaintextLength,
			const uint8_t *nonce,
			size_t nonceLength,
			const uint8_t *associated,
			size_t associatedLength
		) {
			(void)aead;
			auto *key = static_cast<PacketCipher *>(context->native_handle);
			if (key == nullptr) {
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}
			const bool sealed = key->Seal(
				{reinterpret_cast<const std::byte *>(nonce), nonceLength},
				{reinterpret_cast<const std::byte *>(associated), associatedLength},
				{reinterpret_cast<const std::byte *>(plaintext), plaintextLength},
				{reinterpret_cast<std::byte *>(dest), plaintextLength + TAG_BYTES}
			);
			return sealed ? 0 : NGTCP2_ERR_CALLBACK_FAILURE;
		}

		int OnDecrypt(
			uint8_t *dest,
			const ngtcp2_crypto_aead *aead,
			const ngtcp2_crypto_aead_ctx *context,
			const uint8_t *ciphertext,
			size_t ciphertextLength,
			const uint8_t *nonce,
			size_t nonceLength,
			const uint8_t *associated,
			size_t associatedLength
		) {
			(void)aead;
			auto *key = static_cast<PacketCipher *>(context->native_handle);
			if (key == nullptr || ciphertextLength < TAG_BYTES) {
				return NGTCP2_ERR_DECRYPT;
			}
			const bool opened = key->Open(
				{reinterpret_cast<const std::byte *>(nonce), nonceLength},
				{reinterpret_cast<const std::byte *>(associated), associatedLength},
				{reinterpret_cast<const std::byte *>(ciphertext), ciphertextLength},
				{reinterpret_cast<std::byte *>(dest), ciphertextLength - TAG_BYTES}
			);
			// **`NGTCP2_ERR_DECRYPT` and not a callback failure.** A packet that
			// does not open is ordinary - it is somebody else's, or a forgery -
			// and ngtcp2 discards it and carries on; a callback failure would
			// tear the connection down, which is exactly what an attacker who can
			// write to this address would want.
			return opened ? 0 : NGTCP2_ERR_DECRYPT;
		}

		int OnHeaderMask(
			uint8_t *dest,
			const ngtcp2_crypto_cipher *cipher,
			const ngtcp2_crypto_cipher_ctx *context,
			const uint8_t *sample
		) {
			(void)cipher;
			auto *key = static_cast<HeaderMasker *>(context->native_handle);
			if (key == nullptr) {
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}
			const bool masked = key->Mask(
				{reinterpret_cast<const std::byte *>(sample), SAMPLE_BYTES},
				{reinterpret_cast<std::byte *>(dest), MASK_BYTES}
			);
			return masked ? 0 : NGTCP2_ERR_CALLBACK_FAILURE;
		}

		void OnDeleteAead(ngtcp2_conn *conn, ngtcp2_crypto_aead_ctx *context, void *user) {
			(void)conn;
			(void)user;
			delete static_cast<PacketCipher *>(context->native_handle);
			context->native_handle = nullptr;
		}

		void OnDeleteCipher(ngtcp2_conn *conn, ngtcp2_crypto_cipher_ctx *context, void *user) {
			(void)conn;
			(void)user;
			delete static_cast<HeaderMasker *>(context->native_handle);
			context->native_handle = nullptr;
		}

		void OnRandom(uint8_t *dest, size_t length, const ngtcp2_rand_ctx *context) {
			// ngtcp2 asks for these in a non-cryptographic context only, so a
			// lab may repeat them.
			if (auto *draws = static_cast<ScheduleDraws *>(context->native_handle)) {
				for (size_t index = 0; index < length; index++)
					dest[index] =
						static_cast<uint8_t>(core::Random::Bits(draws->Drawn++, draws->Seed) >> 24u);
				return;
			}
			if (!RandomBytes({reinterpret_cast<std::byte *>(dest), length})) {
				// There is no way to refuse from here - the signature returns
				// void - and returning predictable bytes would be worse than
				// anything this is used for. Zeroed and counted, and the
				// handshake that needed entropy has already refused.
				std::memset(dest, 0, length);
			}
		}

		int OnPathChallenge(ngtcp2_conn *conn, uint8_t *data, void *user) {
			(void)conn;
			(void)user;
			return RandomBytes({reinterpret_cast<std::byte *>(data), NGTCP2_PATH_CHALLENGE_DATALEN})
					   ? 0
					   : NGTCP2_ERR_CALLBACK_FAILURE;
		}

		int OnNewConnectionId(
			ngtcp2_conn *conn, ngtcp2_cid *cid, ngtcp2_stateless_reset_token *token, size_t length, void *user
		) {
			(void)conn;
			auto *inside = Of(user);
			if (length > NGTCP2_MAX_CIDLEN) {
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}
			if (!RandomBytes({reinterpret_cast<std::byte *>(cid->data), length}) ||
				!RandomBytes({reinterpret_cast<std::byte *>(token->data), sizeof(token->data)})) {
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}
			cid->datalen = length;

			if (length == CONNECTION_ID_BYTES) {
				std::array<std::byte, CONNECTION_ID_BYTES> copy{};
				std::memcpy(copy.data(), cid->data, CONNECTION_ID_BYTES);
				inside->Ids.push_back(copy);
			}
			return 0;
		}

		int OnRemoveConnectionId(ngtcp2_conn *conn, const ngtcp2_cid *cid, void *user) {
			(void)conn;
			auto *inside = Of(user);
			if (cid->datalen != CONNECTION_ID_BYTES) {
				return 0;
			}
			std::array<std::byte, CONNECTION_ID_BYTES> copy{};
			std::memcpy(copy.data(), cid->data, CONNECTION_ID_BYTES);
			inside->Ids.erase(std::remove(inside->Ids.begin(), inside->Ids.end(), copy), inside->Ids.end());
			return 0;
		}

		int OnUpdateKey(
			ngtcp2_conn *conn,
			uint8_t *readSecret,
			uint8_t *writeSecret,
			ngtcp2_crypto_aead_ctx *readContext,
			uint8_t *readIv,
			ngtcp2_crypto_aead_ctx *writeContext,
			uint8_t *writeIv,
			const uint8_t *currentRead,
			const uint8_t *currentWrite,
			size_t length,
			void *user
		) {
			(void)conn;
			auto *inside = Of(user);
			if (length != SECRET_BYTES) {
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}

			// RFC 9001 §6: the AEAD key and the IV are replaced and **the
			// header-protection key is not**. That asymmetry is why this
			// callback hands back two contexts and no cipher context.
			const auto next =
				[&](const uint8_t *current, uint8_t *secretOut, uint8_t *ivOut, ngtcp2_crypto_aead_ctx *out) {
					const auto secret =
						NextSecret({reinterpret_cast<const std::byte *>(current), SECRET_BYTES});
					std::memcpy(secretOut, secret.data(), SECRET_BYTES);

					const PacketKeys keys =
						DeriveKeys(secret, inside->Handshake.Suite(), inside->Handshake.Header());
					std::memcpy(ivOut, keys.Iv.data(), NONCE_BYTES);

					out->native_handle = new PacketCipher(inside->Handshake.Suite(), keys.KeySpan());
				};

			next(currentRead, readSecret, readIv, readContext);
			next(currentWrite, writeSecret, writeIv, writeContext);
			core::Metrics::Count("net.quic.key_update", 1.0);
			ENGINE_DEBUG("key phase updated in both directions");
			return 0;
		}

		// --- the handshake callbacks ------------------------------------------

		// Hands this end's transport parameters to the handshake.
		//
		// **Not at construction, and the reason is version information.** RFC
		// 9368's `version_information` parameter carries the version in force,
		// and ngtcp2 does not know it until the peer's first packet has settled
		// which one that is - so a set of parameters encoded any earlier carries
		// a chosen version of zero, which the far end rejects as malformed. That
		// is what this cost half an hour of the wrong hypothesis, and it is why
		// this happens in a callback rather than beside `ngtcp2_conn_server_new`.
		bool SetLocalParameters(ngtcp2_conn *conn, Connection::Internals *inside) {
			std::array<uint8_t, 512> encoded{};
			const ngtcp2_ssize written =
				ngtcp2_conn_encode_local_transport_params(conn, encoded.data(), encoded.size());
			if (written < 0) {
				return false;
			}
			inside->Handshake.SetTransportParameters(
				{reinterpret_cast<const std::byte *>(encoded.data()), static_cast<size_t>(written)}
			);
			return true;
		}

		int OnClientInitial(ngtcp2_conn *conn, void *user) {
			auto *inside = Of(user);

			const ngtcp2_cid *destination = ngtcp2_conn_get_dcid(conn);
			if (!inside->DeriveInitial(
					{reinterpret_cast<const std::byte *>(destination->data), destination->datalen}
				)) {
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}

			if (!SetLocalParameters(conn, inside)) {
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}

			if (!inside->Handshake.Begin()) {
				inside->Fail(inside->Handshake.Failure());
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}
			return inside->ApplyHandshake();
		}

		int OnRecvClientInitial(ngtcp2_conn *conn, const ngtcp2_cid *destination, void *user) {
			(void)conn;
			auto *inside = Of(user);
			return inside->DeriveInitial(
					   {reinterpret_cast<const std::byte *>(destination->data), destination->datalen}
				   )
					   ? 0
					   : NGTCP2_ERR_CALLBACK_FAILURE;
		}

		int OnRecvRetry(ngtcp2_conn *conn, const ngtcp2_pkt_hd *header, void *user) {
			(void)conn;
			auto *inside = Of(user);
			// A Retry restarts the Initial keys against the connection id the
			// server chose, which is what makes the old ones useless to anybody
			// who captured the first flight.
			return inside->DeriveInitial(
					   {reinterpret_cast<const std::byte *>(header->scid.data), header->scid.datalen}
				   )
					   ? 0
					   : NGTCP2_ERR_CALLBACK_FAILURE;
		}

		int OnRecvCrypto(
			ngtcp2_conn *conn,
			ngtcp2_encryption_level level,
			uint64_t offset,
			const uint8_t *data,
			size_t length,
			void *user
		) {
			(void)offset;
			auto *inside = Of(user);
			if (!inside->Handshake.Receive(
					LevelOf(level), {reinterpret_cast<const std::byte *>(data), length}
				)) {
				inside->Fail(inside->Handshake.Failure());
				// RFC 9001 §4.8: a TLS alert becomes a `CRYPTO_ERROR` of 0x100
				// plus the alert, so the peer is told what was wrong rather than
				// being left to guess at a closed connection.
				ngtcp2_conn_set_tls_error(
					conn, static_cast<int>(NGTCP2_CRYPTO_ERROR | inside->Handshake.Alert())
				);
				return NGTCP2_ERR_CRYPTO;
			}
			return inside->ApplyHandshake();
		}

		int OnHandshakeComplete(ngtcp2_conn *conn, void *user) {
			(void)conn;
			auto *inside = Of(user);
			inside->Phase = ConnectionState::Established;
			core::Metrics::Count("net.quic.established", 1.0);
			ENGINE_INFO("handshake complete");
			return 0;
		}

		// --- the traffic callbacks --------------------------------------------

		int OnRecvStreamData(
			ngtcp2_conn *conn,
			uint32_t flags,
			int64_t stream,
			uint64_t offset,
			const uint8_t *data,
			size_t length,
			void *user,
			void *streamUser
		) {
			(void)offset;
			(void)streamUser;
			auto *inside = Of(user);
			if (inside->Config.RawStreams) {
				const auto *first = reinterpret_cast<const std::byte *>(data);
				inside->Arrived.push_back(
					{0, true, {first, first + length}, stream, (flags & NGTCP2_STREAM_DATA_FLAG_FIN) != 0}
				);
				ngtcp2_conn_extend_max_stream_offset(conn, stream, length);
				ngtcp2_conn_extend_max_offset(conn, length);
				return 0;
			}
			auto &reading = inside->Reading[stream];

			// Read where it lies unless the front of a message already waits.
			// Most messages are whole in one frame and are copied once.
			std::span<const std::byte> bytes(reinterpret_cast<const std::byte *>(data), length);
			const bool joined = !reading.Bytes.empty();
			if (joined) {
				reading.Bytes.insert(reading.Bytes.end(), bytes.begin(), bytes.end());
				bytes = reading.Bytes;
			}

			// The channel is the first byte the stream ever carries. See
			// `Connection.hpp` on why it is stated rather than derived from the
			// stream id.
			if (!reading.KnowsChannel) {
				if (bytes.empty()) {
					return 0;
				}
				reading.Channel = static_cast<uint8_t>(bytes[0]);
				if (reading.Channel >= MAXIMUM_CHANNELS) {
					// A channel byte from the wire indexes an array, so it is
					// range-checked before the cast and refused rather than
					// clamped - the same rule `Packet::Read` keeps for its
					// channel byte.
					//
					// The refusal tears the whole connection down, so it says
					// which byte did it rather than leaving a peer that "just
					// disconnects".
					ENGINE_WARN(
						"stream channel {} is past the {} this build has; refusing the connection",
						reading.Channel,
						MAXIMUM_CHANNELS
					);
					return NGTCP2_ERR_CALLBACK_FAILURE;
				}
				reading.KnowsChannel = true;
				// The first byte is alone here: nothing is held before it is read.
				bytes = bytes.subspan(1);
			}

			// Length-framed messages, taken whole or held.
			size_t at = 0;
			while (bytes.size() - at >= LENGTH_BYTES) {
				size_t size = 0;
				for (size_t index = 0; index < LENGTH_BYTES; index++) {
					size = (size << 8) | static_cast<size_t>(bytes[at + index]);
				}
				if (size > inside->Config.MaximumMessageBytes) {
					// The length is the peer's and an allocation sized from it
					// would be the peer's too.
					ENGINE_WARN(
						"stream message claims {} bytes over the {} limit; refusing the connection",
						size,
						inside->Config.MaximumMessageBytes
					);
					return NGTCP2_ERR_CALLBACK_FAILURE;
				}
				if (bytes.size() - at - LENGTH_BYTES < size) {
					break;
				}
				const std::span<const std::byte> message = bytes.subspan(at + LENGTH_BYTES, size);
				inside->Arrived.push_back({reading.Channel, true, {message.begin(), message.end()}});
				at += LENGTH_BYTES + size;
			}
			if (!joined) {
				const std::span<const std::byte> rest = bytes.subspan(at);
				reading.Bytes.assign(rest.begin(), rest.end());
			} else if (at > 0) {
				reading.Bytes.erase(
					reading.Bytes.begin(), reading.Bytes.begin() + static_cast<std::ptrdiff_t>(at)
				);
			}

			// Flow control only reopens for bytes that were consumed, which is
			// what makes it back-pressure rather than a formality.
			ngtcp2_conn_extend_max_stream_offset(conn, stream, length);
			ngtcp2_conn_extend_max_offset(conn, length);
			return 0;
		}

		int OnStreamClose(
			ngtcp2_conn *conn,
			uint32_t flags,
			int64_t stream,
			uint64_t readError,
			uint64_t writeError,
			void *user,
			void *streamUser
		) {
			(void)conn;
			(void)flags;
			(void)readError;
			(void)writeError;
			(void)streamUser;
			auto *inside = Of(user);
			inside->Reading.erase(stream);
			return 0;
		}

		int OnAckedStreamData(
			ngtcp2_conn *conn, int64_t stream, uint64_t offset, uint64_t length, void *user, void *streamUser
		) {
			(void)conn;
			(void)streamUser;
			auto *inside = Of(user);
			const auto found = inside->StreamChannel.find(stream);
			if (found == inside->StreamChannel.end()) {
				return 0;
			}

			auto &channel = inside->Channels[found->second];
			channel.Acknowledged = std::max(channel.Acknowledged, offset + length);

			// Only whole chunks are released, because a chunk is what ngtcp2 was
			// given a pointer to.
			while (!channel.Chunks.empty() &&
				   channel.Base + channel.Chunks.front().size() <= channel.Acknowledged) {
				const size_t size = channel.Chunks.front().size();
				channel.Base += size;
				channel.Queued -= size;
				inside->Backlog -= size;
				channel.Chunks.pop_front();
				// Only what was handed over is acknowledged, so the cursor is past it.
				channel.NextChunk--;
			}
			return 0;
		}

		int
		OnRecvDatagram(ngtcp2_conn *conn, uint32_t flags, const uint8_t *data, size_t length, void *user) {
			(void)conn;
			(void)flags;
			auto *inside = Of(user);
			if (length < 1) {
				return 0;
			}
			if (inside->Config.RawStreams) {
				const auto *first = reinterpret_cast<const std::byte *>(data);
				inside->Arrived.push_back({0, false, {first, first + length}});
				return 0;
			}
			const auto channel = static_cast<uint8_t>(data[0]);
			if (channel >= MAXIMUM_CHANNELS) {
				ENGINE_WARN(
					"datagram channel {} is past the {} this build has; refusing the connection",
					channel,
					MAXIMUM_CHANNELS
				);
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}
			inside->Arrived.push_back(
				{channel,
				 false,
				 {reinterpret_cast<const std::byte *>(data) + 1,
				  reinterpret_cast<const std::byte *>(data) + length}}
			);
			return 0;
		}

		int OnAckDatagram(ngtcp2_conn *conn, uint64_t id, void *user) {
			(void)conn;
			(void)id;
			// **The counter D00014 says the hand-rolled stack cannot have.** A
			// DATAGRAM frame is never retransmitted and its containing packet is
			// still acknowledged, so unreliable traffic reports its own delivery.
			Of(user)->Counters.DatagramsAcknowledged++;
			return 0;
		}

		int OnLostDatagram(ngtcp2_conn *conn, uint64_t id, void *user) {
			(void)conn;
			(void)id;
			Of(user)->Counters.DatagramsLost++;
			return 0;
		}
	}

	bool Connection::Internals::DeriveInitial(std::span<const std::byte> destination) {
		const InitialKeys keys = DeriveInitialKeys(destination);
		const PacketKeys &reading = Server ? keys.Client : keys.Server;
		const PacketKeys &writing = Server ? keys.Server : keys.Client;

		InitialContext.aead.native_handle = const_cast<int *>(&SUITE_TAG);
		InitialContext.aead.max_overhead = TAG_BYTES;
		InitialContext.md.native_handle = const_cast<int *>(&SUITE_TAG);
		InitialContext.hp.native_handle = const_cast<int *>(&SUITE_TAG);
		InitialContext.max_encryption = EncryptionLimit(Aead::Aes128Gcm);
		InitialContext.max_decryption_failure = DecryptionFailureLimit(Aead::Aes128Gcm);
		ngtcp2_conn_set_initial_crypto_ctx(Conn, &InitialContext);

		const auto aead = [](const PacketKeys &from) {
			return new PacketCipher(Aead::Aes128Gcm, from.KeySpan());
		};
		const auto header = [](const PacketKeys &from) {
			return new HeaderMasker(HeaderCipher::Aes128, from.HeaderKeySpan());
		};

		ngtcp2_crypto_aead_ctx readAead{aead(reading)};
		ngtcp2_crypto_cipher_ctx readHeader{header(reading)};
		ngtcp2_crypto_aead_ctx writeAead{aead(writing)};
		ngtcp2_crypto_cipher_ctx writeHeader{header(writing)};

		return ngtcp2_conn_install_initial_key(
				   Conn,
				   &readAead,
				   reinterpret_cast<const uint8_t *>(reading.Iv.data()),
				   &readHeader,
				   &writeAead,
				   reinterpret_cast<const uint8_t *>(writing.Iv.data()),
				   &writeHeader,
				   NONCE_BYTES
			   ) == 0;
	}

	int Connection::Internals::InstallKey(Level level, bool reading, std::span<const std::byte> secret) {
		if (!ContextSet) {
			// The negotiated suite is known from the ServerHello onwards, which
			// is before any key at this level is installed. ngtcp2 needs it to
			// size its own buffers, so it is set once and never changed.
			Context.aead.native_handle = const_cast<int *>(&SUITE_TAG);
			Context.aead.max_overhead = TAG_BYTES;
			Context.md.native_handle = const_cast<int *>(&SUITE_TAG);
			Context.hp.native_handle = const_cast<int *>(&SUITE_TAG);
			Context.max_encryption = EncryptionLimit(Handshake.Suite());
			Context.max_decryption_failure = DecryptionFailureLimit(Handshake.Suite());
			ngtcp2_conn_set_crypto_ctx(Conn, &Context);
			ContextSet = true;
		}

		const PacketKeys keys = DeriveKeys(secret, Handshake.Suite(), Handshake.Header());

		ngtcp2_crypto_aead_ctx aeadContext{new PacketCipher(Handshake.Suite(), keys.KeySpan())};
		ngtcp2_crypto_cipher_ctx headerContext{new HeaderMasker(Handshake.Header(), keys.HeaderKeySpan())};
		const auto *iv = reinterpret_cast<const uint8_t *>(keys.Iv.data());

		int result = 0;
		if (level == Level::Handshake) {
			result = reading ? ngtcp2_conn_install_rx_handshake_key(
								   Conn, &aeadContext, iv, NONCE_BYTES, &headerContext
							   )
							 : ngtcp2_conn_install_tx_handshake_key(
								   Conn, &aeadContext, iv, NONCE_BYTES, &headerContext
							   );
		} else {
			const auto *material = reinterpret_cast<const uint8_t *>(secret.data());
			result = reading
						 ? ngtcp2_conn_install_rx_key(
							   Conn, material, secret.size(), &aeadContext, iv, NONCE_BYTES, &headerContext
						   )
						 : ngtcp2_conn_install_tx_key(
							   Conn, material, secret.size(), &aeadContext, iv, NONCE_BYTES, &headerContext
						   );
		}
		return result == 0 ? 0 : NGTCP2_ERR_CALLBACK_FAILURE;
	}

	int Connection::Internals::ApplyHandshake() {
		for (const Tls::Event &event : Handshake.Pending()) {
			switch (event.What) {
			case Tls::Event::Kind::Send: {
				// Kept alive for the connection: ngtcp2 holds the pointer until
				// the peer acknowledges it, and a handshake is a few kilobytes.
				CryptoHeld.push_back(event.Bytes);
				const std::vector<std::byte> &held = CryptoHeld.back();
				if (ngtcp2_conn_submit_crypto_data(
						Conn, LevelOf(event.At), reinterpret_cast<const uint8_t *>(held.data()), held.size()
					) != 0) {
					return NGTCP2_ERR_CALLBACK_FAILURE;
				}
				break;
			}
			case Tls::Event::Kind::ReadKey: {
				const int result = InstallKey(event.At, true, event.Secret);
				if (result != 0) {
					return result;
				}
				break;
			}
			case Tls::Event::Kind::WriteKey: {
				const int result = InstallKey(event.At, false, event.Secret);
				if (result != 0) {
					return result;
				}
				break;
			}
			case Tls::Event::Kind::PeerParameters:
				if (const int rv = ngtcp2_conn_decode_and_set_remote_transport_params(
						Conn, reinterpret_cast<const uint8_t *>(event.Bytes.data()), event.Bytes.size()
					);
					rv != 0) {
					Fail("the peer's transport parameters were refused");
					return NGTCP2_ERR_TRANSPORT_PARAM;
				}
				break;
			case Tls::Event::Kind::Complete:
				ngtcp2_conn_tls_handshake_completed(Conn);
				break;
			}
		}
		Handshake.ClearPending();

		// A server's flight waits for its own transport parameters, and those
		// wait for the client's - see `Tls::NeedsParameters`. The peer's have
		// just been applied above, so this is the first moment ngtcp2 can encode
		// a set with a version in it.
		if (Handshake.NeedsParameters()) {
			if (!SetLocalParameters(Conn, this) || !Handshake.Resume()) {
				Fail(Handshake.Failure());
				return NGTCP2_ERR_CALLBACK_FAILURE;
			}
			return ApplyHandshake();
		}
		return 0;
	}

	// --- construction --------------------------------------------------------

	Connection::Connection(Transport &transport, const Endpoint &peer) : Wire(&transport), Address(peer) {}

	Connection::~Connection() = default;

	std::span<const Arrival> Connection::Inbound() const {
		return Inside->Arrived;
	}

	namespace {
		// Everything both ends set the same way.
		void FillCallbacks(ngtcp2_callbacks &callbacks, bool server) {
			callbacks.recv_crypto_data = OnRecvCrypto;
			callbacks.handshake_completed = OnHandshakeComplete;
			callbacks.encrypt = OnEncrypt;
			callbacks.decrypt = OnDecrypt;
			callbacks.hp_mask = OnHeaderMask;
			callbacks.recv_stream_data = OnRecvStreamData;
			callbacks.acked_stream_data_offset = OnAckedStreamData;
			callbacks.stream_close2 = OnStreamClose;
			callbacks.rand = OnRandom;
			callbacks.get_new_connection_id2 = OnNewConnectionId;
			callbacks.remove_connection_id = OnRemoveConnectionId;
			callbacks.update_key = OnUpdateKey;
			callbacks.delete_crypto_aead_ctx = OnDeleteAead;
			callbacks.delete_crypto_cipher_ctx = OnDeleteCipher;
			callbacks.get_path_challenge_data = OnPathChallenge;
			callbacks.recv_datagram = OnRecvDatagram;
			callbacks.ack_datagram = OnAckDatagram;
			callbacks.lost_datagram = OnLostDatagram;
			if (server) {
				callbacks.recv_client_initial = OnRecvClientInitial;
			} else {
				callbacks.client_initial = OnClientInitial;
				callbacks.recv_retry = OnRecvRetry;
			}
		}

		void FillParameters(ngtcp2_transport_params &params, const ConnectionSettings &settings) {
			ngtcp2_transport_params_default(&params);
			params.initial_max_stream_data_uni = settings.MaximumStreamData;
			params.initial_max_stream_data_bidi_local = settings.MaximumStreamData;
			params.initial_max_stream_data_bidi_remote = settings.MaximumStreamData;
			params.initial_max_data = settings.MaximumConnectionData;
			params.initial_max_streams_uni = MAXIMUM_CHANNELS;
			params.initial_max_streams_bidi = settings.RawStreams ? 1 : 0;
			params.max_idle_timeout = settings.IdleTimeoutMilliseconds * NGTCP2_MILLISECONDS;
			params.max_udp_payload_size = LargestPacket(settings);
			// Nothing here migrates: one `Connection` is one peer at one
			// address, and a session that moved would be a new one.
			params.disable_active_migration = 1;
			params.max_datagram_frame_size = settings.AllowUnreliable ? LargestPacket(settings) : 0;
		}

		void FillOptions(ngtcp2_settings &options, const ConnectionSettings &settings, double nowSeconds) {
			ngtcp2_settings_default(&options);
			options.initial_ts = Stamp(nowSeconds);
			options.max_tx_udp_payload_size = LargestPacket(settings);
			// No probing beyond what the transport will carry. `Transport`
			// refuses an oversized datagram outright rather than fragmenting, so
			// a probe above its maximum would measure the wrong thing.
			options.no_pmtud = 1;
			// The library otherwise stays at 1200 bytes until it has probed for more, and a wrapped
			// datagram is larger. Browsers open at this size too.
			options.no_tx_udp_payload_size_shaping = settings.RawStreams ? 1 : 0;
			options.handshake_timeout = ConnectionSettings::HANDSHAKE_TIMEOUT_SECONDS * NGTCP2_SECONDS;
			// BBR rather than the default Cubic: a loss-based window reads random
			// loss as congestion and collapses on a lossy player link. See AGENTS.md.
			options.cc_algo = NGTCP2_CC_ALGO_BBR;
		}

		bool RandomConnectionId(ngtcp2_cid &cid) {
			std::array<std::byte, CONNECTION_ID_BYTES> bytes{};
			if (!RandomBytes(bytes)) {
				return false;
			}
			std::memcpy(cid.data, bytes.data(), CONNECTION_ID_BYTES);
			cid.datalen = CONNECTION_ID_BYTES;
			return true;
		}
	}

	std::unique_ptr<Connection> Connection::Connect(
		Transport &transport, const Endpoint &peer, double nowSeconds, ConnectionSettings settings
	) {
		if (!peer.IsValid()) {
			return nullptr;
		}

		std::unique_ptr<Connection> connection(new Connection(transport, peer));
		connection->Inside = std::make_unique<Internals>(Tls::Role::Client, settings);
		Internals &inside = *connection->Inside;
		inside.Server = false;
		if (inside.Handshake.Failed()) {
			return nullptr;
		}

		ngtcp2_cid local{};
		ngtcp2_cid remote{};
		if (!RandomConnectionId(local) || !RandomConnectionId(remote)) {
			return nullptr;
		}
		if (inside.Config.RawStreams) {
			// As a browser has them: no id of its own, and a longer first one for the server.
			local.datalen = 0;
			remote.datalen = 16;
			if (!RandomBytes({reinterpret_cast<std::byte *>(remote.data), remote.datalen})) return nullptr;
		}

		FillCallbacks(inside.Callbacks, false);
		FillParameters(inside.Params, inside.Config);
		FillOptions(inside.Options, inside.Config, nowSeconds);
		if (inside.Config.ScheduleSeed != 0) {
			inside.Schedule.Seed = inside.Config.ScheduleSeed;
			inside.Options.rand_ctx.native_handle = &inside.Schedule;
		}

		ngtcp2_sockaddr_union localAddress{};
		ngtcp2_sockaddr_union remoteAddress{};
		const ngtcp2_socklen localLength = ToSockaddr(Endpoint{{}, 0, peer.Family}, localAddress);
		const ngtcp2_socklen remoteLength = ToSockaddr(peer, remoteAddress);
		ngtcp2_path_storage_init(
			&inside.Path,
			reinterpret_cast<const ngtcp2_sockaddr *>(&localAddress),
			localLength,
			reinterpret_cast<const ngtcp2_sockaddr *>(&remoteAddress),
			remoteLength,
			nullptr
		);

		if (ngtcp2_conn_client_new(
				&inside.Conn,
				&remote,
				&local,
				&inside.Path.path,
				VERSION,
				&inside.Callbacks,
				&inside.Options,
				&inside.Params,
				nullptr,
				&inside
			) != 0) {
			return nullptr;
		}

		// RFC 9001 §5.8's fixed key, which is public: the tag says a Retry was
		// made by somebody who saw this client's first packet and nothing more.
		// Without it installed every Retry fails and the connection with it.
		ngtcp2_crypto_aead retryAead{const_cast<int *>(&SUITE_TAG), TAG_BYTES};
		ngtcp2_crypto_aead_ctx retryContext{
			new PacketCipher(Aead::Aes128Gcm, std::as_bytes(std::span(RETRY_KEY)))
		};
		ngtcp2_conn_set_retry_aead(inside.Conn, &retryAead, &retryContext);

		if (local.datalen == CONNECTION_ID_BYTES) {
			std::array<std::byte, CONNECTION_ID_BYTES> id{};
			std::memcpy(id.data(), local.data, CONNECTION_ID_BYTES);
			inside.Ids.push_back(id);
		}
		inside.Last = Stamp(nowSeconds);
		return connection;
	}

	std::unique_ptr<Connection> Connection::Accept(
		Transport &transport,
		const Endpoint &peer,
		std::span<const std::byte> datagram,
		double nowSeconds,
		ConnectionSettings settings,
		const std::optional<RetryAnswer> &retried
	) {
		if (!peer.IsValid() || (!settings.Tls.HasSeed && settings.Tls.Certificate == nullptr)) {
			return nullptr;
		}

		ngtcp2_pkt_hd header{};
		if (ngtcp2_accept(&header, reinterpret_cast<const uint8_t *>(datagram.data()), datagram.size()) !=
			0) {
			return nullptr;
		}

		std::unique_ptr<Connection> connection(new Connection(transport, peer));
		connection->Inside = std::make_unique<Internals>(Tls::Role::Server, settings);
		Internals &inside = *connection->Inside;
		inside.Server = true;
		if (inside.Handshake.Failed()) {
			return nullptr;
		}

		ngtcp2_cid local{};
		if (!RandomConnectionId(local)) {
			return nullptr;
		}

		FillCallbacks(inside.Callbacks, true);
		FillParameters(inside.Params, inside.Config);
		FillOptions(inside.Options, inside.Config, nowSeconds);
		if (inside.Config.ScheduleSeed != 0) {
			inside.Schedule.Seed = inside.Config.ScheduleSeed;
			inside.Options.rand_ctx.native_handle = &inside.Schedule;
		}

		// **The client's original destination connection id goes in the
		// parameters and is checked by the client.** It is what binds the
		// server's answer to the packet the client actually sent, and leaving it
		// out would let anything on the path substitute its own.
		inside.Params.original_dcid = header.dcid;
		inside.Params.original_dcid_present = 1;
		if (retried.has_value()) {
			// The client checks both: the id it opened with and the id the Retry
			// gave it. The token is handed over because ngtcp2 drops any later
			// Initial that does not repeat it.
			ngtcp2_cid_init(
				&inside.Params.original_dcid,
				reinterpret_cast<const uint8_t *>(retried->Original.data()),
				std::min(retried->OriginalBytes, retried->Original.size())
			);
			inside.Params.retry_scid = header.dcid;
			inside.Params.retry_scid_present = 1;
			inside.Options.token = header.token;
			inside.Options.tokenlen = header.tokenlen;
			inside.Options.token_type = NGTCP2_TOKEN_TYPE_RETRY;
		}

		ngtcp2_sockaddr_union localAddress{};
		ngtcp2_sockaddr_union remoteAddress{};
		const ngtcp2_socklen localLength = ToSockaddr(Endpoint{{}, 0, peer.Family}, localAddress);
		const ngtcp2_socklen remoteLength = ToSockaddr(peer, remoteAddress);
		ngtcp2_path_storage_init(
			&inside.Path,
			reinterpret_cast<const ngtcp2_sockaddr *>(&localAddress),
			localLength,
			reinterpret_cast<const ngtcp2_sockaddr *>(&remoteAddress),
			remoteLength,
			nullptr
		);

		if (ngtcp2_conn_server_new(
				&inside.Conn,
				&header.scid,
				&local,
				&inside.Path.path,
				header.version,
				&inside.Callbacks,
				&inside.Options,
				&inside.Params,
				nullptr,
				&inside
			) != 0) {
			return nullptr;
		}

		std::array<std::byte, CONNECTION_ID_BYTES> id{};
		std::memcpy(id.data(), local.data, CONNECTION_ID_BYTES);
		inside.Ids.push_back(id);
		if (header.dcid.datalen == CONNECTION_ID_BYTES) {
			// The id the client addressed, too. It repeats its Initial under that
			// one until it hears an answer, and a repeat nobody claims stands up
			// a second connection in a second slot.
			std::memcpy(id.data(), header.dcid.data, CONNECTION_ID_BYTES);
			inside.Ids.push_back(id);
		}
		inside.Last = Stamp(nowSeconds);

		if (!connection->Receive(datagram, nowSeconds)) {
			return nullptr;
		}
		return connection;
	}

	// --- traffic -------------------------------------------------------------

	bool Connection::Receive(std::span<const std::byte> datagram, double nowSeconds) {
		ENGINE_PROFILE_CAT("quic::Connection::Receive", core::ProfileCategory::Network);

		Internals &inside = *Inside;
		if (inside.Conn == nullptr || inside.Phase == ConnectionState::Closed) {
			return false;
		}

		// ngtcp2 requires a non-decreasing timestamp, and a caller passing the
		// tick's time gives one - the clamp is here so that a caller which
		// receives twice inside one tick, or hands over a slightly older number,
		// gets a refusal from nothing.
		inside.MoveTo(nowSeconds);
		inside.Quiet = false;

		ngtcp2_pkt_info info{};
		const int result = ngtcp2_conn_read_pkt(
			inside.Conn,
			&inside.Path.path,
			&info,
			reinterpret_cast<const uint8_t *>(datagram.data()),
			datagram.size(),
			inside.Last
		);
		if (result == 0) {
			return true;
		}

		inside.Counters.Refused++;
		switch (result) {
		case NGTCP2_ERR_DRAINING:
		case NGTCP2_ERR_DROP_CONN:
			if (const ngtcp2_ccerr *said = ngtcp2_conn_get_ccerr(inside.Conn);
				said->type == NGTCP2_CCERR_TYPE_TRANSPORT &&
				said->error_code == (NGTCP2_CRYPTO_ERROR | Tls::ALERT_NO_APPLICATION_PROTOCOL)) {
				inside.Turned = true;
				inside.OtherProtocol = true;
				// A stranger's bytes, bound for a log and a screen.
				const std::span<const uint8_t> reason(said->reason, said->reasonlen);
				const bool plain = std::ranges::all_of(reason, [](uint8_t letter) {
					return letter > 0x20 && letter < 0x7f;
				});
				if (plain && reason.size() <= MAXIMUM_PROTOCOL_NAME)
					inside.PeerProtocol.assign(reason.begin(), reason.end());
				inside.Fail("the peer speaks another version of the protocol");
				break;
			}
			inside.Phase = ConnectionState::Closed;
			inside.Reason = "the peer closed the connection";
			ENGINE_INFO("the peer closed the connection");
			break;
		case NGTCP2_ERR_CRYPTO: {
			// `OnRecvCrypto` has failed this connection. The peer hears of it here,
			// because nothing may be sent from inside a callback.
			ngtcp2_ccerr error{};
			// The one refusal a person can act on carries what this end speaks.
			const std::string &speaks = inside.Config.Tls.Protocol;
			const bool other = inside.Handshake.Alert() == Tls::ALERT_NO_APPLICATION_PROTOCOL;
			ngtcp2_ccerr_set_tls_alert(
				&error,
				inside.Handshake.Alert(),
				other ? reinterpret_cast<const uint8_t *>(speaks.data()) : nullptr,
				other ? std::min(speaks.size(), MAXIMUM_PROTOCOL_NAME) : 0
			);
			inside.SendClose(error, *Wire, Address);
			break;
		}
		case NGTCP2_ERR_RETRY:
			// A server asking for address validation. Handled by the layer that
			// owns the socket, which is the only one that can answer without
			// remembering anything - `net/AGENTS.md`'s zero-bytes rule.
			break;
		case NGTCP2_ERR_RECV_VERSION_NEGOTIATION:
			// **An explicit refusal, and the reason it is worth one round trip.**
			// The far end listed the versions it speaks and none of them is
			// ours, so waiting out a handshake timeout would learn nothing this
			// packet has not already said. A caller reads `Refused` and falls
			// back now rather than in three seconds.
			inside.Turned = true;
			inside.Fail("the peer speaks no QUIC version this build offers");
			break;
		default:
			if (ngtcp2_err_is_fatal(result)) {
				inside.Fail(ngtcp2_strerror(result));
			}
			break;
		}
		return false;
	}

	int64_t Connection::UseTwoWayStream(uint8_t channel, int64_t stream) {
		Internals &inside = *Inside;
		if (!inside.Config.RawStreams || channel >= MAXIMUM_CHANNELS || inside.Conn == nullptr ||
			inside.Channels[channel].Stream >= 0)
			return -1;
		if (stream < 0) {
			if (ngtcp2_conn_open_bidi_stream(inside.Conn, &stream, nullptr) != 0) return -1;
		} else if (ngtcp2_is_bidi_stream(stream) == 0 ||
				   ngtcp2_conn_is_local_stream2(inside.Conn, stream) != 0) {
			return -1;
		}
		inside.Channels[channel].Stream = stream;
		inside.StreamChannel[stream] = channel;
		return stream;
	}

	bool Connection::Send(uint8_t channel, std::span<const std::byte> message, double nowSeconds) {
		(void)nowSeconds;
		Internals &inside = *Inside;
		if (channel >= MAXIMUM_CHANNELS || inside.Conn == nullptr) {
			return false;
		}
		if (inside.Phase != ConnectionState::Handshaking && inside.Phase != ConnectionState::Established) {
			return false;
		}
		if (message.size() > inside.Config.MaximumMessageBytes) {
			return false;
		}
		if (inside.Backlog + message.size() > MAXIMUM_BACKLOG_BYTES) {
			core::Metrics::Count("net.quic.backlog_refused", 1.0);
			ENGINE_WARN_EVERY(
				1.0, "the peer is {} bytes behind; refusing more until it catches up", inside.Backlog
			);
			return false;
		}

		auto &outbound = inside.Channels[channel];
		if (inside.Config.RawStreams) {
			if (message.empty()) return true;
			inside.Backlog += message.size();
			outbound.Push({message.begin(), message.end()});
			inside.Quiet = false;
			inside.Counters.Messages++;
			return true;
		}
		if (!outbound.Opened) {
			// The channel byte, once, before anything else on this stream.
			outbound.Push({static_cast<std::byte>(channel)});
			outbound.Opened = true;
			inside.Backlog += 1;
		}

		std::array<std::byte, LENGTH_BYTES> prefix{};
		for (size_t index = 0; index < LENGTH_BYTES; index++) {
			const auto shift = static_cast<unsigned>(8 * (LENGTH_BYTES - 1 - index));
			prefix[index] = static_cast<std::byte>((message.size() >> shift) & 0xff);
		}
		std::vector<std::byte> framed;
		framed.reserve(LENGTH_BYTES + message.size());
		framed.insert(framed.end(), prefix.begin(), prefix.end());
		framed.insert(framed.end(), message.begin(), message.end());
		inside.Backlog += framed.size();
		outbound.Push(std::move(framed));
		inside.Quiet = false;
		inside.Counters.Messages++;
		return true;
	}

	bool Connection::SendUnreliable(uint8_t channel, std::span<const std::byte> message, double nowSeconds) {
		(void)nowSeconds;
		Internals &inside = *Inside;
		if (channel >= MAXIMUM_CHANNELS || inside.Conn == nullptr || !inside.Config.AllowUnreliable) {
			return false;
		}
		if (inside.Phase != ConnectionState::Established) {
			// An unreliable message before the handshake has nowhere to go and
			// nothing would resend it, so it is refused rather than queued into a
			// backlog that arrives all at once.
			inside.Counters.DatagramsRefused++;
			return false;
		}

		// The peer states the largest DATAGRAM *frame* it will take, tag and
		// length field included, so sixteen bytes come off the top for the frame
		// header before a payload is measured against it.
		const ngtcp2_transport_params *remote = ngtcp2_conn_get_remote_transport_params(inside.Conn);
		const uint64_t frame = remote != nullptr ? remote->max_datagram_frame_size : 0;
		const uint64_t room = frame > 16 ? frame - 16 : 0;
		if (room == 0 || message.size() + 1 > room) {
			// Refused whole rather than fragmented, for `Transport`'s reason: a
			// fragmented datagram is lost entirely when any one fragment is.
			inside.Counters.DatagramsRefused++;
			return false;
		}

		std::vector<std::byte> framed;
		framed.reserve(1 + message.size());
		if (!inside.Config.RawStreams) framed.push_back(static_cast<std::byte>(channel));
		framed.insert(framed.end(), message.begin(), message.end());
		inside.PendingDatagrams.push_back(std::move(framed));
		inside.Quiet = false;
		return true;
	}

	size_t Connection::Flush(double nowSeconds) {
		Write(nowSeconds);
		return SendWritten();
	}

	void Connection::Write(double nowSeconds) {
		ENGINE_PROFILE_CAT("quic::Connection::Write", core::ProfileCategory::Network);

		Internals &inside = *Inside;
		inside.DroppedAtFlush = 0;
		if (inside.Conn == nullptr || inside.Phase == ConnectionState::Closed) {
			inside.ForgetPackets(inside.PacketSizes.size());
			return;
		}
		inside.MoveTo(nowSeconds);

		// The expiry timer is driven off the tick rather than off a thread, which
		// is the whole reason ngtcp2 was the library.
		if (ngtcp2_conn_get_expiry(inside.Conn) <= inside.Last) {
			inside.Quiet = false;
			const int result = ngtcp2_conn_handle_expiry(inside.Conn, inside.Last);
			if (result != 0) {
				inside.Fail(ngtcp2_strerror(result));
				return;
			}
		}
		if (inside.Quiet) return;

		// Open a stream for every channel that has something and does not have
		// one yet. Before the handshake there is no credit, so this simply does
		// not succeed and the bytes wait.
		for (uint8_t channel = 0; channel < MAXIMUM_CHANNELS; channel++) {
			auto &outbound = inside.Channels[channel];
			if (outbound.Stream >= 0 || outbound.Chunks.empty()) {
				continue;
			}
			int64_t stream = -1;
			if (ngtcp2_conn_open_uni_stream(inside.Conn, &stream, nullptr) == 0) {
				outbound.Stream = stream;
				inside.StreamChannel[stream] = channel;
			}
		}

		// **Nothing new while packets still wait for the wire.** They hold older
		// packet numbers, and a wire that would not take them takes no more.
		if (inside.PacketSizes.empty()) inside.WritePackets();

		// **Anything unreliable that did not fit is dropped rather than held.**
		// A late position update is worse than a dropped one, because the next
		// is already on its way and is more correct than the one being waited
		// for - which is the same sentence `net/AGENTS.md` writes about the
		// stale rule, arriving here as a queue that never carries over.
		if (!inside.PendingDatagrams.empty()) {
			inside.DroppedAtFlush = inside.PendingDatagrams.size();
			inside.Counters.DatagramsRefused += static_cast<uint64_t>(inside.PendingDatagrams.size());
			inside.PendingDatagrams.clear();
		}

		inside.BurstOpen = true;
		if (inside.Phase == ConnectionState::Closing && ngtcp2_conn_in_draining_period(inside.Conn)) {
			inside.Phase = ConnectionState::Closed;
		}
	}

	void Connection::Internals::WritePackets() {
		// Which kind of data goes next.
		//
		// **Control streams before unreliable messages.** Every channel not marked
		// bulk carries something small whose delay is visible - an input, an
		// acknowledgement, a portal handoff message - while a lost or late
		// unreliable message is replaced by the next one. Draining every queued
		// datagram first let a congested window go entirely to deltas, and a
		// control message waited seconds behind them under loss.
		//
		// **Bulk streams take turns with unreliable messages**, so neither a join
		// snapshot nor the deltas beside it can hold the other still. A turn ends
		// when something of it went out and not when it was offered, or a kind
		// that never fits behind the other would lose every turn. A channel
		// blocked on the peer's window is skipped for the rest of this flush
		// rather than ending it for every other channel.
		std::array<bool, MAXIMUM_CHANNELS> blocked{};
		bool datagramTurn = true;
		const auto bulk = [this](uint8_t channel) { return (Config.BulkChannels >> channel & 1u) != 0; };

		// **A packet is filled before it is sealed.** Each one costs a seal, a
		// header, a tag and its share of a system call whatever it carries, so
		// ngtcp2 is told that more may come and closes a packet when nothing
		// else fits or nothing else waits. Not during the handshake, whose
		// packets are padded and joined by rules of their own.
		const bool filling = Phase == ConnectionState::Established;
		const size_t room = LargestPacket(Config);

		// Whether ngtcp2 holds an unfinished packet at the end of `Written`. It
		// then takes no other call and no other buffer until that one is closed.
		bool unfinished = false;
		ngtcp2_pkt_info info{};
		Quiet = false;

		while (unfinished || PacketSizes.size() < MAXIMUM_PACKETS_PER_FLUSH) {
			if (!unfinished) {
				info = {};
				const size_t needed = WrittenBytes + room;
				if (Written.size() < needed) Written.resize(needed);
			}
			auto *const packet = reinterpret_cast<uint8_t *>(Written.data() + WrittenBytes);

			// One stream per call, round-robined by taking the first with
			// unsubmitted bytes among the channels of one priority. ngtcp2 packs
			// what it can and reports how much of the vector it took.
			std::array<ngtcp2_vec, MAXIMUM_PIECES> pieces{};
			size_t count = 0;
			uint8_t chosen = 0;
			const auto pick = [&](bool bulkChannels) {
				for (uint8_t step = 0; step < MAXIMUM_CHANNELS && count == 0; step++) {
					const auto channel = static_cast<uint8_t>((NextChannel + step) % MAXIMUM_CHANNELS);
					const Outbound &outbound = Channels[channel];
					if (outbound.Stream < 0 || blocked[channel] || bulk(channel) != bulkChannels) {
						continue;
					}
					count = outbound.Gather(pieces);
					chosen = channel;
				}
			};
			pick(false);
			bool sendDatagram = false;
			if (count == 0) {
				pick(true);
				sendDatagram = !PendingDatagrams.empty() && (count == 0 || datagramTurn);
			}

			ngtcp2_ssize written = 0;
			if (sendDatagram) {
				const std::vector<std::byte> &next = PendingDatagrams.front();
				const ngtcp2_vec whole{
					reinterpret_cast<uint8_t *>(const_cast<std::byte *>(next.data())), next.size()
				};
				int accepted = 0;
				written = ngtcp2_conn_writev_datagram(
					Conn,
					nullptr,
					&info,
					packet,
					room,
					&accepted,
					filling ? NGTCP2_WRITE_DATAGRAM_FLAG_MORE : NGTCP2_WRITE_DATAGRAM_FLAG_NONE,
					NextDatagramId,
					&whole,
					1,
					Last
				);
				if (accepted != 0) {
					NextDatagramId++;
					PendingDatagrams.pop_front();
					Counters.Datagrams++;
					datagramTurn = false;
				} else if (written == NGTCP2_ERR_INVALID_STATE || written == NGTCP2_ERR_INVALID_ARGUMENT) {
					// The peer offered no datagram support, or less of it than
					// `SendUnreliable` measured against. Refused rather than
					// held, because nothing will ever carry it. ngtcp2 answers
					// this before it touches a packet.
					ENGINE_WARN(
						"the peer takes no such datagram; dropping {} queued unreliable message(s)",
						PendingDatagrams.size()
					);
					Counters.DatagramsRefused += static_cast<uint64_t>(PendingDatagrams.size());
					PendingDatagrams.clear();
					continue;
				}
			} else {
				ngtcp2_ssize taken = 0;
				written = ngtcp2_conn_writev_stream(
					Conn,
					nullptr,
					&info,
					packet,
					room,
					&taken,
					filling && count > 0 ? NGTCP2_WRITE_STREAM_FLAG_MORE : NGTCP2_WRITE_STREAM_FLAG_NONE,
					count > 0 ? Channels[chosen].Stream : -1,
					count > 0 ? pieces.data() : nullptr,
					count,
					Last
				);
				if (taken > 0) {
					Channels[chosen].Submit(static_cast<size_t>(taken));
					NextChannel = static_cast<uint8_t>((chosen + 1) % MAXIMUM_CHANNELS);
					if (bulk(chosen)) datagramTurn = true;
				}
				if (written == NGTCP2_ERR_STREAM_DATA_BLOCKED || written == NGTCP2_ERR_STREAM_SHUT_WR ||
					written == NGTCP2_ERR_STREAM_NOT_FOUND) {
					// The peer's window is full for this channel. Nothing else
					// can go out for it until an acknowledgement opens it, and
					// the other channels are unaffected - which is exactly the
					// isolation the streams exist for.
					//
					// A stream the peer told this end to stop is the same for the
					// others. **It must not end the loop**: ngtcp2 may hold a
					// packet half filled, and aborts on the next call of another
					// kind if that one is never closed.
					//
					// Rate-limited: this is a per-tick path and a blocked channel
					// stays blocked for as long as the peer takes to acknowledge.
					ENGINE_DEBUG_EVERY(1.0, "channel {} is blocked on the peer's window", chosen);
					blocked[chosen] = true;
					// Asked to fill, ngtcp2 keeps what it had begun.
					unfinished = filling;
					continue;
				}
			}

			if (written == NGTCP2_ERR_WRITE_MORE) {
				unfinished = true;
				continue;
			}
			unfinished = false;
			if (written == 0) {
				// The path takes no more now, or there is no more. Only the second
				// makes the next flush pointless: a window that opens says so by
				// an arrival or a timer, but what waits here has to be offered.
				Quiet = filling && count == 0 && !sendDatagram;
				break;
			}
			if (written < 0) {
				if (ngtcp2_err_is_fatal(static_cast<int>(written))) {
					Fail(ngtcp2_strerror(static_cast<int>(written)));
				}
				break;
			}
			PacketSizes.push_back(static_cast<size_t>(written));
			WrittenBytes += static_cast<size_t>(written);
		}
	}

	size_t Connection::SendWritten() {
		Internals &inside = *Inside;
		if (inside.PacketSizes.empty()) return 0;
		ENGINE_PROFILE_CAT("quic::Connection::SendWritten", core::ProfileCategory::Network);

		inside.Packets.clear();
		std::span<const std::byte> rest =
			std::span<const std::byte>(inside.Written).first(inside.WrittenBytes);
		for (const size_t size : inside.PacketSizes) {
			inside.Packets.push_back(rest.first(size));
			rest = rest.subspan(size);
		}

		size_t sent = 0;
		size_t passed = 0;
		while (passed < inside.Packets.size()) {
			const Transport::Handed handed =
				Wire->SendAll(Address, std::span(inside.Packets).subspan(passed));
			sent += handed.Count;
			passed += handed.Count;
			if (handed.Status == TransportStatus::Ok) break;
			if (handed.Status == TransportStatus::Full) {
				// A moment's refusal. What is left keeps its place and goes first
				// next time, since ngtcp2 counts it as sent already.
				ENGINE_WARN_EVERY(
					1.0, "the transport is full; {} packets wait for it", inside.Packets.size() - passed
				);
				break;
			}

			// This one will never go. Loss recovery answers for what it carried.
			ENGINE_WARN_EVERY(
				1.0,
				"the transport refused a {} byte packet: status {}",
				inside.Packets[passed].size(),
				static_cast<int>(handed.Status)
			);
			const size_t lost = handed.Status == TransportStatus::Closed ? inside.Packets.size() - passed : 1;
			inside.Counters.Undeliverable += lost;
			passed += lost;
		}
		inside.Packets.clear();
		inside.Counters.Sent += sent;
		inside.ForgetPackets(passed);
		return sent;
	}

	void Connection::Internals::ForgetPackets(size_t taken) {
		if (taken == 0) return;
		if (taken < PacketSizes.size()) {
			// The wire filled part way. Rare, so what is left moves to the front.
			const auto end = PacketSizes.begin() + static_cast<std::ptrdiff_t>(taken);
			size_t bytes = 0;
			for (auto size = PacketSizes.begin(); size != end; ++size)
				bytes += *size;
			std::memmove(Written.data(), Written.data() + bytes, WrittenBytes - bytes);
			WrittenBytes -= bytes;
			PacketSizes.erase(PacketSizes.begin(), end);
			return;
		}
		PacketSizes.clear();
		WrittenBytes = 0;
		if (Written.size() > KEPT_PACKET_BYTES) std::vector<std::byte>().swap(Written);
	}

	size_t Connection::DroppedAtFlush() const {
		return Inside->DroppedAtFlush;
	}

	double Connection::ExpirySeconds() const {
		const Internals &inside = *Inside;
		if (inside.Conn == nullptr) {
			return std::numeric_limits<double>::infinity();
		}
		const ngtcp2_tstamp expiry = ngtcp2_conn_get_expiry(const_cast<ngtcp2_conn *>(inside.Conn));
		if (expiry == UINT64_MAX) {
			return std::numeric_limits<double>::infinity();
		}
		return Unstamp(expiry);
	}

	void Connection::Close(double nowSeconds) {
		Internals &inside = *Inside;
		if (inside.Conn == nullptr || inside.Phase == ConnectionState::Closing ||
			inside.Phase == ConnectionState::Closed) {
			return;
		}
		inside.MoveTo(nowSeconds);

		ngtcp2_ccerr error{};
		ngtcp2_ccerr_default(&error);
		inside.SendClose(error, *Wire, Address);
		inside.Phase = ConnectionState::Closing;
	}

	void Connection::ClearInbound() {
		Inside->Arrived.clear();
	}

	void Connection::TakeInbound(std::vector<std::vector<std::byte>> &messages) {
		for (Arrival &arrival : Inside->Arrived)
			messages.push_back(std::move(arrival.Bytes));
		Inside->Arrived.clear();
	}

	ConnectionState Connection::State() const {
		return Inside->Phase;
	}

	bool Connection::IsServer() const {
		return Inside->Server;
	}

	bool Connection::Refused() const {
		return Inside->Turned;
	}

	bool Connection::OtherProtocol() const {
		return Inside->OtherProtocol;
	}

	std::string_view Connection::PeerProtocol() const {
		return Inside->PeerProtocol;
	}

	std::span<const std::array<std::byte, CONNECTION_ID_BYTES>> Connection::LocalIds() const {
		return Inside->Ids;
	}

	std::span<const std::byte> Connection::PeerIdentity() const {
		return Inside->Handshake.PeerIdentity();
	}

	bool Connection::Export(std::string_view label, std::span<std::byte> out) const {
		return Inside->Handshake.Export(label, out);
	}

	const char *Connection::Failure() const {
		return Inside->Reason;
	}

	Connection::Statistics Connection::Stats() const {
		Statistics stats = Inside->Counters;
		if (Inside->Conn != nullptr) {
			ngtcp2_conn_info info{};
			ngtcp2_conn_get_conn_info(const_cast<ngtcp2_conn *>(Inside->Conn), &info);
			stats.RoundTripMilliseconds = static_cast<double>(info.smoothed_rtt) / 1e6;
			// Before the first sample the least is ngtcp2's largest number.
			if (info.smoothed_rtt > 0 && info.min_rtt <= info.smoothed_rtt) {
				stats.RoundTripVarianceMilliseconds = static_cast<double>(info.rttvar) / 1e6;
				stats.LeastRoundTripMilliseconds = static_cast<double>(info.min_rtt) / 1e6;
			}
			stats.CongestionWindow = info.cwnd;
			stats.BytesInFlight = info.bytes_in_flight;
			stats.PacketsLost = info.pkt_lost;
			stats.Received = info.pkt_recv;
			stats.BytesSent = info.bytes_sent;
			stats.BytesReceived = info.bytes_recv;
		}
		return stats;
	}

	uint64_t Connection::QueuedBytes(uint8_t channel) const {
		if (channel >= MAXIMUM_CHANNELS) return 0;
		return Inside->Channels[channel].Queued;
	}

	// --- what a listener needs before it has a connection --------------------

	bool Accepts(std::span<const std::byte> datagram) {
		ngtcp2_pkt_hd header{};
		return ngtcp2_accept(&header, reinterpret_cast<const uint8_t *>(datagram.data()), datagram.size()) ==
			   0;
	}

	size_t WriteVersionNegotiation(std::span<const std::byte> initial, std::span<std::byte> out) {
		if (out.size() < VERSION_NEGOTIATION_BYTES || initial.empty()) {
			return 0;
		}

		// **The long-header bit, checked here rather than left to the decoder.**
		// `ngtcp2_pkt_decode_version_cid` reads a short header happily and hands
		// back the fixed-length id it was told to expect, so a packet from the
		// datagram stack - whose first byte is `'A'`, bit 7 clear - would come
		// back as something to answer. Only a long header can be an Initial.
		if ((initial[0] & std::byte{0x80}) == std::byte{0}) {
			return 0;
		}

		ngtcp2_version_cid cid{};
		const int result = ngtcp2_pkt_decode_version_cid(
			&cid, reinterpret_cast<const uint8_t *>(initial.data()), initial.size(), CONNECTION_ID_BYTES
		);
		// `NGTCP2_ERR_VERSION_NEGOTIATION` is what this call returns for a
		// packet whose version this build does not know, and it fills the ids
		// anyway - which is the case a real negotiation exists for. Both it and
		// success are answerable; anything else is not a long-header packet.
		if (result != 0 && result != NGTCP2_ERR_VERSION_NEGOTIATION) {
			return 0;
		}
		if (cid.dcidlen > NGTCP2_MAX_CIDLEN || cid.scidlen > NGTCP2_MAX_CIDLEN) {
			return 0;
		}

		// One reserved version, RFC 9000 §15's `0x?a?a?a?a` form. Every
		// implementation must ignore it, so a list holding only this one says
		// "nothing you can use" in a packet that is still well formed.
		static constexpr uint32_t NOTHING_OFFERED = 0x0a0a0a0aU;

		// The unused byte is the low seven bits of the first octet and is
		// specified to be random. It is not a nonce and nothing is derived from
		// it, so a failure to draw one is not a reason to leave a client
		// hanging: zero is a legal value and the packet is identical without it.
		std::array<std::byte, 1> noise{};
		(void)RandomBytes(noise);

		// The reply swaps the ids: RFC 9000 §17.2.1 has the Destination
		// Connection ID of a Version Negotiation be the client's *source*, and
		// ngtcp2's client discards one whose ids are the other way round.
		const ngtcp2_ssize written = ngtcp2_pkt_write_version_negotiation(
			reinterpret_cast<uint8_t *>(out.data()),
			out.size(),
			static_cast<uint8_t>(noise[0]),
			cid.scid,
			cid.scidlen,
			cid.dcid,
			cid.dcidlen,
			&NOTHING_OFFERED,
			1
		);
		if (written <= 0) {
			return 0;
		}
		core::Metrics::Count("net.quic.version_negotiation_sent", 1.0);
		return static_cast<size_t>(written);
	}

	namespace {
		// What the token's cookie covers besides the address: the id the client
		// opened with and the id the Retry gave it, so a token cannot be moved
		// to another connection attempt.
		std::vector<std::byte> RetryEvidence(const ngtcp2_cid &original, const ngtcp2_cid &chosen) {
			std::vector<std::byte> evidence;
			evidence.reserve(1 + original.datalen + chosen.datalen);
			evidence.push_back(static_cast<std::byte>(original.datalen));
			const auto append = [&evidence](const ngtcp2_cid &id) {
				const auto *first = reinterpret_cast<const std::byte *>(id.data);
				evidence.insert(evidence.end(), first, first + id.datalen);
			};
			append(original);
			append(chosen);
			return evidence;
		}
	}

	size_t WriteRetry(
		std::span<const std::byte> initial,
		const Endpoint &from,
		double nowSeconds,
		Cookie &cookie,
		std::span<std::byte> out
	) {
		ngtcp2_pkt_hd header{};
		if (ngtcp2_accept(&header, reinterpret_cast<const uint8_t *>(initial.data()), initial.size()) != 0) {
			return 0;
		}
		// A token this end did not make, or one that expired. Asking again would
		// be ignored: a client follows one Retry per connection.
		if (header.tokenlen != 0) {
			return 0;
		}

		ngtcp2_cid chosen{};
		if (!RandomConnectionId(chosen)) {
			return 0;
		}

		std::vector<std::byte> token;
		token.push_back(static_cast<std::byte>(header.dcid.datalen));
		const auto *original = reinterpret_cast<const std::byte *>(header.dcid.data);
		token.insert(token.end(), original, original + header.dcid.datalen);
		const auto issued = cookie.Issue(nowSeconds, from, RetryEvidence(header.dcid, chosen));
		token.insert(token.end(), issued.begin(), issued.end());

		PacketCipher key(Aead::Aes128Gcm, std::as_bytes(std::span(RETRY_KEY)));
		const ngtcp2_crypto_aead aead{const_cast<int *>(&SUITE_TAG), TAG_BYTES};
		const ngtcp2_crypto_aead_ctx context{&key};
		const ngtcp2_ssize written = ngtcp2_pkt_write_retry(
			reinterpret_cast<uint8_t *>(out.data()),
			out.size(),
			header.version,
			&header.scid,
			&chosen,
			&header.dcid,
			reinterpret_cast<const uint8_t *>(token.data()),
			token.size(),
			OnEncrypt,
			&aead,
			&context
		);
		if (written <= 0) {
			return 0;
		}
		core::Metrics::Count("net.quic.retry_sent", 1.0);
		return static_cast<size_t>(written);
	}

	std::optional<RetryAnswer> AnswersRetry(
		std::span<const std::byte> initial, const Endpoint &from, double nowSeconds, Cookie &cookie
	) {
		ngtcp2_pkt_hd header{};
		if (ngtcp2_accept(&header, reinterpret_cast<const uint8_t *>(initial.data()), initial.size()) != 0) {
			return std::nullopt;
		}
		const std::span<const std::byte> token{
			reinterpret_cast<const std::byte *>(header.token), header.tokenlen
		};
		if (token.empty()) {
			return std::nullopt;
		}

		RetryAnswer answer;
		answer.OriginalBytes = std::to_integer<size_t>(token[0]);
		if (answer.OriginalBytes > answer.Original.size() ||
			token.size() != 1 + answer.OriginalBytes + Cookie::COOKIE_BYTES) {
			return std::nullopt;
		}
		const std::span<const std::byte> named = token.subspan(1, answer.OriginalBytes);
		std::copy(named.begin(), named.end(), answer.Original.begin());

		ngtcp2_cid original{};
		ngtcp2_cid_init(&original, header.token + 1, answer.OriginalBytes);
		if (!cookie.Answers(
				nowSeconds, from, RetryEvidence(original, header.dcid), token.last(Cookie::COOKIE_BYTES)
			)) {
			return std::nullopt;
		}
		return answer;
	}

	bool RouteOf(std::span<const std::byte> datagram, std::array<std::byte, CONNECTION_ID_BYTES> &out) {
		ngtcp2_version_cid cid{};
		const int result = ngtcp2_pkt_decode_version_cid(
			&cid, reinterpret_cast<const uint8_t *>(datagram.data()), datagram.size(), CONNECTION_ID_BYTES
		);
		if (result != 0 || cid.dcidlen != CONNECTION_ID_BYTES) {
			return false;
		}
		std::memcpy(out.data(), cid.dcid, CONNECTION_ID_BYTES);
		return true;
	}
}

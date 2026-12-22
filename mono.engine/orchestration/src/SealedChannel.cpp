#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/SecureWipe.hpp>
#include <engine/net/quic/Crypto.hpp>
#include <engine/orchestration/SealedChannel.hpp>

#include <algorithm>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>

namespace engine::orchestration {

	using net::Handshake;
	using net::HandshakeRole;
	using parallel::ChannelStatus;

	namespace {
		// Refuses a peer that is not this protocol before any arithmetic runs.
		// The version is bumped whenever the hello, the proofs or the sealing
		// change, so two builds that disagree refuse rather than half-talk.
		constexpr std::array<std::byte, 4> SEALED_MAGIC{
			std::byte{'A'}, std::byte{'G'}, std::byte{'H'}, std::byte{'C'}
		};
		constexpr std::byte SEALED_VERSION{1};

		constexpr size_t KEY_OFFSET = SEALED_MAGIC.size() + 1;
		constexpr size_t HELLO_BYTES = KEY_OFFSET + Handshake::MESSAGE_BYTES;

		// The role is inside the label, so neither side's proof can be sent back
		// to it as the other's.
		constexpr std::string_view INITIATOR_PROOF = "atomic-host-channel-v1 initiator";
		constexpr std::string_view RESPONDER_PROOF = "atomic-host-channel-v1 responder";

		// What a peer may make this process hold before it has proved itself.
		// The hello is the largest frame either side sends by then, and the
		// capacity stops a socket after its first read.
		constexpr parallel::ChannelSettings STRANGER{.MaximumFrame = HELLO_BYTES, .Capacity = 512};

		constexpr size_t MAXIMUM_PLAINTEXT = parallel::Channel::DEFAULT_MAXIMUM_FRAME;
	}

	// Everything behind the lock. Held by pointer, so the `const` queries the
	// `Channel` interface has can still move the handshake along.
	struct SealedChannel::Session {
		std::mutex Guard;
		std::unique_ptr<parallel::Channel> Inner;
		HandshakeRole Role = HandshakeRole::Initiator;
		HostSecret Secret{};
		SealedState State = SealedState::Handshaking;

		// Present until the keys are taken.
		std::optional<Handshake> Exchange;

		// Both public keys, the initiator's first. What the proofs cover.
		std::array<std::byte, 2 * Handshake::MESSAGE_BYTES> Transcript{};
		bool PeerKeyKnown = false;

		// Both directions, present once established.
		std::optional<Handshake::Session> Keys;

		// The counter the next inbound frame was sealed under. It is never on
		// the wire: the channel delivers every frame once and in order, so a
		// peer that skipped, repeated or reordered one fails the tag.
		uint64_t Opened = 0;

		// One frame the inner channel had no room for.
		//
		// Sealing spends a counter, so a frame refused afterwards cannot be
		// dropped: the peer would count one behind for ever. It waits here, and
		// `Send` seals nothing more until it has gone.
		std::vector<std::byte> Unsent;
		bool Holding = false;

		std::vector<std::byte> Scratch;

		~Session() {
			core::SecureWipe(Secret);
		}

		// Ends the channel without saying why to the peer.
		void End() {
			State = SealedState::Refused;
			core::SecureWipe(Secret);
			Exchange.reset();
			Keys.reset();
			Holding = false;
			if (Inner != nullptr) {
				Inner->Close();
			}
		}

		// Ends the channel because of something the peer did.
		void Refuse(const char *why) {
			core::Metrics::Count("orchestration.channel.refused", 1.0);
			ENGINE_WARN_EVERY(1.0, "host channel refused: {}", why);
			End();
		}

		// Sends a frame, or keeps it when there is no room yet.
		void Post(std::span<const std::byte> frame) {
			switch (Inner->Send(frame)) {
			case ChannelStatus::Ok:
				return;
			case ChannelStatus::Full:
				Unsent.assign(frame.begin(), frame.end());
				Holding = true;
				return;
			case ChannelStatus::TooLarge:
				// The inner channel was not made with `CarrierSettings`. The
				// counter is spent, so there is no carrying on.
				Refuse("the channel underneath is too small for a sealed frame");
				return;
			case ChannelStatus::Empty:
			case ChannelStatus::Closed:
				// The next receive reports it, after draining what did arrive.
				return;
			}
		}

		// Tries the kept frame again.
		//
		// @return Whether nothing is being kept.
		bool Flush() {
			if (Holding && Inner->Send(Unsent) != ChannelStatus::Full) {
				Holding = false;
			}
			return !Holding;
		}

		std::array<std::byte, net::quic::SECRET_BYTES> Proof(HandshakeRole role) const {
			const std::string_view label =
				role == HandshakeRole::Initiator ? INITIATOR_PROOF : RESPONDER_PROOF;
			const auto text = std::as_bytes(std::span(label));
			std::vector<std::byte> covered(text.begin(), text.end());
			covered.insert(covered.end(), Transcript.begin(), Transcript.end());
			return net::quic::Hmac(Secret, covered);
		}

		void SendHello() {
			std::array<std::byte, HELLO_BYTES> hello{};
			std::ranges::copy(SEALED_MAGIC, hello.begin());
			hello[SEALED_MAGIC.size()] = SEALED_VERSION;
			std::ranges::copy(Exchange->Message(), hello.begin() + KEY_OFFSET);
			Post(hello);
		}

		void ReadHello(std::span<const std::byte> hello) {
			if (hello.size() != HELLO_BYTES ||
				!std::ranges::equal(hello.first(SEALED_MAGIC.size()), SEALED_MAGIC)) {
				Refuse("the peer does not speak this protocol");
				return;
			}
			if (hello[SEALED_MAGIC.size()] != SEALED_VERSION) {
				Refuse("the peer speaks another version of this protocol");
				return;
			}

			const std::span<const std::byte> theirs = hello.subspan(KEY_OFFSET);
			const std::span<const std::byte> ours = Exchange->Message();
			const bool initiator = Role == HandshakeRole::Initiator;
			std::ranges::copy(initiator ? ours : theirs, Transcript.begin());
			std::ranges::copy(
				initiator ? theirs : ours, Transcript.begin() + static_cast<ptrdiff_t>(ours.size())
			);

			if (!Exchange->Consume(theirs)) {
				Refuse("the peer's key is not a usable one");
				return;
			}
			PeerKeyKnown = true;
			if (initiator) {
				Post(Proof(HandshakeRole::Initiator));
			}
		}

		void ReadProof(std::span<const std::byte> proof) {
			const bool initiator = Role == HandshakeRole::Initiator;
			const auto expected = Proof(initiator ? HandshakeRole::Responder : HandshakeRole::Initiator);
			if (!net::quic::SameBytes(proof, expected)) {
				Refuse("the peer does not hold the host secret");
				return;
			}
			if (!initiator) {
				// Only now. Sent any earlier, it would hand a stranger an HMAC
				// under the secret.
				Post(Proof(HandshakeRole::Responder));
				if (State == SealedState::Refused) {
					return;
				}
			}

			Keys = Exchange->TakeKeys();
			Exchange.reset();
			core::SecureWipe(Secret);
			Inner->LimitInbound(CarrierSettings());
			State = SealedState::Established;
		}

		// Runs the handshake as far as what has arrived allows.
		void Pump() {
			while (State == SealedState::Handshaking && Flush()) {
				const ChannelStatus status = Inner->Receive(Scratch);
				if (status == ChannelStatus::Empty) {
					return;
				}
				if (status != ChannelStatus::Ok) {
					Refuse("the peer closed before it was established");
					return;
				}
				if (PeerKeyKnown) {
					ReadProof(Scratch);
				} else {
					ReadHello(Scratch);
				}
			}
			if (State == SealedState::Established) {
				Flush();
			}
		}
	};

	parallel::ChannelSettings SealedChannel::CarrierSettings() {
		parallel::ChannelSettings settings;
		settings.MaximumFrame = MAXIMUM_PLAINTEXT + net::Cipher::OVERHEAD_BYTES;
		return settings;
	}

	SealedChannel::SealedChannel(
		std::unique_ptr<parallel::Channel> inner, net::HandshakeRole role, const HostSecret &secret
	)
		: Live(std::make_unique<Session>()) {
		Live->Inner = std::move(inner);
		Live->Role = role;
		Live->Secret = secret;
		Live->Exchange = Handshake::Begin(role);
		if (Live->Inner == nullptr || !Live->Exchange) {
			Live->End();
			return;
		}
		Live->Inner->LimitInbound(STRANGER);
		Live->SendHello();
	}

	SealedChannel::~SealedChannel() {
		Close();
	}

	SealedState SealedChannel::State() const {
		std::lock_guard lock(Live->Guard);
		Live->Pump();
		return Live->State;
	}

	ChannelStatus SealedChannel::Send(std::span<const std::byte> frame) {
		if (frame.size() > MAXIMUM_PLAINTEXT) {
			return ChannelStatus::TooLarge;
		}

		std::lock_guard lock(Live->Guard);
		Live->Pump();
		if (Live->State == SealedState::Refused || !Live->Inner->Open()) {
			return ChannelStatus::Closed;
		}
		if (Live->State == SealedState::Handshaking || Live->Holding) {
			return ChannelStatus::Full;
		}

		const std::optional<net::Cipher::Sealed> sealed = Live->Keys->Sending.Seal(frame, {});
		if (!sealed) {
			Live->Refuse("the sending key is exhausted");
			return ChannelStatus::Closed;
		}
		Live->Post(sealed->Bytes);
		return Live->State == SealedState::Refused ? ChannelStatus::Closed : ChannelStatus::Ok;
	}

	ChannelStatus SealedChannel::Receive(std::vector<std::byte> &frame) {
		std::lock_guard lock(Live->Guard);
		Live->Pump();
		if (Live->State != SealedState::Established) {
			return Live->State == SealedState::Refused ? ChannelStatus::Closed : ChannelStatus::Empty;
		}

		const ChannelStatus status = Live->Inner->Receive(Live->Scratch);
		if (status != ChannelStatus::Ok) {
			return status;
		}
		if (Live->Scratch.size() > CarrierSettings().MaximumFrame) {
			Live->Refuse("a sealed frame is over the size limit");
			return ChannelStatus::Closed;
		}
		const auto opened = Live->Keys->Receiving.Open(Live->Opened, Live->Scratch, {});
		if (!opened) {
			Live->Refuse("a sealed frame did not verify");
			return ChannelStatus::Closed;
		}
		++Live->Opened;
		frame.assign(opened->begin(), opened->end());
		return ChannelStatus::Ok;
	}

	void SealedChannel::Wait(std::chrono::milliseconds most) const {
		// `Inner` is set once, and waiting under the guard would hold up a sender.
		if (Live->Inner != nullptr) Live->Inner->Wait(most);
	}

	size_t SealedChannel::Pending() const {
		std::lock_guard lock(Live->Guard);
		return Live->State == SealedState::Established ? Live->Inner->Pending() : 0;
	}

	size_t SealedChannel::PendingBytes() const {
		std::lock_guard lock(Live->Guard);
		if (Live->State != SealedState::Established) {
			return 0;
		}
		// Frames first: one that lands between the two calls then adds its
		// bytes without its overhead, where the other order would wrap.
		const size_t frames = Live->Inner->Pending();
		const size_t sealed = Live->Inner->PendingBytes();
		const size_t overhead = frames * net::Cipher::OVERHEAD_BYTES;
		// A peer may have queued frames too short to hold a tag.
		return sealed > overhead ? sealed - overhead : 0;
	}

	bool SealedChannel::Open() const {
		std::lock_guard lock(Live->Guard);
		Live->Pump();
		return Live->State != SealedState::Refused && Live->Inner->Open();
	}

	void SealedChannel::Close() {
		std::lock_guard lock(Live->Guard);
		if (Live->State == SealedState::Handshaking) {
			Live->End();
			return;
		}
		if (Live->State == SealedState::Established) {
			Live->Flush();
			Live->Inner->Close();
		}
	}
}

#pragma once

// A channel whose two ends have proved they hold the same secret.
//
// `parallel::Channel` is a queue between two processes that already trust each
// other, because one started the other. Over a network neither half of that is
// true, so this wraps a channel with a handshake and then seals every frame.
// What holds it - `world::HostLink` in practice - cannot tell.
//
// **The exchange, in order.** Both sides send a hello: magic, version and an
// ephemeral X25519 key. The initiator then proves it holds the secret with an
// HMAC over a role label and both public keys, and only a responder that has
// checked that proof sends its own. A stranger that dials therefore learns
// nothing it could test guesses against offline. The proofs cover both keys, so
// a relay that substituted its own key fails them.
//
// **The secret authenticates and never encrypts.** Frames are sealed under keys
// from the ephemeral exchange, so a secret that leaks later opens nothing that
// was recorded earlier. It is thirty-two random bytes rather than a password:
// whoever is dialled does see the initiator's proof, and a short secret could
// be searched for from it.
//
// **Not a login.** There is one secret and one kind of peer. Which host may run
// which world is the placement policy's question.
//
// @tier L12 · server

#include <engine/net/Cipher.hpp>
#include <engine/net/Handshake.hpp>
#include <engine/parallel/Channel.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::orchestration {

	// What a driver and its hosts share. Random bytes, never a typed password.
	//
	// @since v0.27
	using HostSecret = std::array<std::byte, 32>;

	// Where a sealed channel is. Forward only.
	//
	// @since v0.27
	enum class SealedState : uint8_t {
		Handshaking, ///< The peer has not proved itself yet. Nothing can be sent.
		Established, ///< Both ends hold the secret and frames are sealed.
		Refused,	 ///< The peer was wrong, went away early or sent a bad frame. Terminal.
	};

	// A `parallel::Channel` that authenticates its peer and seals every frame.
	//
	// The handshake makes progress inside `State`, `Open`, `Receive` and `Send`,
	// so a caller polls one of them and never drives it separately. It has no
	// deadline of its own, because nothing here reads a clock: whoever admits
	// strangers bounds how long it waits (`HostGate`).
	//
	// @since v0.27
	class SealedChannel final : public parallel::Channel {
	  public:
		// How the channel underneath must be sized to carry a frame of
		// `DEFAULT_MAXIMUM_FRAME` once it is sealed.
		//
		// @return Settings to make the inner channel with.
		static parallel::ChannelSettings CarrierSettings();

		// Takes over `inner` and sends this side's hello.
		//
		// @param inner  The channel to seal, made with `CarrierSettings`. Until
		//               the peer has proved itself it accepts no frame larger
		//               than a hello and buffers no more than one read.
		// @param role   `Initiator` for the side that dialled.
		// @param secret The shared secret. Copied, and wiped once used.
		SealedChannel(
			std::unique_ptr<parallel::Channel> inner, net::HandshakeRole role, const HostSecret &secret
		);

		// Closes the channel and wipes every key.
		~SealedChannel() override;

		// One end has one owner.
		SealedChannel(const SealedChannel &) = delete;

		// One end has one owner.
		SealedChannel &operator=(const SealedChannel &) = delete;

		// Advances the handshake and says where it is.
		//
		// @return The state now. A peer that closed before it was established
		//         reads as `Refused`.
		// @threadsafe
		SealedState State() const;

		// Seals and queues one frame. `Full` until established, so a caller
		// that retries a refused frame needs no special case for the handshake.
		//
		// @threadsafe
		parallel::ChannelStatus Send(std::span<const std::byte> frame) override;

		// Takes the next frame, opened and verified. A frame that does not
		// verify refuses the channel and is never handed over.
		//
		// @threadsafe
		parallel::ChannelStatus Receive(std::vector<std::byte> &frame) override;

		// Waits on the channel underneath.
		void Wait(std::chrono::milliseconds most) const override;

		// Frames waiting, or zero until established.
		//
		// @threadsafe
		size_t Pending() const override;

		// Plaintext bytes waiting, or zero until established.
		//
		// @threadsafe
		size_t PendingBytes() const override;

		// Whether this end can still carry anything, or may yet.
		//
		// @threadsafe
		bool Open() const override;

		// Closes the inner channel. Closing before the handshake has finished
		// leaves the channel `Refused`.
		//
		// @threadsafe
		void Close() override;

	  private:
		struct Session;
		std::unique_ptr<Session> Live;
	};
}

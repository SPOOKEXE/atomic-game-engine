#pragma once

// What a host and one of its clients say to each other while playing.
//
// Per-client messages carry requests and facts that ordinary replicated
// components cannot express, including a pose tied to one client's input clock.
//
// **Down: which `Player` is yours.** `scene::LocalPlayer` has existed since
// v0.10 with a comment explaining that it is empty on a server and holds this
// viewer's player on a client - and it had no writer anywhere in the
// repository. So `Players.LocalPlayer` was nil on every client that ever ran,
// and with two clients in one world neither could tell which of the two
// characters was its own. It cannot be replicated, and that is not an oversight
// in `replication::LocalToTheClient`: a resource is one row in one world and
// the answer differs for every client watching it. Per-client state travels as
// a per-client message, over `replication::MessageKind::User` - which is
// exactly what that seam was reserved for.
//
// **Up: which way you are trying to walk.** The alternative was for a client to
// simulate its own character and submit the resulting `Transform` through
// `replication::SubmitState`, and that is the wrong trade for a first character
// controller: it puts a physics step on both ends, makes every disagreement a
// reconciliation problem, and hands a client the ability to state where its
// body is. Sending the *intent* keeps one simulation, and it is the same
// division `Server::ApplyInputs` already states for shooting - a client says
// where it aimed, never what it hit.
//
// **Here rather than in `replication`, because `replication` must not learn
// what a player is.** `game` is the highest module a client and a server both
// link, which makes it the only place one definition can serve both - and a
// second definition of a wire format is the class of bug rule 4 is about.
//
// @tier L10 · shared

#include <engine/assets/Signature.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Teleport.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::game {

	// The first byte of every message here, so a reader can refuse one it does
	// not know rather than parsing a payload that was never for it.
	//
	// **A tag even for the first message**, because both channels are shared
	// with other traffic, including studio edits and script remote events. An
	// untagged payload could otherwise be parsed as the wrong message.
	enum class PlayMessage : uint8_t {
		// Host to client: "this `Player` instance is yours."
		AssignPlayer = 1,

		// Client to host: "this is the way I am trying to move."
		Move = 2,

		// Host to client: where content is, what admits this client to it, and
		// whose signature to trust. `game/Content.hpp`.
		//
		// @since v0.16
		ContentDirectory = 3,

		// Client to host: "send me this content route."
		//
		// @since v0.16
		ContentRequest = 4,

		// Host to client: a piece of a content route's bytes.
		//
		// @since v0.16
		ContentChunk = 5,

		// Host to client: no source of this host's produced that route.
		//
		// @since v0.16
		ContentRefusal = 6,

		// Client to host: ask the authority to move this client's player.
		//
		// @since v0.23
		TeleportRequest = 7,

		// Host to client: the authority's answer to `TeleportRequest`.
		//
		// @since v0.23
		TeleportResult = 8,

		// Explicit fresh admission and authenticated portal continuation.
		PortalSession = 9,

		// A completed own-player pose paired with this connection's input clock.
		PlayerMotion = 10,

		// Host to client: your player went to another server; connect there.
		// Also the destination host's answer to the source over the world bus.
		TeleportHandoff = 11,

		// Client to host: claim the player a handoff reserved here.
		TeleportClaim = 12,

		// Client to host: send this text on a chat channel. `game/TextChat.hpp`.
		//
		// @since v0.26
		TextChatSend = 13,

		// Host to client: one chat message, or the refusal of this client's
		// own send. `game/TextChat.hpp`.
		//
		// @since v0.26
		TextChatMessage = 14,

		// Client to host: my character used or stopped using the tool it holds.
		// `game/ToolActivation.hpp`.
		ToolActivation = 15,

		// Host to client: one step of your player's teleport.
		TeleportNotice = 16,

		// Client to host: the locale its player reads in. `game/ViewerLocale.hpp`.
		ViewerLocale = 17,

		// Client to host: where its character's limbs are, for the fall that may
		// come. `game/LimbPose.hpp`.
		//
		// @since v0.27
		LimbPose = 18,

		// Either way: a client changing host with its player.
		// `game/ShardFollow.hpp`.
		//
		// @since v0.28
		ShardFollow = 19,
	};

	// Handles belong to this connection's replicated world, never to the previous
	// portal world. The authenticated connection defines the input session.
	struct PlayerMotion {
		// Player entity associated with this record.
		ecs::Entity Player;
		// Root entity associated with this record.
		ecs::Entity Root;
		// Authoritative or transferred motion sample.
		script::PortalTransferMotion Motion;
	};
	// Uses the shared completed-motion codec; a rejected decode leaves out untouched.
	std::vector<std::byte> EncodePlayerMotion(const PlayerMotion &sample);
	// Decodes one completed-motion payload without changing out on rejection.
	bool DecodePlayerMotion(std::span<const std::byte> bytes, PlayerMotion &out);
	// Call after the world tick, with the authority's consumed input frontier.
	std::optional<PlayerMotion>
	CapturePlayerMotion(const ecs::Store &store, ecs::Entity player, uint64_t consumedInput);

	// The decision a server-side `TeleportService.TeleportRequested` handler
	// returns. Only `Processed` permits the server to perform the teleport.
	//
	// @since v0.23
	enum class TeleportRequestDecision : uint8_t {
		// No handler accepted the request. The server treats this as denied.
		NotProcessed,

		// A handler explicitly declined the request.
		Denied,

		// A handler accepted the request and the server performed it.
		Processed,
	};

	// One client request for a server-authoritative teleport.
	//
	// `Data` is encoded `script::ScriptValue` bytes. The wire format deliberately
	// carries bytes rather than an entity or a VM value, because this crosses a
	// process boundary and the destination may be another world.
	//
	// @since v0.23
	struct TeleportRequest {
		// Client-generated request identity used to pair this request with its reply.
		uint64_t Id = 0;
		// Destination place name requested by the client.
		std::string Place;
		// Opaque client payload copied unchanged to the destination place.
		std::vector<std::byte> Data;
		// The `SpawnLocation` to arrive on, or empty.
		std::string Spawn;
		// The server instance to join, or empty for the place's public one.
		std::string Instance;
	};

	// The server's answer to one teleport request.
	//
	// @since v0.23
	struct TeleportRequestResult {
		// Request identity copied from the client request this result resolves.
		uint64_t Id = 0;
		// Admission decision returned to the player.
		TeleportRequestDecision Decision = TeleportRequestDecision::NotProcessed;
		// Human-readable admission outcome returned to the requesting player.
		std::string Message;
	};

	// Which player a client is looking through.
	//
	// @since v0.14
	struct JoinNotice {
		// The `Player` instance, in the authority's numbering.
		//
		// **The authority's handle is the client's handle**, which is a fact
		// about this engine's replication rather than an assumption: a replica
		// applies structure with the entity ids it was sent -
		// `replication::Replica` calls `SetParent` with the arriving handles -
		// so the two ends agree on numbering by construction. An engine that
		// remapped would need a lookup here instead.
		ecs::Entity Player;
	};

	// Which way a client is trying to move its own character.
	//
	// @since v0.14
	struct MoveInput {
		// The direction, in world space, as `scene::CharacterIntent::MoveDirection`
		// means it.
		//
		// **A direction and never a velocity**, so how fast the character walks
		// stays the server's `WalkSpeed` and is not something a client states.
		// The host normalises anyway - a client is not trusted to.
		core::Vector3 Direction;

		// Whether the jump key went down since the last submission.
		//
		// **An edge and not a hold**, so a client cannot hover by sending
		// "jumping" every tick: the humanoid only leaves the ground when the
		// host's own `Grounded` says it may.
		bool Jump = false;

		// Seconds per input-clock tick, independent of host physics cadence.
		// Zero denotes unavailable timing; timed network clients supply this. A
		// host counts at most `script::MAXIMUM_PLAYER_INPUT_STEP`.
		double StepSeconds = 0;

		// The last portal crossing the sender's view had followed when it read
		// this direction, as `scene::PortalTransit::Serial` and its cumulative
		// rotation. The host simulates the crossing a moment before the view
		// learns of it, so a direction read in the old view is turned by the
		// crossings since; without that a half-turn pair sends a held W straight
		// back through the exit. Zero `HasTransit` (an older sender) skips it.
		//@{
		bool HasTransit = false;
		uint64_t TransitSerial = 0;
		float TransitRotation[4] = {0.0f, 0.0f, 0.0f, 1.0f};
		//@}

		// Which way the sender wants the body to face, zero for "face the walk".
		// The camera script's shift lock and first person send its heading here,
		// so the authority turns the body the way the sender's view does.
		core::Vector3 FacingDirection{};

		// The sender's `scene::PlayerCharacters::Revision` when it read this
		// input. The host refuses a move whose revision is not the player's
		// current possession, so input meant for a body the player has since
		// left never reaches the one they now hold.
		uint32_t PossessionRevision = 0;

		// `Humanoid.HipHeight` and `Humanoid.PlatformStand` as the sender's script
		// set them on this body, and which of the two it did. Repeated in every
		// move until the host answers one that carried them, since a move may be
		// lost.
		//@{
		float HipHeight = 0.0f;
		bool EditsHipHeight = false;
		bool EditsPlatformStand = false;
		bool PlatformStand = false;
		//@}
	};

	// Packs a join notice.
	//
	// @param notice What to say.
	// @return The bytes to hand to a user-message send.
	std::vector<std::byte> EncodeJoinNotice(const JoinNotice &notice);

	// Unpacks a join notice.
	//
	// **Returns false for anything that is not one**, including a message with
	// another tag, which is what makes it safe to feed every user message
	// through this and ignore the ones it refuses.
	//
	// @param message The bytes that arrived.
	// @param out     Filled on success.
	// @return `false` when the message is not a join notice.
	bool DecodeJoinNotice(std::span<const std::byte> message, JoinNotice &out);

	// Writes a move onto the character a player is allowed to move.
	//
	// **The lookup is the whole of the security.** A client names nothing - it
	// says only which way it is trying to walk - so the body the intent lands on
	// is the one the host assigned to that connection, and a client that sent a
	// hundred moves still moves one character.
	//
	// **Here rather than in each host, because there are two of them.** A
	// dedicated server applies this from `replication::Listener::Inputs`, and
	// the studio applies it from a `PlayLink` with no socket in the middle; two
	// copies of "which field does a move touch" is the shape that drifts and
	// then only drifts in the editor, which is the worst place to notice.
	//
	// The move is written as `scene::CharacterIntent` under the `Player` lease
	// the possession transaction granted, so a body the player does not
	// possess is never touched. The jump is latched rather than assigned: a
	// jump arriving between two simulation ticks must survive until the step
	// reads it.
	//
	// **A stale possession is refused.** A move whose `PossessionRevision` is
	// not the player's current one was read against another body and is
	// dropped, so a swap never steers the new character with the old one's keys.
	//
	// @param store  The world holding the player.
	// @param player The `Player` instance.
	// @param move   What they asked for, already normalised by the decoder.
	// @param inputTick Originating client tick; zero for unstamped local control.
	// @return Whether applied locally or queued for the player's portal transfer.
	bool ApplyMoveInput(ecs::Store &store, ecs::Entity player, const MoveInput &move, uint64_t inputTick = 0);

	// The move a sender submits for `player` this tick, from the world's
	// `scene::LocalMoveIntent` (what `Player:Move`, `Player:SetFacingDirection`
	// and `Humanoid.Jump` wrote): direction, facing, the portal crossing the
	// direction was read against, the possession revision and the step. The
	// pending jump stays latched: the caller clears it with
	// `scene::ConsumeLocalJump`, and notes its edits with
	// `scene::NoteLocalEditsSent`, once the move is actually sent, so a failed
	// send does not drop a tap. The client and the studio both read it.
	//
	// @since v0.26
	MoveInput ReadLocalMove(const ecs::Store &store, ecs::Entity player);

	// Packs a move input.
	//
	// @param input What the client is trying to do.
	// @return The bytes to submit.
	std::vector<std::byte> EncodeMoveInput(const MoveInput &input);

	// Unpacks a move input.
	//
	// **Refuses a payload of any other length**, so unrelated user messages
	// cannot be mistaken for movement after their first byte matches.
	//
	// **The direction is not trusted.** A client may send any three floats; the
	// host normalises what arrives and drops anything that is not finite, so
	// the worst a bad client achieves is walking at its own `WalkSpeed` in a
	// direction of its choosing - which is what a good one does too.
	//
	// @param bytes The payload.
	// @param out   Filled on success.
	// @return `false` when the payload is not a move input.
	bool DecodeMoveInput(std::span<const std::byte> bytes, MoveInput &out);

	// Packs and unpacks the server-authoritative teleport request pair.
	//
	// Both decoders reject an unknown tag, a malformed length, and any oversized
	// field before allocating from peer-controlled input.
	//
	// @since v0.23
	//@{
	std::vector<std::byte> EncodeTeleportRequest(const TeleportRequest &request);
	bool DecodeTeleportRequest(std::span<const std::byte> bytes, TeleportRequest &out);
	std::vector<std::byte> EncodeTeleportResult(const TeleportRequestResult &result);
	bool DecodeTeleportResult(std::span<const std::byte> bytes, TeleportRequestResult &out);
	//@}

	// Whether `text` is one bare IPv4 or IPv6 address: no name, no port, no
	// brackets and no scope.
	//
	// What a route may carry as its `Address`. The text is hostile and a client
	// dials what it says, so a name that would need resolving is refused here.
	bool IsNumericAddress(std::string_view text);

	// Where a teleported player's client goes next.
	//
	// **A hard cut, not a portal.** Nothing of the source world is kept; the
	// client drops its session and dials `Port` at `Address`, trusting only
	// `Identity`. The destination rebuilt the player from the teleport envelope
	// and holds it for whoever presents `Token`.
	//
	// The same record travels twice: destination host to source host over the
	// world bus, then source host to client.
	struct TeleportHandoff {
		// Destination place name.
		std::string Place;
		// Hex of the 32-byte claim token.
		std::string Token;
		// The destination server's play port.
		uint16_t Port = 0;
		// The numeric IP the destination is reached at, or empty for the host
		// the source is reached at.
		std::string Address;
		// The destination server's identity, pinned by the new connection.
		assets::PublicKey Identity;
		// Why the destination would not take the player. Set only on the bus
		// answer, where `Port` and `Identity` are then empty; a client is never
		// sent one.
		std::string Refusal;
		// `Refusal` as an outcome a script can branch on. `Success` without one.
		script::TeleportOutcome Outcome = script::TeleportOutcome::Success;
	};

	// The claim a client presents to the destination after it is admitted.
	struct TeleportClaim {
		// Hex of the 32-byte token from `TeleportHandoff`.
		std::string Token;
	};

	// Packs and unpacks the handoff pair. Both decoders refuse an unknown tag,
	// a token that is not 64 hex characters, a route with a zero port or
	// identity, an address `IsNumericAddress` refuses, an oversized refusal, and
	// trailing bytes.
	//@{
	std::vector<std::byte> EncodeTeleportHandoff(const TeleportHandoff &handoff);
	bool DecodeTeleportHandoff(std::span<const std::byte> bytes, TeleportHandoff &out);
	std::vector<std::byte> EncodeTeleportClaim(const TeleportClaim &claim);
	bool DecodeTeleportClaim(std::span<const std::byte> bytes, TeleportClaim &out);
	//@}

	// Packs and unpacks one step of a client's teleport. The message is about
	// the receiving client's own player, so it names none, and the decoder
	// leaves `Player`, `Options` and `Sequence` at their defaults. It refuses an
	// unknown tag, state or outcome, an oversized field and trailing bytes.
	//@{
	std::vector<std::byte> EncodeTeleportNotice(const script::TeleportNotice &notice);
	bool DecodeTeleportNotice(std::span<const std::byte> bytes, script::TeleportNotice &out);
	//@}
}

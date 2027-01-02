#pragma once

// @tier L12 · shared

#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::replication {

	// One connected client, from the authority's point of view. The generation
	// makes a reused slot distinct from the session that occupied it before.
	struct ClientId {
		// Sentinel index for an unassigned client slot.
		static constexpr uint32_t INVALID = 0xFFFFFFFFu;

		// Authority slot occupied by the client.
		uint32_t Index = INVALID;
		// Incarnation that distinguishes a reused slot.
		uint32_t Generation = 0;

		// Reports whether this identifies an assigned client slot.
		bool IsValid() const {
			return Index != INVALID;
		}

		// Compares the client slot and its incarnation.
		bool operator==(const ClientId &other) const {
			return Index == other.Index && Generation == other.Generation;
		}
	};

	// What a message is.
	//
	// @since v0.3
	enum class MessageKind : uint8_t {
		SnapshotChunk,

		Delta,

		Structure,

		Input,

		Applied,

		// @since v0.9
		Identify,

		// A message this module does not read.
		//
		// **The seam that stops the next feature becoming a fourth session
		// type.** A connected, admitted, encrypted, reliable link between two
		// processes is expensive to build and this module already has one; a
		// caller that needs to carry something else between the same two ends -
		// a game's remote call, the studio's edit stream - should not have to
		// build a second one beside it.
		//
		// The payload is opaque here and must stay opaque. A `replication` that
		// parsed a user message would be a `replication` that knows what a
		// studio edit is.
		//
		// @since v0.13
		User,

		// The server's digests over state a client has already acknowledged.
		//
		// @since v0.15
		GroupSignatures,

		// A client answering one of those, naming the groups it disagrees with.
		//
		// @since v0.15
		Disputed,

		// A bounded script-defined component schema, sent before its values.
		Schemas,

		// The last few inputs once more, on a channel that does not wait.
		//
		// @since v0.28
		InputsAgain,
	};

	// Returns a stable, human-readable name for a message kind.
	//
	// @param kind The kind to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(MessageKind kind);

	// A client proving which identity it holds.
	//
	// @since v0.9
	struct Identify {
		// The public half of the identity being claimed.
		assets::PublicKey Key;

		// The claim itself, signed by the private half.
		//
		// **A key alone proves nothing**, which is the whole reason this is two
		// fields: anybody can copy a public key off the wire and send it. What
		// the signature covers is the handshake this message belongs to, so a
		// replay from another session verifies against the wrong transcript.
		assets::SignatureBytes Signature;
	};

	// The wire format version.
	//
	// Unknown versions are refused; wire changes require a version bump.
	//
	// Snapshot, delta and acknowledgement messages carry publication revisions.
	// Admission refuses peers that cannot distinguish edits at one simulation tick.
	// Version 17 added the pose lane: `ComponentDelta::Poses` and `Applied::Lanes`.
	// Version 18 sends `ecs.AttributeTable` as one entry per instance holding its
	// changed attributes (`ecs::WriteAttributeChanges`) instead of the whole table
	// as a resource value; snapshots still carry the table whole.
	// Version 19 gives a teleport handoff and a portal route the destination's
	// address (`game::TeleportHandoff::Address`, `game::PortalSessionMessage::Address`).
	// Version 20 gives every snapshot chunk and delta, in both directions, the
	// origin its positions are relative to (`Delta::Origin`).
	// Version 21 sends a position outside the grid of `scene/Wire.hpp` as floats.
	// Version 22 sends only what a part authors in `scene.SurfaceAppearance`, and
	// lets a portal body carry the Materials its parts are bound to.
	// Version 23 sends a `scene.RenderPass`'s `Output` and `Stage`.
	// Version 24 packs a snapshot (`PackSnapshot`) before it is cut into chunks.
	// Version 25 says how many rows each created entity has (`Structure::Owed`).
	// Version 26 sends a `game::MoveInput`'s edits of its character's `HipHeight`
	// and `PlatformStand`, and the same fields of `scene.Humanoid`.
	// Version 27 sends where a sound is in its clip as `scene.SoundPlayback`, and
	// a sound's group.
	// Version 28 sends `gui.Layer`'s `ScreenInsets`, `ClipToDeviceSafeArea` and
	// `SafeAreaCompatibility` in place of `IgnoreGuiInset`.
	// Version 29 says up to which publication a client holds everything
	// (`Delta::Settled`), and which one a message goes after (`User::After`).
	// Version 30 numbers inputs (`Input::Sequence`) and repeats them
	// (`InputsAgain`).
	// Version 31 sends positions in steps of a sixteenth of a metre. They were steps
	// of 2048 / 32767.
	// Version 32 sends what stands still with no loss, its rotation as four floats
	// when the packed word is not equal to it.
	// Version 33 sends a `scene.Attachment`'s authored frame and not its world frame.
	// Version 34 sends `SwimSpeed` and `CanSwim` of `scene.Humanoid`.
	// Version 35 may send a `scene.TerrainRegion` as the bytes it was packed in.
	inline constexpr uint16_t PROTOCOL_VERSION = 35;

	// How many messages that go after the world one client may have been sent and
	// not said it got to, and their size. The sender keeps the rest back.
	//
	// A receiver holds twice as many, because a client that changes shard brings
	// those it holds along. Past that the sender does not keep to the rule, and
	// the connection is closed. See `User::After`.
	//
	// @since v0.28
	//@{
	inline constexpr size_t MAXIMUM_STAMPED_MESSAGES = 2048;
	inline constexpr size_t MAXIMUM_STAMPED_BYTES = size_t{4} * 1024 * 1024;
	//@}

	// The world origin a message's positions are relative to, in
	// `world::WorldOrigin`'s terms. One byte on the wire at zero.
	//
	// On every message rather than only beside a change, because messages are
	// lost and reordered and a position alone does not say which zero it means.
	struct MessageOrigin {
		// Whole steps from the world's true zero.
		std::array<int64_t, 3> Steps{};
		// Metres in one step. Says nothing while `Steps` is all zero.
		float Step = world::DEFAULT_ORIGIN_STEP;

		bool operator==(const MessageOrigin &) const = default;
	};

	// The origin a world's positions are relative to now.
	MessageOrigin OriginOf(const ecs::Store &store);

	// The largest snapshot a receiver unpacks.
	inline constexpr size_t MAXIMUM_SNAPSHOT_BYTES = size_t{1} << 30;

	// The bytes of an `ecs::Store::Save` as snapshot chunks carry them.
	//
	// @return The packed bytes, or nothing for an empty snapshot or one over
	//         `MAXIMUM_SNAPSHOT_BYTES`.
	std::vector<std::byte> PackSnapshot(std::span<const std::byte> snapshot);

	// The snapshot `PackSnapshot` was given. False when `packed` is malformed or
	// declares more than `MAXIMUM_SNAPSHOT_BYTES`.
	bool UnpackSnapshot(std::span<const std::byte> packed, std::vector<std::byte> &snapshot);

	// One piece of one immutable script-defined component description.
	struct SchemaChunk {
		// Stable component name, never the sender's registration index.
		core::Name Component;
		// Total encoded definition bytes, bounded before receiver allocation.
		uint32_t TotalBytes = 0;
		// Byte position in that definition.
		uint32_t Offset = 0;
		// This piece of the definition.
		std::vector<std::byte> Bytes;
	};

	// Which half of a join a snapshot chunk belongs to.
	//
	// **A join is two blobs because it is two cursors.** A snapshot is one
	// `ecs::Store::Save` chunked across ticks in whatever order the store wrote
	// its archetypes, and no ordering hook reaches inside a byte cursor - so
	// "these entities first" is a second snapshot finished before the first byte
	// of the world's goes out, and this is the field that says which one a chunk
	// is part of. See `Authority::SetPreface`.
	//
	// @since v0.15
	enum class SnapshotStage : uint8_t {
		// A slice of a world rather than the whole of one.
		//
		// Applied as an overlay rather than authoritatively, because a receiver
		// that swept everything this blob failed to mention would empty the
		// world it is about to be sent again.
		//
		Preface,

		// The whole of what a client may see, and the blob that ends the join.
		World,

		// A standalone component slice. Completion acknowledges this publication.
		Overlay,
	};

	// One piece of a snapshot.
	//
	// @since v0.3
	struct SnapshotChunk {
		// Whether this belongs to a join or a standalone overlay.
		//
		// **Part of the buffer's identity at the far side, not a label.** Both
		// blobs are stamped with the tick they were taken at, so two of the same
		// length would otherwise assemble into one another - the same failure
		// `Offset` exists to prevent, one level up.
		//
		// @since v0.15
		SnapshotStage Stage = SnapshotStage::World;

		// The tick the whole snapshot was taken at.
		//
		// Carried on every chunk rather than only the first, so a receiver can
		// tell a late chunk of a superseded snapshot from one it still wants.
		uint64_t Tick = 0;

		// How long the assembled packed snapshot is, so a receiver can size its buffer
		// once and refuse a total it will not accept before any of it arrives.
		uint32_t TotalBytes = 0;

		// Where this chunk starts within that total.
		//
		// **Explicit rather than implied by arrival order**, because chunks
		// travel on a channel that may reorder them - an appending receiver
		// would assemble a snapshot out of order and never know.
		uint32_t Offset = 0;

		// This chunk's bytes.
		std::vector<std::byte> Bytes;

		// Publication identity, independent of the simulation clock.
		uint64_t Revision = 0;

		// The origin when the snapshot was taken, which may be older than the
		// one its last chunk is sent under.
		MessageOrigin Origin;

		// How many `Structure` messages were sent before this was taken. What
		// they said is in it.
		uint32_t Structures = 0;
	};

	// One component's changed rows, for one publication.
	//
	// @since v0.3
	struct ComponentDelta {
		// Which component this is, by name.
		//
		// **A name and not an id**, which is `AGENTS.md` rule 4 on the wire: two
		// processes register components in whatever order their code ran, so an
		// index means different things at each end.
		core::Name Component;

		// The rows that changed, in the order their values are packed.
		std::vector<ecs::Entity> Entities;

		// Those rows' values, back to back at the component's wire stride.
		//
		// **Parallel to `Entities` rather than interleaved with it**, so the
		// values are one memcpy per run of adjacent rows - which is what
		// `EachChangedBatch` yields and the reason it yields runs at all.
		std::vector<std::byte> Values;

		// Rows whose authoritative component was removed. NULL_ENTITY names a resource.
		std::vector<ecs::Entity> Removed = {};

		// Pose-lane entries for this component, `PoseCount` of them back to
		// back. See `Poses.hpp`. Only the pose component carries any, and only
		// server to client.
		//
		// @since v0.26
		std::vector<std::byte> Poses = {};
		uint32_t PoseCount = 0;
	};

	// What moved in one publication.
	//
	// @since v0.3
	struct Delta {
		// The tick this describes.
		uint64_t Tick = 0;

		// The tick this is a difference against.
		//
		// **What makes a lost datagram survivable.** A delta built from one
		// tick's dirty bits describes only that tick, so an entity that moved on
		// a tick nobody received and then went still would be wrong on that
		// client for ever. The baseline says what the sender believes the
		// receiver already has, and anything unconfirmed since is resent.
		uint64_t Baseline = 0;

		// @since v0.5
		uint16_t Part = 0;

		// @since v0.5
		bool Final = true;

		// One entry per component that moved.
		std::vector<ComponentDelta> Components;

		// Highest client input tick consumed before this authoritative state.
		// Client input ticks and world ticks have independent origins and rates.
		uint64_t ConsumedInput = 0;

		// Distinguishes publications at the same simulation tick.
		uint64_t Revision = 0;

		// Last fully acknowledged publication used to build this delta.
		uint64_t BaselineRevision = 0;

		// What every position in `Components` is relative to.
		MessageOrigin Origin;

		// How many `Structure` messages this client was sent before this. They
		// travel on another channel, and a tick is not whole without them.
		uint32_t Structures = 0;

		// The newest publication whose changes a client holds all of once this
		// tick is whole, positions and velocities of what it already had left
		// out. Older than `Revision` when the budget left rows for later. Read
		// from the final part alone.
		uint64_t Settled = 0;
	};

	// Which entities a client holds, and the three ways that changes.
	//
	// @since v0.5
	struct Structure {
		// The tick these changes belong to.
		uint64_t Tick = 0;

		// Entities the client should now hold.
		//
		// Carried at the sender's exact index *and* generation, because a handle
		// stored inside a component has to mean the same entity at both ends.
		std::vector<ecs::Entity> Created;

		// How many component rows each of `Created` has on the server, the
		// attribute row included, capped at 255. Empty, or as long as `Created`.
		//
		// The rows follow in deltas that the budget may spread over many ticks.
		// This is how a receiver knows that it holds all of an entity. Zero
		// says nothing, and the end of a whole tick has to do.
		//
		// @since v0.27
		std::vector<std::byte> Owed = {};

		// The publication these changes belong to, or zero when unsaid.
		uint64_t Revision = 0;

		// Entities that no longer exist anywhere.
		std::vector<ecs::Entity> Destroyed;

		// Entities that still exist and this client can no longer see.
		//
		// **Never merged with `Destroyed`, and that is the point of having
		// three.** A client told to destroy something it merely lost sight of
		// would delete a thing that is still there and then be wrong about it
		// the moment it came back into view.
		std::vector<ecs::Entity> Forgotten;
	};

	// What a player did in one tick.
	//
	// @since v0.3
	struct Input {
		// The tick the player made it on, which is what lets the server retire
		// exactly the inputs it consumed and leave the rest to be replayed.
		uint64_t Tick = 0;

		// The input itself, opaque here.
		//
		// **This module does not know what a game's input is**, and reading it
		// would be `replication` knowing what a component means - the same line
		// `ComponentDelta::Values` is on.
		std::vector<std::byte> Bytes;

		// Which input of this connection it is, counted from one, so one that
		// arrives twice counts once. Two inputs may carry the same tick, so the
		// tick cannot say that. Zero for one that is never repeated.
		//
		// @since v0.28
		uint64_t Sequence = 0;
	};

	// What `InputsAgain` may hold. Eight ticks at 60 a second is 133 ms, longer
	// than most bursts of loss, and all of it at its largest is one datagram.
	//@{
	inline constexpr size_t MAXIMUM_REPEATED_INPUTS = 8;
	inline constexpr size_t MAXIMUM_REPEATED_INPUT_BYTES = 96;
	//@}

	// The newest inputs, each of which was also sent as an `Input`.
	//
	// **It adds no input and removes none.** `Input` is reliable, so a lost one
	// comes again, but a round trip late and with every later one behind it. This
	// is what fills that gap from the next datagram that does arrive.
	//
	// @since v0.28
	struct InputsAgain {
		// `Input::Sequence` of the first. The rest follow without a gap.
		uint64_t First = 0;

		// Two to `MAXIMUM_REPEATED_INPUTS`, oldest first, ticks not descending.
		std::vector<Input> Inputs;
	};

	// Something this module carries and does not read.
	//
	// @since v0.13
	struct User {
		// The payload, whatever it is.
		//
		// **Reliable and ordered**, because that is the only promise worth
		// making about a message nobody here understands: an unreliable one
		// would be a feature every caller has to re-implement the recovery for,
		// and this module already has a reliable channel.
		std::vector<std::byte> Bytes;

		// The publication this goes after, or zero for a message that waits for
		// nothing. State travels on other channels, so without this a message
		// could be read before the instances it names were there.
		// See `Authority::MessageStamp` and `Replica::Await`.
		uint64_t After = 0;
	};

	// One group of replicated state, and the digest over it.
	//
	// @since v0.15
	struct AuditGroup {
		// Which group of *this audit* this is, counted from zero.
		//
		// A label for the answer to name rather than a place in anything the
		// two ends keep: the entities are listed below, so a group needs no
		// identity outside the message it arrived in.
		uint32_t Group = 0;

		// The entities the sender hashed, in the order it hashed them.
		//
		// **Listed rather than derived from the group number, and that is what
		// makes the comparison exact.** The sender audits only the rows this
		// client has already acknowledged, and a receiver working the
		// membership out for itself would include a row that is merely in
		// flight - reporting a disagreement about a value that is on its way.
		std::vector<ecs::Entity> Entities;

		// The digest of those entities' replicated values.
		assets::ContentHash Digest;
	};

	// What the server believes a client is holding, and the proof of it.
	//
	// @since v0.15
	struct GroupSignatures {
		// The tick the digests were taken at, and the only thing an answer may
		// name.
		uint64_t Tick = 0;

		// The components hashed, by name, in the order their ordinals count in.
		//
		// **Only the ones that produced a leaf**, which is what keeps this from
		// dominating the message: a slice of a few dozen entities touches a
		// fraction of what a host replicates, and naming the rest would spend
		// most of a datagram saying nothing.
		std::vector<core::Name> Components;

		// One entry per group in this audit's slice.
		std::vector<AuditGroup> Groups;
	};

	// A client saying which of an audit's groups it disagrees with.
	//
	// **Every field of this is hostile and the limit on it is the server's.**
	// A client claiming everything mismatches is asking the server to resend
	// the world, so nothing here is trusted: the tick has to be the audit the
	// server actually issued, the groups have to be ones it actually asked
	// about, and it may be answered once. See `Authority::Receive`.
	//
	// @since v0.15
	struct Disputed {
		// Which audit this answers.
		uint64_t Tick = 0;

		// The groups whose digests did not match, ascending.
		std::vector<uint32_t> Groups;
	};

	// The last tick a client applied in full.
	//
	// @since v0.3
	struct Applied {
		// The last tick the client applied in full.
		//
		// **In full is the load-bearing part.** A tick's delta may be several
		// messages, and acknowledging a partly-applied one would retire a
		// baseline the client does not actually hold.
		uint64_t Tick = 0;

		// Input acknowledgement actually received, independent of snapshot progress.
		uint64_t ConsumedInput = 0;

		// Last publication applied in full, including every multipart value.
		uint64_t Revision = 0;

		// The lanes this receiver decodes, as `LANE_*` bits from `Poses.hpp`.
		// A sender uses a lane only for a receiver that names it.
		//
		// @since v0.26
		uint8_t Lanes = 0;

		// The newest `Delta::Settled` this client reached.
		uint64_t Settled = 0;
	};

	// Writes an identity claim.
	//
	// @param writer   Where the bytes go.
	// @param identify The claim to write.
	// @since v0.9
	void WriteMessage(core::ByteWriter &writer, const Identify &identify);

	// Writes a message, including its kind and the protocol version.
	//
	// @param writer Where the bytes go.
	// @param chunk  The chunk to write.
	// @since v0.3
	void WriteMessage(core::ByteWriter &writer, const SnapshotChunk &chunk);
	// Writes a bounded component definition chunk.
	void WriteMessage(core::ByteWriter &writer, const SchemaChunk &chunk);

	// Writes a delta.
	//
	// @param writer Where the bytes go.
	// @param delta  The delta to write.
	// @since v0.3
	void WriteMessage(core::ByteWriter &writer, const Delta &delta);

	// Sets `Delta::Final` and `Delta::Settled` in a delta `WriteMessage` has
	// already encoded, for a sender that learns which part is the last one, and
	// what it left out, only after writing it.
	//
	// @param message An encoded delta.
	// @param settled What `Delta::Settled` says.
	// @since v0.27
	void MarkFinal(std::span<std::byte> message, uint64_t settled);

	// Writes a structural change.
	//
	// @param writer    Where the bytes go.
	// @param structure What the client should now hold.
	// @since v0.5
	void WriteMessage(core::ByteWriter &writer, const Structure &structure);

	// Writes an input.
	//
	// @param writer Where the bytes go.
	// @param input  The input to write.
	// @since v0.3
	void WriteMessage(core::ByteWriter &writer, const Input &input);

	// Writes inputs that were sent before, each as what differs from the last.
	//
	// @param writer Where the bytes go.
	// @param again  The run to write, within the bounds of its fields.
	// @since v0.28
	void WriteMessage(core::ByteWriter &writer, const InputsAgain &again);

	// Writes an acknowledgement.
	//
	// @param writer  Where the bytes go.
	// @param applied The tick applied.
	// @since v0.3
	void WriteMessage(core::ByteWriter &writer, const Applied &applied);

	// Writes a message this module does not read.
	//
	// @param writer Where the bytes go.
	// @param user   The payload.
	// @since v0.13
	void WriteMessage(core::ByteWriter &writer, const User &user);

	// Writes an audit.
	//
	// @param writer     Where the bytes go.
	// @param signatures The groups and their digests.
	// @since v0.15
	void WriteMessage(core::ByteWriter &writer, const GroupSignatures &signatures);

	// Writes an answer to an audit.
	//
	// @param writer   Where the bytes go.
	// @param disputed The groups that did not match.
	// @since v0.15
	void WriteMessage(core::ByteWriter &writer, const Disputed &disputed);

	// What a successful read produced.
	//
	// @since v0.3
	struct Message {
		// Which of the payloads below was filled in.
		MessageKind Kind = MessageKind::Applied;

		// The payloads, one per kind.
		//
		// **Every field rather than a union, and it costs what it costs.** A
		// message is parsed once per datagram and then acted on, so the saving a
		// union would buy is a few hundred bytes on one stack frame - against a
		// visitor at every site that handles a message, in a module where every
		// inbound field is hostile and the parsing is the part that has to stay
		// readable.
		//
		// **Only the one `Kind` names has been written.** `ReadMessage` leaves
		// the rest at their defaults, so a reader that switches on something
		// other than `Kind` is reading a value no sender sent.
		//@{
		SnapshotChunk Chunk;
		SchemaChunk Schema;
		replication::Delta Delta;
		replication::Structure Structure;
		replication::Input Input;
		replication::InputsAgain InputsAgain;
		replication::Applied Applied;
		replication::Identify Identify;
		replication::User User;
		replication::GroupSignatures Signatures;
		replication::Disputed Disputed;
		//@}
	};

	// Whose names a message may bring.
	enum class MessageNames : uint8_t {
		// Any. An authority says what exists, a replica learns it.
		Any,
		// Only those this process already has. A name is kept as long as the
		// process, so a client that could add one could add them for ever.
		Known,
	};

	// Reads a message, refusing anything that is not one.
	//
	// @param reader  The bytes to parse.
	// @param message Filled in on success; untouched otherwise.
	// @param names   Whose names it may bring. One it may not is malformed.
	// @return `false` on anything malformed. Drop it and count it.
	// @since v0.3
	bool ReadMessage(core::ByteReader &reader, Message &message, MessageNames names = MessageNames::Any);

	// What kind a message is, without parsing the rest of it.
	//
	// **`net::Packet::PeekChannel`'s shape, one layer up, and for the same
	// reason**: a router has to decide where a message goes before whoever
	// handles it has parsed it, and parsing twice to find out is the cost that
	// makes routing look expensive.
	//
	// @param message The bytes.
	// @return The kind, or nothing when the bytes are not a message this build
	//         understands.
	// @since v0.13
	std::optional<MessageKind> PeekMessageKind(std::span<const std::byte> message);

	// How many message kinds `MessageKind` declares.
	inline constexpr size_t MESSAGE_KINDS = static_cast<size_t>(MessageKind::InputsAgain) + 1;

	// Messages and bytes counted by message kind, for a network panel's traffic
	// breakdown. Bytes are whole messages as handed to or taken from a port,
	// before transport framing. A message this build cannot name lands in
	// `Unknown*`.
	struct TrafficBreakdown {
		std::array<uint64_t, MESSAGE_KINDS> Messages{};
		std::array<uint64_t, MESSAGE_KINDS> Bytes{};
		uint64_t UnknownMessages = 0;
		uint64_t UnknownBytes = 0;

		// Counts one message by peeking its kind.
		void Count(std::span<const std::byte> message);

		// Every byte counted, named or not.
		uint64_t TotalBytes() const;
	};

	// The most entities or components one message may carry.
	//
	// Bounds allocations caused by untrusted message counts.
	inline constexpr uint32_t MAXIMUM_ENTRIES = 1u << 20u;

	// The most parts one tick's delta may be split into.
	//
	// @since v0.5
	inline constexpr uint16_t MAXIMUM_PARTS = 1024;

	// The most groups one audit, or one answer to one, may name.
	//
	// Far below `MAXIMUM_ENTRIES` on purpose: an audit is a slice and an answer
	// is a subset of that slice, so a message naming hundreds of groups is a
	// message no honest sender produces. Bounding the parse is the cheap half
	// of `Authority::Receive`'s rate limit.
	//
	// @since v0.15
	inline constexpr uint32_t MAXIMUM_AUDIT_GROUPS = 256;
}

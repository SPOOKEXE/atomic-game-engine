#pragma once

// arch-waiver public-header: forward studio API. Collaborative editors share
// this complete edit-stream contract.

// One editor's change, arriving in everybody else's.
//
// Team create's replication layer, and it is the third of three pieces rather
// than a thing of its own. The unit was settled by `CommandLog`: a **committed
// waypoint**, handed over whole by `Watcher::Committed`, because a peer that
// applied half of a group would show a state the author never saw. The far end
// was settled by `ApplyForeignCommand`: somebody else's edit lands without entering
// this author's undo stack, because Ctrl+Z is a promise about what *you* did.
// What is here is the middle - an identity two editors share, and a wire.
//
// ## Why the identity is a path
//
// An `EditId` is **one log's own name** for an instance. Two editors issue them
// independently, so the sender's id 5 and the receiver's id 5 are two different
// instances and swapping the tables round would silently edit the wrong one.
//
// So nothing crosses but a path - the chain of names from the world's root -
// and every id on the wire is the *receiver's* own, minted as it applies. That
// is `AGENTS.md` rule 4 read strictly: a name crosses a boundary and a number
// does not, and an `EditId` is a number derived from the order one process
// happened to do things in.
//
// **A path is a list of names, not a joined string.** An instance may be called
// `a/b`, and a separator that can appear inside a name is a separator that
// eventually splits the wrong path.
//
// **Paths stay consistent because the stream is ordered.** A rename is itself a
// replicated property write, so everybody applies it at the same point in the
// same sequence - a path resolved against a document that has had every earlier
// edit applied is the path the sender meant. That is what the host's ordering
// buys, and it is why the relay goes through one process rather than
// peer-to-peer among the guests.
//
// ## Conflicts: take turns, and lose nothing
//
// **Ask, hold, edit, give back.** A guest asks the host before it publishes;
// the host hands out the subtree if it is free and queues the request behind
// whoever has it; the guest sends its waypoint; the host applies it, relays it,
// gives the subtree back and grants the next in line - `studio::EditLocks`.
//
// **Nobody's work is thrown away.** Two editors on one model do not race and
// they do not lose: the second edit lands *on top of* the first, in the order
// the host granted. That is the whole reason there is a queue rather than a
// refusal.
//
// **The person never waits.** Their edit is applied at their own machine the
// moment they make it; what waits for the grant is the *message*. A queued
// editor carries on working and their waypoints go out in the order the host
// lets them.
//
// **A waypoint is granted and applied whole.** Half of one is a state the
// author never saw, which is the same reason a waypoint is the unit at all - so
// a waypoint touching two models asks for the smallest subtree that covers
// both.
//
// **No history merge.** A guest's undo stack holds what that guest did. Undoing
// something a colleague has since built on is a conflict this layer does not
// have an answer for, and the honest shape of that is: an undo produces new
// edits, which replicate like any other - and go through the same holds.
//
// @tier L12 · client

#include <engine/assets/Signature.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/world/Universe.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <network/Advert.hpp>
#include <network/SessionKey.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <studio/Commands.hpp>
#include <studio/EditLocks.hpp>
#include <studio/InstancePath.hpp>
#include <utility>
#include <vector>

namespace studio {

	// One command, in the form that crosses.
	//
	// **Not a `Command`.** A command names ids and a world handle, both of which
	// are one process's own; this names paths and a world's name, which are
	// what two processes can agree on.
	//
	// @since v0.13
	struct EditRecord {
		// Which edit this is.
		CommandKind Kind = CommandKind::Create;

		// Which scene, by name. A world handle is an index into one process's
		// registry and means something else in another.
		std::string World;

		// What was edited. For a `Create` this is where it *will* be, which the
		// receiver never resolves - the document carries the name.
		InstancePath Subject;

		// Where it hung before, and where a rebuild hangs it.
		InstancePath OldParent;

		// Where it hangs now. `Reparent` only.
		InstancePath NewParent;

		// The subtree, for the kinds that rebuild one.
		std::string Document;

		// A canonical UI import's bounded binary document and one existing
		// attachment path per document root. Theme resources are document-local
		// and rebuild from the same bytes, so they need no wire handle.
		std::vector<std::byte> UiDocument;
		// Existing parents receiving the imported document roots.
		std::vector<InstancePath> UiImportParents;

		// One reference from the document to an existing instance. A subtree
		// still lands when one of these cannot be resolved.
		struct DocumentReference {
			// Property on the rebuilt node.
			std::string Property;
			// Target path in the world before this waypoint.
			InstancePath Target;
			// The document item holding the reference. Zero for a single node.
			uint32_t Item = 0;
			// The saved script component the property is a field of, if any.
			std::string Component{};
		};
		// References the document itself cannot carry.
		std::vector<DocumentReference> DocumentReferences;
		// Whether the document excludes children which survive the action.
		bool SingleNodeDocument = false;

		// One existing instance whose reference a rebuild restores.
		struct IncomingReference {
			// Reference property on the owner.
			std::string Property;
			// Owner path in the world before this record.
			InstancePath Owner;
			// The document item referred to. Zero for a single node.
			uint32_t Item = 0;
		};
		// References into a rebuilt document, which undoing its deletion must
		// point back at the rebuilt instance.
		std::vector<IncomingReference> IncomingReferences;

		// Which property changed, by name.
		std::string Property;

		// What the property is, so the text below can be read back.
		//
		// **The type crosses with the value.** `game::ParseValue` needs it, and
		// deriving it at the far end from the class table would mean a receiver
		// whose build has a different property type reading the sender's text
		// as something else.
		uint8_t PropertyType = 0;

		// The value before and after, as `game::FormatValue` wrote them.
		//
		// **Text rather than the struct.** A `PropertyValue` is the better part
		// of a kilobyte of every field at once, and its layout is a C++ struct
		// rather than a format - putting it on a wire would make an editor's
		// build a compatibility surface.
		//@{
		std::string Before;
		std::string After;
		//@}

		// Previous reference target path; empty means null.
		InstancePath BeforeReference;
		// New reference target path; empty means null.
		InstancePath AfterReference;

		// What to call this in an Edit menu.
		std::string Description;
	};

	// What one message on an edit stream is.
	//
	// **A closed list whose ordinal reaches a wire**, so a value may be added
	// at the end and none may be reordered.
	//
	// @since v0.13
	enum class EditFrame : uint8_t {
		// One committed waypoint's records, in the order they were made.
		Waypoint = 0,

		// A guest asking for a turn on a subtree, and giving one back. The host
		// answers a request with `Granted` when it is free, and with silence
		// when it is not - the grant arrives when the turn does.
		Request = 1,
		Release = 2,

		// The host telling everybody who holds what. A snapshot rather than a
		// difference: the table is small, it changes rarely, and a guest that
		// missed one difference would show the wrong person's name on a model
		// until something else happened to correct it.
		Locks = 3,

		// The host telling one guest that a subtree is theirs to edit now.
		//
		// **The only thing a guest waits for.** It arrives immediately when
		// nobody had the subtree, and when the person in front gives it back
		// otherwise.
		Granted = 4,

		// A guest saying it has arrived, and the host telling it which editor
		// it is.
		//
		// **A guest cannot work out its own number.** Holds are stamped with
		// the host's numbering, so without this a guest could see that
		// *somebody* holds a model and not whether that somebody is itself -
		// and would grey out its own work. The host answers with the current
		// table too, so a guest that joins a session already in progress does
		// not wait for the next change to see who is where.
		Hello = 5,
		Welcome = 6,

		// A guest's transient view and selection, sent to the host. Unlike a
		// waypoint this never enters document history or undo. The host hands
		// views on in a `PresenceBatch`.
		Presence = 7,
		PresenceGone = 8,
		// Explicit opt-in capability exchange. Edit traffic remains v3/v4.
		V5Hello = 9,
		V5Welcome = 10,

		// One line of team chat. A guest sends it to the host, which stamps
		// the author and relays it to everybody else.
		Chat = 11,

		// The host's team test as it stands: stopped, starting or running,
		// and where and how to join it. Sent on every change and to every
		// guest that says hello, so a late joiner sees a test already running.
		TeamTest = 12,

		// A guest asking the host to start a team test. Only the host starts
		// one, because the game server runs on the host's machine.
		TeamTestRequest = 13,

		// Every collaborator view that changed since the last batch, in one
		// message. The host sends this instead of relaying each `Presence`
		// on arrival, which kept host fan-out at one message per editor per
		// editor per update.
		PresenceBatch = 14,
	};

	// Whether the host's team test is running.
	//
	// **A closed list whose ordinal reaches a wire.**
	enum class TeamTestState : uint8_t {
		Stopped = 0,
		// The server process is launched and has not bound its port yet.
		Starting = 1,
		// The server is listening. Guests may launch a client against it.
		Running = 2,
	};

	// What a guest needs to join the host's team test.
	//
	// The address is not here: a guest reaches the test server at the same
	// host it reached the edit stream at, on `Port`.
	struct TeamTestOffer {
		// Whether there is anything to join.
		TeamTestState State = TeamTestState::Stopped;

		// The game server's UDP port on the host's machine.
		uint16_t Port = 0;

		// Which test this is, so a guest can tell a restarted test from the
		// one its client is already in.
		uint32_t Generation = 0;

		// The test's secret. The server identity and the one client identity
		// the server admits are both derived from it, so only editors in this
		// session can join and a guest can pin the server it reaches.
		std::array<std::byte, 32> Secret{};

		// The publisher the server's content is signed by, all zero for none.
		// Handed to each client as its root of trust for the relayed content.
		std::array<std::byte, 32> Publisher{};

		bool operator==(const TeamTestOffer &) const = default;
	};

	// One line of team chat.
	struct ChatLine {
		// Who wrote it, as the session numbers editors.
		EditorId Author = HOST_EDITOR;

		// The name the author chose for themselves.
		std::string Name;

		// What they wrote. One line, at most `MAXIMUM_CHAT_BYTES`.
		std::string Text;

		// When the author sent it, in Unix seconds by the author's clock.
		// Display only: nothing orders or expires by it.
		uint64_t SentAtUnixSeconds = 0;
	};

	// The longest chat line, in bytes. Longer input is cut, not refused.
	inline constexpr size_t MAXIMUM_CHAT_BYTES = 400;

	// The longest author name a chat line or a presence may carry, in bytes.
	inline constexpr size_t MAXIMUM_DISPLAY_NAME_BYTES = 64;

	// How many chat lines an editor keeps. Older lines are dropped first.
	inline constexpr size_t MAXIMUM_CHAT_HISTORY = 200;

	// Makes chat text safe to show and send: control characters become
	// spaces, surrounding spaces go, and the result is cut to `limit` bytes
	// on a UTF-8 character boundary.
	//
	// @param text  What somebody typed or what arrived.
	// @param limit The most bytes to keep.
	// @return The cleaned text, empty when nothing printable was left.
	std::string CleanChatText(std::string_view text, size_t limit = MAXIMUM_CHAT_BYTES);

	// The latest cursor and selection state published by another editor.
	struct RemotePresence {
		// The session id of the editor publishing this state.
		EditorId Editor = HOST_EDITOR;

		// The display name shown beside the remote cursor.
		std::string DisplayName;

		// The world containing the remote editor's selection.
		std::string World;

		// The remote editor's camera or cursor position in that world.
		engine::core::Vector3 Position{};

		// The selected instance path, if one is selected.
		InstancePath Selection;

		// The sender's timestamp for this presence update, in seconds.
		double UpdatedAtSeconds = 0.0;

		// In a `PresenceBatch`: only `Position` is carried, and the rest is
		// as the last full entry for this editor said. A moving camera is
		// almost every update, and the name and path are most of the bytes.
		bool PositionOnly = false;
	};

	// One message, whichever kind it is.
	//
	// @since v0.13
	struct EditMessage {
		// Which kind, and therefore which fields below carry anything.
		EditFrame Kind = EditFrame::Waypoint;

		// V5 capability exchange identities. The welcome echoes the guest id.
		network::SessionId GuestSession;
		// The host's session identity, sent in the v5 welcome.
		network::SessionId HostSession;

		// `Waypoint`.
		std::vector<EditRecord> Records;

		// `Request`, `Release` and `Granted`.
		InstancePath Subject;

		// `Welcome`, `Presence` and `PresenceGone`.
		EditorId Holder = HOST_EDITOR;

		// `Locks`.
		//
		// **Remaining seconds rather than an absolute expiry**, because two
		// editors have no clock in common - the host's `now` means nothing on a
		// guest, and a lease stamped with it would look already lapsed or
		// eternal depending on which machine booted first.
		std::vector<Lease> Locks;

		// `Presence`. World and instance identities are names for the same
		// reason edit records use them, while the position is presentation only.
		std::string DisplayName;

		// The world containing the presence update.
		std::string PresenceWorld;

		// The position associated with the presence update.
		engine::core::Vector3 PresencePosition{};

		// The selected instance path associated with the presence update.
		InstancePath PresenceSelection;

		// `PresenceBatch`. Each entry's `Editor` says whose view it is.
		std::vector<RemotePresence> Presences;

		// `Chat`. The host overwrites `Author` with the sender's number.
		ChatLine Chat;

		// `TeamTest`.
		TeamTestOffer Test;
	};

	// Encodes one waypoint's records.
	//
	// @param records The records, in the order they were made.
	// @return The bytes.
	// @since v0.13
	std::vector<std::byte> EncodeEdits(std::span<const EditRecord> records);

	// Encodes any message.
	//
	// @param message The message.
	// @return The bytes.
	// @since v0.13
	std::vector<std::byte> EncodeMessage(const EditMessage &message);

	// Decodes what `EncodeMessage` wrote.
	//
	// Every byte is hostile: it arrived over a link from another editor, and an
	// editor somebody joined is an editor somebody can send anything to.
	//
	// @param bytes The bytes.
	// @return The message, or nothing when the bytes are not one.
	// @since v0.13
	std::optional<EditMessage> DecodeMessage(std::span<const std::byte> bytes);

	// Decodes a waypoint, refusing every other kind.
	//
	// @param bytes The bytes.
	// @return The records, or nothing when the bytes are not a waypoint.
	// @since v0.13
	std::optional<std::vector<EditRecord>> DecodeEdits(std::span<const std::byte> bytes);

	// Turns a log's commands into records.
	//
	// Called on the sending side, from `CommandLog::Watcher::Committed`, while
	// the instances the commands name still exist - which is why it takes the
	// universe: a path is read out of the store.
	//
	// @param log      The log the commands came from.
	// @param universe The worlds they were made in.
	// @param commands One waypoint's worth.
	// @return The records. Shorter than `commands` when one named something
	//         that has already gone.
	// @since v0.13
	std::vector<EditRecord>
	DescribeEdits(CommandLog &log, engine::world::Universe &universe, std::span<const Command> commands);

	// Applies records to this editor's worlds.
	//
	// **Every id in the commands it builds is this log's own**, minted as it
	// goes - see the note at the top of this file on why the sender's cannot be
	// used. A `Create` gets a fresh one that applying binds to whatever it
	// rebuilds; everything else resolves its path and tracks what it found.
	//
	// @param log      The log to apply through, which is what keeps the edits
	//        out of this author's undo stack.
	// @param universe The worlds to apply into.
	// @param records  One waypoint's worth.
	// @return How many landed. A record naming a scene this editor does not
	//         have, or an instance it cannot find, is dropped and counted out.
	// @since v0.13
	size_t
	ApplyEdits(CommandLog &log, engine::world::Universe &universe, std::span<const EditRecord> records);

	// What an edit stream has carried.
	//
	// @since v0.13
	struct EditCounters {
		// Waypoints this editor put on the wire.
		uint64_t Sent = 0;

		// Waypoints that arrived.
		uint64_t Received = 0;

		// Individual commands applied out of them.
		uint64_t Applied = 0;

		// Waypoints relayed to the other guests. Host only.
		uint64_t Relayed = 0;

		// Waypoints the link would not take.
		uint64_t Undelivered = 0;

		// Payloads that were not a message.
		uint64_t Malformed = 0;

		// Waypoints that had to wait for a turn.
		//
		// **Counted apart from `Malformed`**, because they are different
		// events: one is somebody working where you are - which is ordinary and
		// costs nothing but a moment - and the other is a peer speaking a
		// language this build does not.
		//
		// @since v0.13
		uint64_t Queued = 0;
	};

	// The editors in one team-create session, and the edits between them.
	//
	// **A host and its guests rather than a mesh**, and the ordering is the
	// reason: paths only resolve to the same instance everywhere if everybody
	// applies the same edits in the same order, and one process deciding that
	// order is the cheapest way to have one. The host applies an incoming edit
	// and relays it; a guest applies what the host sends.
	//
	// It carries edits over the link `replication` already owns - see
	// `replication::Listener::SendTo`. A second session type beside that one is
	// the thing this design refuses.
	//
	// @since v0.13
	class EditStream {
	  public:
		// Hosts a session on a transport.
		//
		// @param transport The wire. Borrowed, not owned.
		// @param log       The log to apply arriving edits through.
		// @param universe  The worlds to apply them into.
		// @param editorLimit The most editors including the host, or zero for the
		//        listener's bounded default.
		// @param accessKey The invitation key for a private stream, or null for a
		//        public stream.
		// @param enableV5Handshake Advertise the experimental handshake only.
		// @return The stream.
		static std::unique_ptr<EditStream> Host(
			engine::net::Transport &transport,
			CommandLog &log,
			engine::world::Universe &universe,
			uint16_t editorLimit = 0,
			const network::SessionKey *accessKey = nullptr,
			bool enableV5Handshake = false
		);

		// Joins a session hosted elsewhere.
		//
		// @param transport  The wire. Borrowed, not owned.
		// @param host       Where the host is.
		// @param nowSeconds The current time.
		// @param log        The log to apply arriving edits through.
		// @param universe   The worlds to apply them into.
		// @param accessKey  The invitation key for a private stream, or null for a
		//        public stream.
		// @param enableV5Handshake Request the experimental handshake only.
		// @return The stream.
		static std::unique_ptr<EditStream> Join(
			engine::net::Transport &transport,
			const engine::net::Endpoint &host,
			double nowSeconds,
			CommandLog &log,
			engine::world::Universe &universe,
			const network::SessionKey *accessKey = nullptr,
			bool enableV5Handshake = false
		);

		~EditStream();

		EditStream(const EditStream &) = delete;
		EditStream &operator=(const EditStream &) = delete;

		// Who is holding what, as this editor last heard it.
		//
		// On a host this is the table itself. On a guest it is the last
		// snapshot the host sent, and it is never consulted to decide
		// anything - a decision two processes could reach differently is a
		// decision that will be.
		//
		// @return The table.
		// @since v0.13
		const LockTable &Locks() const {
			return Holds;
		}

		// Which editor this one is, as the session numbers them.
		//
		// @return `HOST_EDITOR` for a host, or what the host called this guest.
		// @since v0.13
		EditorId Self() const {
			return Me;
		}

		// How many of this editor's waypoints are waiting for a turn.
		//
		// **For a panel, and it is the honest thing to show**: an edit that has
		// not replicated yet is not an edit that failed, and a person watching
		// a colleague's screen not change wants to know which.
		//
		// @return The count, zero when everything has gone.
		//
		// **Not called `Waiting`**, which is the name of the queue entry a
		// lock table hands back - one word for a count and a record would make
		// `for (const Waiting &...)` inside this class resolve to the method.
		size_t Backlog() const {
			return Pending.size();
		}

		// Puts one waypoint on the wire.
		//
		// **What `CommandLog::Watcher::Committed` hands over, and nothing
		// else.** An undo or redo arrives here as the forward edit it made, so
		// peers keep the same document without sharing anybody's history.
		//
		// @param waypoint   Which waypoint it is, so a refusal can name it.
		// @param commands   One waypoint's worth.
		// @param nowSeconds The current time.
		// @return Whether it went.
		bool Publish(uint64_t waypoint, std::span<const Command> commands, double nowSeconds);

		// Publishes this editor's transient cursor and selection state.
		//
		// @param presence The state to publish.
		// @param nowSeconds The current time in seconds.
		void PublishPresence(const RemotePresence &presence, double nowSeconds);

		// Returns the most recent presence state received from remote editors.
		//
		// @return The retained remote presence records.
		std::span<const RemotePresence> RemotePresences() const {
			return Presences;
		}

		// Sends one line of team chat to everybody in the session.
		//
		// The line is cleaned and cut with `CleanChatText`, and kept in this
		// editor's own history at once. A host sends it to every guest; a guest
		// sends it to the host, which relays it.
		//
		// @param name       The author's chosen name.
		// @param text       What they typed.
		// @param unixSeconds The author's wall clock, for display.
		// @param nowSeconds The current time.
		// @return `false` when nothing printable was typed or the link is down.
		bool SendChat(std::string_view name, std::string_view text, uint64_t unixSeconds, double nowSeconds);

		// The most recent chat lines, oldest first, at most
		// `MAXIMUM_CHAT_HISTORY` of them.
		std::span<const ChatLine> Chat() const {
			return ChatHistory;
		}

		// How many chat lines this editor has ever held, including dropped
		// ones. A panel compares it with what it last showed to count unread.
		uint64_t ChatCount() const {
			return ChatTotal;
		}

		// Tells every guest the state of the host's team test. Host only.
		//
		// @param offer      What to announce. Stored and sent to late joiners.
		// @param nowSeconds The current time.
		void OfferTeamTest(const TeamTestOffer &offer, double nowSeconds);

		// The team test as this editor last heard of it. On a host it is what
		// `OfferTeamTest` stored; on a guest it is the host's last word, reset
		// to stopped when the link goes down.
		const TeamTestOffer &TeamTest() const {
			return Test;
		}

		// Asks the host to start a team test. Guest only.
		//
		// @param name       The asker's chosen name, shown to the host.
		// @param nowSeconds The current time.
		// @return `false` on a host or when the link would not take it.
		bool RequestTeamTest(std::string_view name, double nowSeconds);

		// One guest that asked for a team test. Host only.
		struct TestRequest {
			EditorId Editor = HOST_EDITOR;
			std::string Name;
		};

		// Who has asked for a team test since the host last cleared the list.
		// One entry per editor, however often they asked.
		std::span<const TestRequest> TeamTestRequests() const {
			return TestRequests;
		}

		// Forgets the requests, once the host has answered them.
		void ClearTeamTestRequests() {
			TestRequests.clear();
		}

		// Carries what is waiting, in both directions.
		//
		// @param nowSeconds The current time.
		void Pump(double nowSeconds);

		// Whether this end is the one that orders the session.
		//
		// @return `true` for a host.
		bool Hosting() const {
			return Server != nullptr;
		}

		// Whether a guest's link is up.
		//
		// @return `true` once admitted. Always `true` for a host, which needs
		//         nobody's permission to edit its own document.
		bool Connected() const;

		// True only after the opt-in v5 handshake completes on a guest.
		bool V5HandshakeComplete() const {
			return V5HostSession.IsValid();
		}

		// Three accepted offers received no answer within the retry window.
		bool V5HandshakeExhausted() const {
			return V5Exhausted;
		}

		// Host-side count of v5 offers whose response entered the transport.
		size_t V5OffersAccepted() const {
			return V5Members.size();
		}

		// How many editors are in, including this one.
		//
		// **A peer whose handshake has not finished is not in.** Under QUIC a
		// connection exists before it can carry anything, so a host that counted
		// it would show a person an editor who would miss whatever they typed
		// next - `replication::Listener::Carrying` is the number this reads.
		//
		// @return The count.
		size_t Editors() const;

		// What this stream has carried.
		//
		// @return The counters.
		const EditCounters &Counters() const {
			return Tally;
		}

	  private:
		EditStream(CommandLog &log, engine::world::Universe &universe) : Log(&log), Worlds(&universe) {}

		// Applies a payload that arrived, and relays it when hosting.
		void
		Receive(std::span<const std::byte> payload, double nowSeconds, engine::replication::ClientId from);

		// One waypoint this editor has made and not yet been allowed to send.
		//
		// **The records rather than the commands**, because a path is read out
		// of the store while the instances still exist and a queued waypoint
		// may outlive them - a delete's subject is gone by the time the turn
		// comes round.
		struct Held {
			// The subtree the whole waypoint asked for.
			InstancePath Subject;

			// What to send once the turn arrives.
			std::vector<std::byte> Payload;

			// The same waypoint, kept unencoded so it can be *replayed*.
			//
			// **This is what makes an optimistic edit converge.** A person's
			// edit is applied at their own machine the moment they make it, and
			// somebody else's may then arrive from the host having been ordered
			// *before* it - at which point this machine holds the wrong answer
			// and everybody else holds the right one. Re-applying what is still
			// waiting, after each foreign waypoint, puts it back on top. That
			// is the loser's view of "applied on top after the first person".
			std::vector<EditRecord> Records;

			// This editor's own ids for the instances the waypoint created. A
			// replay moves them behind a foreign waypoint instead of creating
			// them again, so sibling order matches the host's.
			std::vector<std::pair<engine::world::WorldId, EditId>> Created;

			// When the request was last sent, so a lost grant is asked for
			// again rather than waited on for ever.
			double AskedAtSeconds = 0.0;
		};

		// Sends the table to every guest. Host only.
		void PublishLocks(double nowSeconds);

		// Sends what a granted subtree was waiting to say.
		void Flush(const InstancePath &granted, double nowSeconds);

		// Tells one editor a subtree is theirs. Host only.
		void Grant(EditorId editor, const InstancePath &path, double nowSeconds);

		// Notes which client an editor id belongs to, so a grant can be
		// addressed. Host only.
		void Remember(EditorId editor, engine::replication::ClientId client);

		// Removes a disconnected client from the session's address table.
		void Forget(engine::replication::ClientId client);
		// Retry v5 welcome responses that have not entered the transport.
		void FlushV5Welcomes(double nowSeconds);

		// Keeps one chat line, dropping the oldest past the history cap.
		void Remember(ChatLine line);

		// Takes one chat token from an editor's allowance. Host only.
		bool AllowChat(EditorId editor, double nowSeconds);

		// Stores one remote view, replacing that editor's last one.
		void Adopt(RemotePresence presence);

		// Sends the views that changed since the last batch. Host only.
		void FlushPresences(double nowSeconds);

		// Sends to every editor that completed the edit-stream hello.
		size_t Broadcast(
			std::span<const std::byte> payload, double nowSeconds, engine::replication::ClientId except = {}
		);

		CommandLog *Log = nullptr;
		engine::world::Universe *Worlds = nullptr;

		// Who is holding what. Authoritative on the host, a copy on a guest.
		LockTable Holds;

		// Which editor this one is. A guest learns it from the host.
		EditorId Me = HOST_EDITOR;

		// Whether this guest has said hello. Once, when the link comes up.
		bool Greeted = false;
		bool V5Enabled = false;
		network::SessionId V5LocalSession;
		network::SessionId V5HostSession;
		double V5LastHelloAt = -1.0;
		uint8_t V5HelloAttempts = 0;
		bool V5Exhausted = false;
		std::vector<std::pair<engine::replication::ClientId, network::SessionId>> V5Members;
		struct V5PendingWelcome {
			engine::replication::ClientId Client;
			network::SessionId Guest;
			double RetryAtSeconds = 0.0;
		};
		std::vector<V5PendingWelcome> V5PendingWelcomes;

		// How long a guest waits for a grant before asking again.
		//
		// Longer than a round trip and shorter than a person notices. One lost
		// datagram must not strand an edit.
		static constexpr double RETRY_SECONDS = 1.0;

		// Waypoints made and not yet allowed out, oldest first.
		//
		// **Oldest first, because that is the order they were made in.** An
		// editor's own edits must reach everybody else in the order they
		// happened, whatever order the turns come back in.
		std::vector<Held> Pending;

		// Which client each editor id belongs to, so a grant can be addressed.
		// Host only.
		std::vector<std::pair<EditorId, engine::replication::ClientId>> Members;
		std::vector<RemotePresence> Presences;

		// Host only: editors whose view changed since the last batch, and
		// when the last batch went.
		std::vector<EditorId> PresenceChanged;
		double PresenceFlushedAt = -1.0;

		// Host only: each view as the last batch carried it, so a batch can
		// send a position alone when nothing else changed.
		std::vector<RemotePresence> Batched;

		// How often the host batches views. Matches the editor's own presence
		// cadence, so batching adds at most one cadence of delay.
		static constexpr double PRESENCE_BATCH_SECONDS = 0.1;

		// What this editor last published, so an unchanged view is not sent
		// again.
		std::optional<RemotePresence> PresenceSent;

		// Chat history, and the total ever held.
		std::vector<ChatLine> ChatHistory;
		uint64_t ChatTotal = 0;

		// Host only: each guest's chat allowance, refilled at
		// `CHAT_LINES_PER_SECOND` up to `CHAT_BURST`.
		struct ChatAllowance {
			EditorId Editor = HOST_EDITOR;
			double Tokens = 0.0;
			double RefilledAt = 0.0;
		};
		std::vector<ChatAllowance> ChatAllowances;
		static constexpr double CHAT_LINES_PER_SECOND = 1.0;
		static constexpr double CHAT_BURST = 5.0;

		// The team test as last offered or heard of.
		TeamTestOffer Test;

		// Host only: who asked for a team test.
		std::vector<TestRequest> TestRequests;

		// Domain-separated identities derived from a private invitation key.
		// The listener and connector borrow these. Declaring the identities first
		// makes them outlive those borrowers during the destructor's reverse walk.
		//@{
		std::optional<engine::assets::SigningKey> ServerIdentity;
		std::optional<engine::assets::SigningKey> ClientIdentity;
		std::optional<engine::assets::PublicKey> RequiredClientIdentity;
		//@}

		bool Private = false;
		uint16_t EditorLimit = 0;

		// Exactly one of these. A host orders; a guest is ordered.
		std::unique_ptr<engine::replication::Listener> Server;
		std::unique_ptr<engine::replication::Connector> Client;

		// The store a guest's connector writes its replica into.
		//
		// **Unused, and it has to exist.** `Connector::Poll` takes a store
		// because its ordinary job is a replicated world; this session carries
		// no world at all - the document is the thing being shared and it is
		// shared as edits. So the replica is an empty store nothing reads,
		// which is cheaper and clearer than a second Poll that skips it.
		std::unique_ptr<engine::ecs::Store> Unused;

		// The clock the poll is running at, for the handlers the links call
		// back into. A handler is invoked from inside `Poll` and has no
		// argument to carry a time on, and reading one here would put a wall
		// clock in the middle of a tick - which `net/AGENTS.md` bans.
		double PollingAt = 0.0;

		EditCounters Tally;
	};
}

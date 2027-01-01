#pragma once

// The client's half: what arrives, and what it does to the local world.
//
// **A replica is always some amount behind and sometimes wrong.** Correcting it
// is the normal case rather than an error path, and nothing here treats a
// correction as a fault.
//
// **A snapshot is reassembled before it is applied.** Chunks arrive out of
// order and some do not arrive at all; a client that applied them as they came
// would spend the join holding a world that is part old and part new. The
// reassembly buffer is sized from the total the first chunk declares and
// refuses anything claiming to run past it.
//
// **A join may arrive as two blobs, and only the second one ends it.** A server
// that declared an `Authority::SetPreface` sends what it wants seen first as its
// own snapshot, finished before the world's begins; `Prefaced` says that has
// landed and `Joined` still says the world has.
//
// **Reconciliation needs no cross-machine determinism.** The client drifting is
// expected; correcting the drift is the mechanism. Nothing here may assume the
// two machines compute the same floats.
//
// @tier L12 · shared

#include <engine/ecs/StoreFwd.hpp>
#include <engine/replication/Audit.hpp>
#include <engine/replication/Poses.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/ReceivedRanges.hpp>

#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::replication {
	class ReplicationObservations;
	struct WriteOutcome;

	// Why a message was refused.
	//
	// A `bool` was enough while the only caller was a test. Once a client
	// disconnects on a protocol error, "malformed" and "for a tick I already
	// applied" are different operational facts and only one of them is a
	// reason to drop the connection.
	//
	// @since v0.3
	enum class ApplyStatus : uint8_t {
		// Applied, or accepted as a chunk that is not the last.
		Ok,

		// The bytes are not a message this build reads.
		Malformed,

		// Well formed, and about a tick this replica has already passed. Not an
		// error: an unreliable transport reorders, and the newer state is
		// already applied.
		Stale,

		// A chunk that does not fit the snapshot being reassembled.
		BadChunk,

		// The reassembled snapshot could not be restored.
		BadSnapshot,

		// Names a component this build has not registered. The world would come
		// back narrower than it was sent, so it does not come back.
		UnknownComponent,
	};

	// Returns a stable, human-readable name for an apply status.
	//
	// @param status The status to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(ApplyStatus status);

	// Applies what the server sends to a local world.
	//
	// @since v0.3
	class Replica {
	  public:
		// Takes one message and applies it.
		//
		// @param store   The local world.
		// @param message The bytes as they arrived.
		// @return Why it was refused, or `Ok`.
		ApplyStatus Receive(ecs::Store &store, std::span<const std::byte> message);

		// Names this replica's copied observation identity and optional record
		// sink. The sink receives metadata only and cannot affect the local world.
		void SetObservations(
			core::Name world, core::Name authority, ClientId client, ReplicationObservations *observations
		);

		// The last tick applied in full.
		//
		// **In full means two things and both are checked.** Every part of the
		// tick's delta arrived - see `Delta::Part` - and every value in them
		// reached a row this client holds. The server retires everything a tick
		// carried the moment this is acknowledged, so a tick that was short of
		// either is not one this may name.
		//
		// It skips rather than stalls. A tick with a part missing is passed
		// over as soon as a later complete one lands, because everything the
		// missing part carried is still unconfirmed and rides that later tick.
		//
		// Zero before the snapshot has finished arriving - a client that
		// acknowledged a tick it had not applied would stop the server sending
		// the thing it is still waiting for.
		//
		// @return The tick.
		uint64_t Applied() const {
			return Applied_;
		}

		// Latest completely applied publication, independent of the simulation tick.
		uint64_t PublicationRevision() const {
			return AppliedRevision_;
		}

		// Client input clock acknowledged by the latest complete world update.
		uint64_t ConsumedInput() const {
			return ConsumedInput_;
		}

		// Whether the joining snapshot has finished arriving and been applied.
		//
		// @return `true` once the world is usable.
		bool Joined() const {
			return Joined_;
		}

		// Whether what the server put in front of the world has arrived.
		//
		// **The window between this and `Joined` is what a loading screen is
		// for**, and it is the whole point of there being two blobs: the
		// entities `Authority::SetPreface` claimed are in the store and drawable
		// while the world they cover is still crossing.
		//
		// Stays `true` across a re-snapshot, because it is a fact about what
		// this replica holds rather than about the join in progress.
		//
		// @return `true` once the preface has been applied. Always `false` for a
		//         server that declared no preface, which is one blob and no
		//         window.
		// @since v0.15
		bool Prefaced() const {
			return Prefaced_;
		}

		// Called at the instant the preface is applied, with the store it went
		// into.
		//
		// **Because the moment `Prefaced` names cannot be polled for.** One
		// `Connector::Poll` drains the socket and applies everything that was in
		// it, so the preface and the first of the world behind it routinely land
		// in the same call - and anything checking `Prefaced()` between polls
		// sees a replica that has already joined and a store that already holds
		// the world. The window is real on the wire and invisible from outside
		// it. This is the only place it is observable.
		//
		// Runs before anything of the world behind the preface has been applied,
		// and once per preface. Replaced rather than added to.
		//
		// @param callback What to run, or `{}` to stop listening.
		// @since v0.15
		void OnPreface(std::function<void(ecs::Store &)> callback) {
			Preface_ = std::move(callback);
		}

		// --- messages that go after the world -----------------------------------
		//
		// A message names instances, and the world they are in comes on other
		// channels. So one that says `User::After` is held here until this replica
		// has everything of that publication, and every one behind it is held too.
		// `docs/system-plans/archive/network-sim-and-multiplayer.md` has the reasons.
		//
		// What ends the wait, in every case there is:
		//
		//  - The publication came, or a later copy of the whole world did.
		//  - What the message named left this client's view. The publication still
		//    settles, and the instance reads as nil.
		//  - The world went on at another host. `TakeHeld` and `Resume` bring the
		//    messages to the new connection, and its first copy of the world
		//    releases them, before anything that host sent.
		//  - The connection ended. They go with it, as one still on the wire does.
		//  - `HELD_PUBLICATIONS` went by. `Overdue` says so, and the caller closes
		//    the connection, because a sender that keeps the rule cannot do this.

		// The newest publication this replica has everything of, except the newest
		// position and velocity of what it already had. Zero before the join.
		//
		// @since v0.28
		uint64_t Settled() const {
			return Settled_;
		}

		// Whether a message is heard as soon as it arrives. One whose world is here
		// already is, because the server knows that then and stamps nothing that
		// follows, which would be heard ahead of it.
		//
		// @param after The message's `After`. Hold the message with `Await` when not.
		// @since v0.28
		bool HearsNow(uint64_t after) const {
			return after == 0 || (after <= Settled_ && Held_.empty());
		}

		// Takes a message whose `After` is not zero.
		//
		// @return `false` when too many are held already, which a sender that keeps
		//         to `MAXIMUM_STAMPED_MESSAGES` never reaches.
		// @since v0.28
		bool Await(replication::User &&message);

		// The payloads of the held messages whose turn has come, in the order they
		// were sent. Call after the last `Receive` of a poll.
		//
		// @since v0.28
		std::vector<std::vector<std::byte>> TakeReady();

		// Every held payload, in order, for another connection to `Resume`.
		//
		// @since v0.28
		std::vector<std::vector<std::byte>> TakeHeld();

		// Holds what `TakeHeld` of an earlier connection gave, in front of
		// everything else, until this replica has a world.
		//
		// @return `false` when that is more than may be held.
		// @since v0.28
		bool Resume(std::vector<std::vector<std::byte>> &&held);

		// Whether the front message has been held through `HELD_PUBLICATIONS`.
		//
		// @since v0.28
		bool Overdue() const;

		// The most publications a message is held through: a minute at sixty a
		// second. A client this far behind has been sent the world again long ago.
		static constexpr uint64_t HELD_PUBLICATIONS = 3600;

		// How much of the joining snapshot is still missing, in bytes.
		//
		// @return The outstanding byte count, zero once joined.
		size_t SnapshotOutstanding() const;

		// The message that tells the server what has been applied.
		//
		// @return The encoded `Applied` message, or empty before the join.
		std::vector<std::byte> Acknowledge() const;

		// The answer to the last audit, if it found anything.
		//
		// **Drained rather than repeated, and the server would refuse a repeat
		// anyway.** An audit may be answered once - see `Authority::Receive` -
		// so a replica that kept offering the same answer would be producing
		// upstream traffic that is by construction thrown away.
		//
		// Empty is the normal case and the one to expect: it means the last
		// audit agreed, or none has arrived.
		//
		// @return The encoded `Disputed` message, or empty when there is
		//         nothing to say.
		// @since v0.15
		std::vector<std::byte> Dispute();

		// Entities the server said to forget.
		//
		// **Not destroyed.** They are out of view, not gone - a client that
		// destroyed them would be wrong about the world the moment they came
		// back. The caller decides what stopping drawing them means; this only
		// says which. See `Structure::Forgotten`.
		//
		// @return The entities, valid until the next `Receive`.
		std::span<const ecs::Entity> Forgotten() const {
			return Forgotten_;
		}

		// Clears the forget list, once the caller has acted on it.
		void ClearForgotten();

		// What this replica has seen.
		//
		// @since v0.3
		struct Statistics {
			// Snapshots applied. More than one means the server decided this
			// client had fallen too far behind to catch up with deltas.
			//
			// The world blob only. A preface is half a join rather than a
			// snapshot of anything, and counting it here would make every
			// re-snapshot look like two.
			uint64_t Snapshots = 0;

			// Prefaces applied, which is one per join on a server that declares
			// one and zero on a server that does not.
			//
			// @since v0.15
			uint64_t Prefaces = 0;

			// Standalone oversized component slices applied in full.
			uint64_t Overlays = 0;

			// Deltas applied.
			uint64_t Deltas = 0;

			// Component rows those deltas carried, pose lane included.
			//
			// @since v0.28
			uint64_t Rows = 0;

			// Deltas applied in part, because a value named a row this client
			// does not hold yet.
			//
			// Ordinary while a creation is in flight on the reliable channel and
			// the values that follow it are not. A figure that keeps climbing on
			// a link losing nothing is a server naming entities it never
			// announced.
			uint64_t Partial = 0;

			// Ticks a part of never arrived, so they were never acknowledged.
			//
			// **The number that says D00013's hole is being hit rather than
			// argued about.** A tick's delta goes out as however many
			// independently applicable messages it takes; losing one leaves the
			// tick short of a part, and a tick with a part missing is not
			// acknowledged - so every value it carried stays unconfirmed on the
			// server and comes back on the next tick. One of these costs one
			// tick of acknowledgement and nothing else.
			//
			// A figure that tracks the tick count is a link losing more than
			// the delta path can absorb: no tick ever completes, nothing is
			// acknowledged, and the server re-snapshots this client after
			// `AuthoritySettings::ResnapshotAfterTicks`. That is the bound on
			// the wait and it is deliberately the one that already existed.
			uint64_t Incomplete = 0;

			// Structural messages applied.
			//
			// Counts resends too, and deliberately: a figure well above the
			// number of entities that came and went is the reliable channel
			// covering real loss, which is the one place that shows.
			uint64_t Structures = 0;

			// Messages refused as malformed.
			uint64_t Malformed = 0;

			// Messages about a tick already passed. Not an error - an
			// unreliable transport reorders - but a figure that climbs is a
			// link delivering more late than useful.
			uint64_t Stale = 0;

			// Children waiting now for a parent that cannot be linked yet.
			//
			// `ecs.Hierarchy` crosses as a parent handle and the tree is rebuilt
			// from it, and a child's row may come ticks before its parent's own.
			// It is out of the tree until then. A figure that does not go back
			// to zero means the sender is emitting children of rows this replica
			// is not being sent: an interest filter that admits one half of a
			// pair, or two builds that disagree about what is replicated.
			//
			// @since v0.27
			uint64_t Waiting = 0;

			// Children given up on because `MAXIMUM_DEFERRED` were waiting. Each
			// is a root the sender never made one. **A number that should stay
			// at zero.**
			//
			// @since v0.18
			uint64_t Orphaned = 0;

			// Audits checked against this replica's own copy.
			//
			// @since v0.15
			uint64_t Audits = 0;

			// Groups an audit found this replica disagreeing about.
			//
			// **A steady zero is the state the delta path claims to keep this
			// replica in**, and anything else is divergence that no ordinary
			// message would ever have reported - see `Audit.hpp`. It costs one
			// small message upstream and the server resends the group.
			//
			// @since v0.15
			uint64_t Mismatched = 0;

			// Pose-lane entries received and decoded, and those skipped because
			// their slot or baseline was not held. A skipped entry leaves its
			// publication incomplete, so the sender keeps it outstanding.
			//
			// @since v0.26
			//@{
			uint64_t Poses = 0;
			uint64_t PoseMisses = 0;
			//@}

			// Messages held now for the world they go after, their size, how many
			// ever were, and the most publications one of them waited.
			//
			// @since v0.28
			//@{
			uint64_t Held = 0;
			uint64_t HeldBytes = 0;
			uint64_t EverHeld = 0;
			uint64_t LongestHeld = 0;
			//@}
		};

		// What this replica has seen.
		//
		// @return The statistics.
		const Statistics &Stats() const {
			return Stats_;
		}

		// Whether acknowledgements ask the sender for the pose lane. On by
		// default; off keeps every row on the generic path, which is what the
		// parity tests compare against.
		//
		// @since v0.26
		void SetAcceptPoses(bool accept) {
			AcceptPoses_ = accept;
			if (!accept) Poses_.Clear();
		}

	  private:
		ApplyStatus Apply(const SchemaChunk &chunk);
		core::Name SchemaComponent;
		std::vector<std::byte> SchemaBytes;
		std::vector<bool> SchemaReceived;
		size_t SchemaOutstanding = 0;
		ApplyStatus Apply(ecs::Store &store, const SnapshotChunk &chunk);
		ApplyStatus Apply(ecs::Store &store, replication::Delta &delta);
		uint64_t ResourceTick(core::Name component) const;
		void RememberResource(core::Name component, uint64_t tick);
		ApplyStatus Apply(ecs::Store &store, const replication::Structure &structure);
		ApplyStatus Check(const ecs::Store &store, const replication::GroupSignatures &signatures);

		// Which parts of one tick's delta have arrived.
		//
		// **One tick rather than a ring, and that is a decision.** A tick that
		// never completes is superseded rather than waited for: the values its
		// missing part carried are still unconfirmed on the server, so they are
		// offered again on the next tick, and finishing the older tick
		// afterwards would confirm nothing newer than finishing the newer one.
		// A ring would be a second thing to keep in step for an answer that is
		// never fresher.
		struct Parts {
			uint64_t ConsumedInput = 0;
			// The tick being counted, and whether one is being counted at all.
			uint64_t Tick = 0;
			uint64_t Revision = 0;
			bool Counting = false;

			// Which parts have arrived, indexed by `Delta::Part` and bounded by
			// `MAXIMUM_PARTS`. A set of positions rather than a count of
			// arrivals, because the unreliable channel delivers a part twice as
			// readily as once and a count would read the second copy as
			// progress.
			std::vector<bool> Held;

			// The part that carried `Delta::Final`, and whether one has.
			uint16_t Last = 0;
			bool Ended = false;

			// Whether every part from zero to `Last` is in `Held`. Kept so that
			// abandoning this tick can tell a lost part from a tick that was
			// complete and merely named a row this client does not hold.
			bool Whole = false;

			// `Delta::Settled` and `Delta::Structures` of the final part.
			uint64_t Settled = 0;
			uint32_t Structures = 0;
		};

		// Withholds an arriving entity's parent, and gives it back.
		//
		// **An entity is not in the world until the tick that made it is
		// whole.** A spawn crosses as a `Structure` naming the entity and a
		// delta carrying its components, and a delta is split by the bandwidth
		// budget - so the row that puts it in `Workspace` can arrive a tick
		// before the row that says where it is. Between the two, the walk in
		// `scene::SyncRendered` reaches it, and it draws at the identity: a part
		// at the origin for a tick, then a jump to its real place.
		//
		// So a created entity is unparented as soon as it is linked, its parent
		// is kept here, and it is put back when the tick completes - which is
		// this module's version of the rule every Roblox script already follows:
		// set the properties, then set `Parent`.
		//
		// **Unparenting through `Store::SetParent` rather than by writing the
		// component**, because the link is two rows: the child names its parent
		// and the parent names its first child. Writing one of them would leave
		// a parent claiming a child that does not claim it back, and the walk
		// descends from the parent - so the object would still draw and this
		// would fix nothing.
		//@{
		// @param whole Whether a tick just became whole. An arrival whose rows are
		//              all here waits for one. One from a publication this replica
		//              has everything of does not.
		void HoldArrivals(ecs::Store &store);
		void ReleaseArrivals(ecs::Store &store, bool whole);
		//@}

		// Keeps what a delta said about parents: a child it settled is no longer
		// waiting, an arrival goes where it was last sent, and one whose parent
		// could not be linked waits for it.
		void TakeParents(const WriteOutcome &outcome);

		// Notes that a whole tick leaves this replica with everything up to
		// `settled`, once `structures` structure messages have come. They travel on
		// another channel.
		void Promise(uint32_t structures, uint64_t settled);

		// Takes the promises the structure messages so far have met.
		void Settle();

		// Tells scripts in this world which instances are not there yet. See
		// `world::Replica::Arriving`.
		void ShareArriving(ecs::Store &store);

		// Puts `child` in the list of those waiting for a parent.
		void WaitForParent(ecs::Entity child, ecs::Entity parent);

		// Links every waiting child whose parent is in the tree by now.
		void LinkWaiting(ecs::Store &store);

		// Counts the rows `delta` brought for entities still arriving.
		void TakeRows(const replication::Delta &delta);

		// Counts the rows an applied overlay brought for entities still arriving.
		// @param overlay The unpacked snapshot bytes.
		void TakeRows(std::span<const std::byte> overlay);

		// One entity waiting for the rest of its rows.
		struct Arrival {
			ecs::Entity Entity;

			// Where it goes once its rows are here, or null while the delta
			// that says so has not arrived.
			ecs::Entity Parent = ecs::NULL_ENTITY;

			// The publication that brought its latest row, so a stream that
			// never completes cannot hide an object for ever. See
			// `HOLD_PUBLICATIONS`.
			uint64_t Since = 0;

			// How many rows the server said it has, and which have come. Zero
			// when it did not say. See `Structure::Owed`.
			uint8_t Owed = 0;
			std::vector<core::Name> Rows = {};

			// The publication that made it, or zero when unsaid. Once this replica
			// has everything of that one, what has not come does not exist.
			uint64_t Revision = 0;

			// Whether a whole tick may show it.
			bool Whole() const {
				return Rows.size() >= Owed;
			}
		};

		// How many publications may pass without a new row of an arriving entity
		// before it is shown anyway.
		//
		// **A bound rather than a promise.** If a row never comes, holding for
		// ever would turn a bandwidth problem into content that is simply
		// missing - which is the worse of the two failures, because nothing says
		// it happened.
		static constexpr uint64_t HOLD_PUBLICATIONS = 120;

		// The most entities that may be waiting for a parent at once.
		//
		// They wait by number and not by age, because the row is acknowledged
		// and will not come again. A sender emitting parents this replica will
		// never have - an interest filter that hides them, a build that
		// disagrees - would otherwise be a vector that only grows.
		//
		// Generous against what a real tick carries: a delta names a few
		// hundred rows and almost none of them defer.
		static constexpr size_t MAXIMUM_DEFERRED = 4096;

		// Tracks received parts, counting only fully applied parts toward acknowledgement.
		//
		// @param delta The part that has just arrived.
		// @param applied Whether every value in this part was applied.
		// @return `true` when every part the sender emitted for that tick is
		//         applied, so the tick may be acknowledged.
		bool Count(const replication::Delta &delta, bool applied);

		// The snapshot being reassembled. Sized from the total the first chunk
		// declares, and every later chunk is checked against it.
		std::vector<std::byte> Snapshot;
		ReceivedRanges Received;
		size_t Outstanding = 0;
		uint64_t SnapshotTick = 0;
		uint64_t SnapshotRevision = 0;
		uint64_t PrefacedRevision = 0;

		// Which of the join's two blobs is in the buffer above. Part of its
		// identity beside the tick, because both blobs carry the same one.
		SnapshotStage Stage = SnapshotStage::World;
		bool Assembling = false;

		std::vector<ecs::Entity> Forgotten_;

		// The answer to the last audit, waiting for `Dispute` to take it.
		replication::Disputed Disputing_;

		// Entities created and not yet shown, ascending by entity.
		std::vector<Arrival> Arriving_;
		// Whether that list or `Waiting_` changed since `ShareArriving`.
		bool ArrivingMoved_ = false;

		// The structure messages this replica has been sent, those in its copy of
		// the world included, and the publication of that copy.
		uint32_t Structures_ = 0;
		uint32_t SnapshotStructures_ = 0;
		uint64_t WorldRevision_ = 0;

		// What whole ticks promised, by the structure messages each still needs,
		// ascending. Past the limit the newest takes the place of the one before,
		// which only makes that one later.
		struct Promised {
			uint32_t Structures = 0;
			uint64_t Settled = 0;
		};
		static constexpr size_t MAXIMUM_PROMISES = 256;
		std::deque<Promised> Promises_;
		uint64_t Settled_ = 0;

		// A message held until `Settled_` is at least `After`, and the publication
		// count when it came.
		struct HeldMessage {
			uint64_t After = 0;
			uint64_t Since = 0;
			std::vector<std::byte> Bytes;
		};
		std::deque<HeldMessage> Held_;
		bool RoomToHold(size_t messages, size_t bytes) const;

		// How many publications have been seen since this replica was made.
		uint64_t Publications_ = 0;

		// Entities whose parent was named before it could be linked, each once.
		// The child, then the parent.
		std::vector<std::pair<ecs::Entity, ecs::Entity>> Waiting_;
		Parts Counting;
		core::Name ObservationWorld;
		core::Name ObservationAuthority;
		ClientId ObservationClient;
		ReplicationObservations *Observations = nullptr;
		uint64_t ObservationRound = 0;
		uint64_t Applied_ = 0;
		uint64_t AppliedRevision_ = 0;
		// Resources can arrive through reliable snapshots and unreliable deltas.
		// Their accepted ticks prevent either channel restoring an older value.
		std::vector<std::pair<core::Name, uint64_t>> ResourceTicks;
		uint64_t ConsumedInput_ = 0;
		bool Joined_ = false;
		bool Prefaced_ = false;
		bool AcceptPoses_ = true;
		PoseSlots Poses_;

		// Turns every pose-lane entry in `delta` into an ordinary row, in the
		// component's `Entities` and `Values`.
		//
		// @return `false` when an entry is malformed; `whole` is cleared when
		//         one could not be resolved.
		bool ExpandPoses(replication::Delta &delta, uint64_t revision, bool &whole);

		// Moves the world to the origin a message was written under, through
		// `world::ShiftWorldOrigin`, so its rows can be written as they are. An
		// older message moves it back, and the next one forward again.
		void FollowOrigin(ecs::Store &store, const MessageOrigin &arriving);

		// Fired the moment the preface lands. See `OnPreface`.
		std::function<void(ecs::Store &)> Preface_;

		Statistics Stats_;
	};
}

#pragma once

// @tier L12 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/replication/Audit.hpp>
#include <engine/replication/Poses.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/Submission.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::ecs {
	class Schema;
	struct AttributeRow;
}

namespace engine::replication {
	class ReplicationObservations;

	// How the server streams.
	//
	// @since v0.3
	struct AuthoritySettings {
		// How much of a join snapshot goes into one message.
		//
		// Under the datagram limit on purpose: a chunk that cannot fit is
		// refused by the link every tick, and a refusal is indistinguishable
		// from ordinary backpressure.
		size_t ChunkBytes = 1024;

		// How many of those go out per tick, which is what spreads a join across
		// ticks instead of stalling one.
		//
		// The least a join is offered each tick. A link that says how much it can
		// carry (`SetAllowance`) is offered more, up to `JoinBytesPerTick`.
		size_t ChunksPerTick = 8;

		// The most snapshot bytes one tick offers a link with room for them,
		// which bounds the tick's encoding; the link's own measure of its path
		// is what paces a join.
		size_t JoinBytesPerTick = 1024 * 1024;

		// How far behind a client may fall before it is re-snapshotted instead
		// of repaired.
		//
		// **Measured against how far behind the client is, not against the tick
		// number** - the version that compared tick numbers re-snapshotted a
		// client in perfect agreement with a quiet world every 120 ticks for
		// ever.
		uint64_t ResnapshotAfterTicks = 120;

		// The per-client message budget for one tick.
		size_t MessagesPerTick = 32;

		// The per-client byte budget for one tick.
		//
		// **Per client rather than per server, and the difference is not
		// pedantry**: the budget belongs to a link and there is one link per
		// connection, so a server-wide cap would have to be divided before it
		// could be enforced - and that division *is* a per-client cap.
		size_t BytesPerTick = 32 * 1024;

		// How long a value may wait before it outranks every score.
		//
		// What stops the priority ordering starving anything: the bound on how
		// late a value can be is `StarvationTicks + ceil(n/k)`, which is
		// asserted by a test rather than argued for.
		uint64_t StarvationTicks = 30;

		// How much wider than a tick's reach the refinement window is.
		//
		// **What `SetPriorityRefinement` is asked about, as a multiple of the
		// rows this tick could carry.** One would refine exactly the rows that
		// fit, and a row demoted out of them would be replaced by one nothing
		// had looked at properly. Two leaves a refined row behind every refined
		// row, which is the cheapest number that does.
		//
		// Zero refines nothing and is the way to turn the second hook off
		// without unregistering it. Raising it buys fidelity at a linear cost in
		// whatever the refinement does, which is the expensive thing by
		// construction - it is the reason the hook is separate.
		//
		// @since v0.16
		size_t PriorityRefinementFactor = 2;

		// How many unacknowledged rows one component re-offers to one client in
		// a tick.
		//
		// **A bound on the *rebuild*, not on what is sent.** The recovery walk
		// re-offers every value a client has not acknowledged, which is right
		// while a client is keeping up and is the whole world once it is not:
		// at two hundred clients the measured link took about forty rows a tick
		// while the recovery walk considered two thousand rows per component.
		// Each offered value is encoded once here; both packing passes reuse
		// those bytes and their exact lengths.
		//
		// Large enough that a healthy connection never reaches it, so this
		// changes nothing until a client is far behind - which is exactly when a
		// server can least afford the work. The walk resumes where it stopped,
		// so a bound costs coverage within a tick and none across ticks.
		//
		// Zero is no bound, and is the behaviour from before there was one.
		//
		// @since v0.16
		size_t RecoveryRowsPerTick = 512;

		// The anti-entropy audit over what a client already holds.
		//
		// @since v0.15
		AuditSettings Audit;

		// How many join snapshots one `Publish` may build.
		//
		// **A join builds a world, and a tick that built sixteen of them took
		// 1.8 seconds.** `Authority::CopyImage` makes a scratch `ecs::Store`, an
		// entity and a component row per entity in the client's interest set,
		// and a `Save` over the result - measured at about 113 ms for ten
		// thousand entities in the `release` preset when each row was set by
		// itself. Rows are copied into their final table whole since v0.28, and
		// the longest tick of 64 clients joining CrowdStress fell from 383 ms to
		// 47 ms with it. Before the bound, nothing limited how many of
		// those one tick did, so a listener that admitted sixteen clients
		// together spent that many in one tick, answered no handshakes while it
		// did, and the clients waiting behind it timed out. At thirty-two
		// clients against a ten-thousand-entity world, four of them ever joined.
		//
		// **Two, because the cost is a property of the world and not of this
		// number.** One join is already over a 30 Hz budget on a large world, so
		// the number cannot buy a tick that fits; what it buys is that the
		// overrun is one join long instead of however many arrived at once. Two
		// keeps the ordinary two-client case joining in a single tick. A client
		// turned away waits exactly one tick and is still joining on the next,
		// so a full server fills in `MaximumClients / JoinsPerTick` ticks.
		//
		// Zero is no bound, which is the behaviour from before there was one.
		//
		// @since v0.19
		size_t JoinsPerTick = 2;

		// How many steady-state clients a publish needs before it spreads them
		// across the job pool.
		//
		// **Below this the loop is the serial loop it always was, and the number
		// is measured rather than chosen.** Rule 5's second half: parallel is
		// not free, and the crossover is higher than it looks. A client's
		// publish is a walk of the world through the interest predicate, a
		// structural comparison against what it holds, and a delta built out of
		// runs `Survey` gathered - real work, but small enough at low client
		// counts that a batch dispatch and a cold lane cost more than they save.
		//
		// **Eight, and the number is two measurements rather than one.**
		// `engine.replication.bench.publish` runs the ladder at ten thousand
		// entities with four replicated components and five hundred of them
		// moving a tick, on a twenty-four-thread machine in the `bench` preset.
		// Nanoseconds per client per tick, serial against lanes:
		//
		//     1 client    421 833   546 196
		//     2 clients   498 376   279 655
		//     4 clients   383 135   238 385
		//     16 clients  367 494    92 175
		//     64 clients  392 635    53 743
		//     128 clients 384 908    84 350
		//     200 clients 485 804    79 305
		//
		// **The ladder cannot resolve the crossover below about four, and the
		// one-client row is what says so.** At one client both settings run the
		// same code - `LanesFor` answers one lane and the batch is never
		// dispatched - and the two rows are 30% apart anyway, from nothing but
		// which fixture was built onto a warmer heap. From sixteen up the gap is
		// four to seven times, which no fixture effect explains.
		//
		// A client count on its own is also the wrong unit, because what a
		// client's publish costs is a function of the world: a hundred-entity
		// world is a hundredth of that ladder's per-client work, about four
		// microseconds. `engine.parallel.bench.dispatch` measures a batch at
		// **20 us** for eight ranges, so on that world the crossover is around
		// six to eight clients. Eight is above the crossover on both readings,
		// and it costs a large world almost nothing: eight clients over ten
		// thousand entities is 3 ms of publish either way, on a tick with 33 ms
		// in it.
		//
		// A host whose interest or priority hooks are not safe to call from
		// several threads at once sets this to `SIZE_MAX`, which is the serial
		// loop for ever. See `Authority::SetInterest`.
		//
		// @since v0.19
		size_t ParallelClientThreshold = 8;

		// The component sent by the pose lane to receivers that decode it. Its
		// wire form must be `POSE_CODE_BYTES` long, as `Poses.hpp` describes;
		// an invalid name or any other component keeps every row generic.
		//
		// @since v0.26
		core::Name PoseComponent = core::Name("scene.Transform");

		// What says how to read a pose: that the body is inside a doorway, and has
		// the coordinates of the door it entered, or that it came out of one, or how
		// much of the ground there the client must have to move it. A pose
		// and such a row are only right together, so a message that carries one of
		// them carries the other too when the client may lack it.
		//
		// A body with no such row on its way costs nothing for it. A pose and all its
		// companions must fit in one message of `ChunkBytes`, or they are parted.
		//
		// @since v0.28
		std::vector<core::Name> PoseCompanions{
			core::Name("scene.WormholeRiding"),
			core::Name("scene.PortalTransit"),
			core::Name("scene.EditsAround")
		};

		// Values that are always on their way: a client that has one of them has
		// it, however old it is. A message sent after the world does not wait for
		// the newest of these. See `Authority::MessageStamp`.
		//
		// @since v0.28
		std::vector<core::Name> StreamedComponents{core::Name("scene.Transform"), core::Name("scene.Motion")};
	};

	// How the authority notices that a component's value moved.
	//
	// @since v0.7
	enum class ChangeDetection : uint8_t {
		Observed,

		Signature,
	};

	// What the server owes each client this tick.
	//
	// @since v0.3
	class Authority {
	  public:
		// One authoritative world participating in a shared publish dispatch.
		// References are borrowed only for the duration of `PublishMany`.
		struct PublishRequest {
			// Replicator, live world, and authoritative tick to publish.
			//@{
			Authority &Source;
			ecs::Store &World;
			uint64_t Tick = 0;
			//@}
		};

		// Creates a server-side replicator.
		//
		// @param settings How to stream.
		explicit Authority(const AuthoritySettings &settings = {});

		// Declares a component as replicated, by name.
		//
		// **Opt in, not opt out.** A world holds components no client has any
		// business receiving - a server-side AI's scratch state, a pending bus
		// request - and a default of "everything" makes leaking one the
		// consequence of forgetting rather than of deciding.
		//
		// Script-defined schemas also opt in through the `replicated` component
		// tag, including schemas declared after clients join. Publish discovers
		// them as observed rows and reliably sends bounded field definitions
		// before values. Interest still controls which rows and definitions cross.
		// Removing the tag retires automatic replication; an explicit declaration
		// here takes precedence over the tag.
		//
		// @param component The component's registered name.
		// @param detection How changes are detected.
		// @param resource Whether to replicate the component as a world resource.
		void Replicate(
			core::Name component, ChangeDetection detection = ChangeDetection::Observed, bool resource = false
		);

		// Whether a component is replicated.
		//
		// @param component The component's registered name.
		// @return `true` when it is sent.
		bool Replicated(core::Name component) const;

		// Stops sending a replicated component's *deltas* for entities carrying
		// a tag, without taking the component off the wire for everyone else.
		//
		// **The filter was per component and needed to be per row.** A character
		// is six parts and one of them moves: `scene::PoseCharacters` derives the
		// other five from the root, on whichever machine draws, precisely so they
		// cannot come apart at speed. Those five transforms crossed every tick
		// anyway and were overwritten the moment they landed - five ten-byte
		// quantised `CFrame`s per character per tick, against roughly ten bytes
		// for the root alone.
		//
		// **Named rather than typed, because the tag belongs to a module this one
		// must not see.** `scene` is L7 and this is L12, so the component that
		// marks a derived row is declared where the thing producing it lives and
		// reaches here as a string - which is rule 4, and the same way
		// `Replicate` already names what it sends.
		//
		// **Deltas only, and the baseline still carries one copy.** That is a
		// property worth having rather than a gap: a client that has just been
		// admitted holds the limb where the server last put it, so the first
		// frame is right before any derivation has run. What stops is the
		// per-tick repeat.
		//
		// Not a wire-format change. A delta already carries only the rows that
		// changed, so a receiver cannot tell an omitted row from an unchanged
		// one - which is why this could be decided without a second consumer to
		// check it against, as `D00115` expected to need.
		//
		// **A tagged entity is also out of the audit entirely.** The two ends
		// are meant to disagree about a derived row, and a hash has no
		// tolerance - see `Audit.hpp`. What that costs is that a character root
		// is never audited, and it moves every tick, so the audit would have
		// passed over it anyway.
		//
		// **Each call adds a tag, and any one of them suppresses the row.** A
		// `scene.Transform` is derived on the far side for a character limb and
		// for each of the deform drawables, and those are different tags.
		//
		// @param component The replicated component whose rows to filter.
		// @param tag       A component whose presence suppresses them. An
		//                  invalid name clears every tag of the component.
		// @since v0.15
		void SuppressWhenTagged(core::Name component, core::Name tag);

		// Decides what a client may see.
		//
		// **Handed the world, exactly as `SetOwnership` is, and for the same
		// reason.** This runs inside a walk of the store `Stream` was given, so a
		// predicate that had to look a world up would be re-entering the host's
		// world lock from inside a loop that already holds it. It also would not
		// know *which* world: a host with several streams each of them, and a
		// predicate reaching for "the world" would answer about whichever one it
		// happened to name.
		//
		// **No predicate means everything is visible**, which is the opposite of
		// `SetOwnership`'s default and is right for the opposite reason: that one
		// gates writes, where forgetting must fail closed, and this one gates
		// reads of a world a host chose to stream at all. A server that means to
		// hide its `ServerStorage` says so - see `scene::VisibleToClients`.
		//
		// **Called from several threads at once, and so is every other hook on
		// this class except `SetPreface`.** `Publish` spreads its steady-state
		// clients across the job pool once there are more than
		// `AuthoritySettings::ParallelClientThreshold` of them, so a predicate
		// is asked about different clients on different threads inside one
		// call. What that requires of a host is exactly what it already
		// required of it: read the world and this module's arguments, and write
		// nothing. `mono.server`'s predicate is two binary searches and a map
		// lookup over tables its tick filled before the publish began, and its
		// scorer's occlusion test is `physics::Raycast` over a `const
		// ecs::Store &`.
		//
		// A host that cannot promise that sets `ParallelClientThreshold` to
		// `SIZE_MAX`, which keeps the serial loop this class has always had.
		//
		// @param predicate Called as `predicate(ClientId, ecs::Entity, const
		//                  ecs::Store &)`. Must be safe to call concurrently and
		//                  must not write to the store.
		void SetInterest(std::function<bool(ClientId, ecs::Entity, const ecs::Store &)> predicate);

		// Decides which entities a client may see in one call.
		//
		// `candidates` are sorted by entity handle and `accepted` has the same
		// length. Write a non-zero byte at each candidate the client may see.
		// Setting this replaces the per-entity interest predicate.
		//
		// @param selector Called as `selector(ClientId, store, candidates, accepted)`.
		//        It must be safe to call concurrently and must not write to the
		//        store.
		void SetInterestBatch(
			std::function<
				void(ClientId, const ecs::Store &, std::span<const ecs::Entity>, std::span<uint8_t>)> selector
		);

		// Scores which entities a client is sent first when not all of them
		// fit.
		//
		// @param score Called as `score(ClientId, ecs::Entity)`, concurrently
		//        for different clients - see `SetInterest`. Empty scores
		//        everything the same, which leaves the rotation in sole charge
		//        and is a plain round robin.
		void SetPriority(std::function<float(ClientId, ecs::Entity)> score);

		// Adjusts the score of a row near enough to the front to be worth a
		// second, more expensive look.
		//
		// **The split exists because the two halves cost different amounts by
		// orders of magnitude.** `mono.server`'s score is a subtraction; its
		// occlusion test is a raycast against the broad phase, and asking it
		// about every entity for every client was measured at 51% of a
		// two-hundred-client tick. Every row it was asked about was one the tick
		// had no budget to send, so the answer was thrown away.
		//
		// **It is consulted for the rows that could reach the wire, and not for
		// the rest.** That window is derived from the same byte and message
		// budget `Prioritise` sorts against, widened by
		// `PriorityRefinementFactor` so a row demoted out of the sendable set
		// has candidates behind it that were looked at properly too.
		//
		// **This is an ordering within a tick and not a filter.** A row outside
		// the window keeps its unrefined score, which is why a refinement must
		// only ever *lower* one: an unrefined score is then an upper bound, and
		// a row that could not reach the front on its best case cannot reach it
		// on its real one. A refinement that raised a score would hide rows it
		// was never asked about, which is a different and much worse thing.
		//
		// **It is an approximation and the honest form of one.** A row just
		// outside the window that would have overtaken a heavily demoted row
		// inside it waits a tick. The starvation rotation is what bounds that:
		// a row that has waited its deadline outranks every score, refined or
		// not, so nothing here can starve anything.
		//
		// @param refine Called as `refine(ClientId, ecs::Entity, float)` with
		//        the score `SetPriority` gave, returning the score to sort by.
		//        Empty leaves every score as scored, which is what a host with
		//        one cheap hook wants and is the default.
		void SetPriorityRefinement(std::function<float(ClientId, ecs::Entity, float)> refine);

		// Decides which entities a joining client is sent *before* the world.
		//
		// **`SetPriority` orders a stream and this orders a join, and neither
		// can do the other's job.** A join is one `ecs::Store::Save` chunked
		// across ticks in the order the store wrote its archetypes, and a score
		// does not reach inside a byte cursor - so a client's very first view of
		// a world was whatever the storage happened to lay down first, whatever
		// the priority hook said. What this predicate picks out is captured and
		// finished as its own blob before the world's first chunk is built.
		//
		// **Applied as an overlay on the far side, and sent twice.** The blob is
		// a slice of a world rather than the whole of one, so a receiver may not
		// sweep what it fails to mention - and the world blob that follows still
		// carries these entities, because *that* one is the complete picture and
		// the sweep behind it is what retires a client's stale rows. The
		// duplication is the price, and it is the size of what a host puts in
		// front rather than the size of the world.
		//
		// **No `ClientId`, unlike every other hook here.** What goes first is a
		// property of the content - Roblox's `ReplicatedFirst` is a container,
		// not a per-player decision - and interest has already narrowed the set
		// this is asked about to what that client may see.
		//
		// @param predicate Called as `predicate(ecs::Entity, const ecs::Store
		//        &)`, once per visible entity per join. Empty means no preface,
		//        which is one blob and exactly the behaviour that preceded this.
		// @since v0.15
		void SetPreface(std::function<bool(ecs::Entity, const ecs::Store &)> predicate);

		// Puts the `count` visible entities nearest a joining client into its
		// preface as well, so a large world arrives around the player first
		// instead of in storage order. `nearness(client, entity, store)` is a
		// distance, smaller is nearer; an entity it gives infinity or NaN is
		// never chosen. Ties go to the lower entity id, so a join is the same
		// every time. Zero `count` or an empty function turns it off, and a
		// client that can see no more than `count` entities gets no preface.
		//
		// The world blob still follows with everything, exactly as with
		// `SetPreface`; the preface only decides what arrives first.
		void SetJoinNearness(
			std::function<float(ClientId, ecs::Entity, const ecs::Store &)> nearness, size_t count
		);

		// Holds a client's join until the host has made what the join must carry,
		// such as the client's own player. Asked once per tick for a client that
		// has been sent nothing yet, and a client answered `false` is asked again
		// on the next, so the host bounds the wait.
		//
		// @param ready Called as `ready(ClientId, const ecs::Store &)`. Empty
		//        starts every join at once.
		void SetJoinReady(std::function<bool(ClientId, const ecs::Store &)> ready);

		// Decides what to do with a client's identity claim.
		//
		// @param check Called as `check(ClientId, const Identify &)`.
		// @since v0.9
		void SetIdentityCheck(std::function<bool(ClientId, const Identify &)> check);

		// Decides what a client may *write*, which is the only thing standing
		// between a delta and the world.
		//
		// ## The policy, and it is a decision rather than a default
		//
		// **Authorisation is ownership, checked per entity per message.** A
		// client's delta names entities; every one this predicate refuses is
		// dropped from it and counted in `Statistics::Unowned`, and a delta
		// left with nothing is refused whole. There is no partial trust and no
		// benefit of the doubt: `AGENTS.md` in this directory says every field
		// of an inbound message is hostile, and an entity id is a field.
		//
		// **Plausibility is deliberately not checked here, and that is the
		// decision.** This module could compare a submitted position against
		// the last one and refuse a jump - and it would be wrong to, because it
		// does not know whether this game has teleports, launch pads, vehicles
		// or a grappling hook. A speed limit invented at this layer is a limit
		// every game has to work around and none can tune. So the engine
		// enforces *who*, the host enforces *what*, and a game that needs
		// movement validation writes it where the movement rules already live.
		// `Unowned` is the number that says somebody is trying.
		//
		// **No predicate means nothing may be written.** An authority that has
		// not been told who owns what refuses every inbound delta, because the
		// alternative - accepting them until somebody remembers to restrict it
		// - makes the insecure state the one you get by forgetting.
		//
		// **It is handed the world rather than reaching for one**, unlike
		// `SetInterest`, and the difference is not stylistic: this runs inside
		// `ApplySubmitted`, which a host calls with a world it has already
		// entered. A predicate that went and found the world itself would be
		// entering it a second time from inside itself.
		//
		// @param predicate Called as `predicate(ClientId, ecs::Entity, store)`.
		// @since v0.13
		void SetOwnership(std::function<bool(ClientId, ecs::Entity, const ecs::Store &)> predicate);

		// Narrows what an owner may write to these components. Owning a body
		// means saying where it is and how it moves, not how heavy it is. A value
		// for any other component is dropped and counted in
		// `Statistics::Unowned`. Never called means every replicated component.
		//
		// @since v0.27
		void SetSubmittable(std::vector<core::Name> components);

		// Applies what a client submitted, filtered by ownership, and clears it.
		//
		// **This is where the policy is enforced**, and it is here rather than
		// in `Receive` for a mechanical reason worth knowing: a component's
		// values are one packed stream in entity order, so refusing an entity
		// means reading its value off the stream and discarding it - and only
		// the type's descriptor knows how long that value is. `Submission.hpp`
		// carries the whole of that.
		//
		// A value is written when the component is one this authority
		// replicates *and* the ownership predicate accepts the entity. Both, and
		// owning an entity does not grant a name.
		//
		// @param client The client whose submissions to apply.
		// @param store  The world to write into.
		// @return `Ok` for a write that landed whole or in part; `Malformed` or
		//         `UnknownComponent` for a delta this build cannot read, which
		//         is a client on a different build or a client making things up.
		// @since v0.13
		ApplyStatus ApplySubmitted(ClientId client, ecs::Store &store);

		// Admits a client. It will be sent a full snapshot before any delta.
		//
		// @return Its handle.
		ClientId Admit();

		// Drops a client and forgets what it knew.
		//
		// @param client The client to drop.
		// @return `false` for a handle that never named one, or names one that
		//         has already gone.
		bool Remove(ClientId client);

		// The number of admitted clients.
		//
		// @return The count.
		size_t Count() const;

		// Whether a client is still admitted.
		//
		// @param client The handle to test.
		// @return `true` when it resolves.
		bool Holds(ClientId client) const;

		// Tells this authority what one client's link says the path will carry.
		//
		// **The link's allowance is the authority and `BytesPerTick` is a
		// ceiling on what this module is willing to *produce*.** Congestion
		// control measures the path; `BytesPerTick` is a number somebody typed.
		// Packing rows past the allowance does not send more - `Link::Reserve`
		// refuses them - it spends the encode and then hands the refusal to
		// `Unsent`, which rebuilds the same rows next tick. Under the allowance
		// the same shortfall reaches the *priority scheduler* instead, which is
		// the thing that exists to decide what a client sees when not all of it
		// fits.
		//
		// **Told rather than read, because this module holds no link.** That is
		// the same division `SetPriority` and `Rewind::Record` are built on: the
		// arithmetic is here and the lookup is the host's. `Listener::Advance`
		// is the caller.
		//
		// A caller that never calls this is unchanged: the default allowance is
		// unbounded and `BytesPerTick` alone decides, exactly as before v0.15.
		//
		// @param client The client whose link this describes.
		// @param bytes  `ConnectionStats::SendAllowanceBytes` for that link.
		// @param joinBytes `SessionPort::JoinAllowanceBytes`, which paces a join
		//               snapshot alone.
		// @since v0.15
		void SetAllowance(ClientId client, size_t bytes, size_t joinBytes);
		void SetAllowance(ClientId client, size_t bytes) {
			SetAllowance(client, bytes, bytes);
		}

		// Names this authority's copied observation identity and optional record
		// sink. The sink receives metadata only and cannot affect replication.
		void SetObservations(core::Name world, core::Name authority, ReplicationObservations *observations);

		// Builds this tick's messages for every client.
		//
		// @param store The authoritative world.
		// @param tick  The tick just completed.
		void Publish(ecs::Store &store, uint64_t tick);

		// Publishes independent worlds with one signing dispatch across all of
		// their component slots. The store-owning preparation and completion
		// passes remain ordered on the caller; only the gathered, read-only hash
		// work is combined.
		//
		// @return How many requests had an admitted client and were published.
		static size_t PublishMany(std::span<const PublishRequest> requests);

		// What to send one client, each entry a whole message.
		//
		// @param client The client to ask about.
		// @return The messages, in the order they should go.
		std::span<const std::vector<std::byte>> Outgoing(ClientId client) const;

		// Hands back a message from `Outgoing` that the transport would not
		// take.
		//
		// @param client The client the message was for.
		// @param index  Its position in `Outgoing`.
		void Unsent(ClientId client, size_t index);

		// Takes a message from a client.
		//
		// **Every field of it is hostile.** A malformed message is refused and
		// counted; it is never partly applied.
		//
		// @param client  Who sent it.
		// @param message The bytes.
		// @return `false` when it was refused.
		bool Receive(ClientId client, std::span<const std::byte> message);

		// The inputs a client has sent and the game has not yet consumed.
		//
		// @param client The client to ask about.
		// @return The inputs, oldest first.
		std::span<const Input> Inputs(ClientId client) const;

		// Drops the inputs a client sent, once the game has applied them.
		//
		// @param client The client to clear.
		void ClearInputs(ClientId client);

		// Reports no input past `through` as consumed at the next `ClearInputs`.
		// For input the game took but did not apply to what it replicates, such
		// as moves forwarded from a frozen portal body: the client keeps
		// predicting them until an authority actually applies them.
		//
		// @param client  The client whose next clear is held.
		// @param through The newest input tick that counts as consumed.
		void HoldConsumedInput(ClientId client, uint64_t through);

		// What one client's stream is doing.
		//
		// @since v0.3
		struct ClientStatus {
			// Whether the join snapshot is still going out.
			bool Streaming = false;

			// How many bytes of it are left to send, both blobs together.
			//
			// One number rather than two because a caller wants to know whether
			// this client is still joining; which of the two it is up to is
			// `SetPreface`'s business and nobody else's.
			size_t SnapshotRemaining = 0;

			// The last tick this client acknowledged applying in full.
			uint64_t Applied = 0;

			// Host-consumed input frontier, independent of published component budgets.
			uint64_t ConsumedInput = 0;

			// How many entities this client is believed to hold.
			//
			// The set every `Created`, `Destroyed` and `Forgotten` is a
			// difference against - which is why losing sight of an entity is a
			// forget rather than a destroy.
			size_t Known = 0;

			// Values the last publish owed this client and its link did not take.
			//
			// Zero for a client that is keeping up, and while a snapshot is still
			// going out. What a host shortens a client's range by.
			size_t Behind = 0;

			// How many messages of values one tick may be. Fewer than
			// `AuthoritySettings::MessagesPerTick` while whole ticks do not get
			// through.
			size_t MessageRoom = 0;

			// The newest publication this client holds everything of, and the
			// messages it may still be holding for a later one.
			uint64_t Settled = 0;
			size_t HeldMessages = 0;

			// Inputs that an `InputsAgain` brought before the `Input` itself.
			uint64_t InputsFilled = 0;
		};

		// One client's stream.
		//
		// @param client The client to ask about.
		// @return Its status, or an empty record for an unknown handle.
		ClientStatus StatusOf(ClientId client) const;

		// Whether a client has some entities, by what it has acknowledged: each one
		// made there, and the first value of each of the components confirmed.
		//
		// @param components Those that matter to the caller. One that does not
		//                   cross counts as there.
		bool Delivered(
			ClientId client, std::span<const ecs::Entity> entities, std::span<const core::Name> components
		) const;

		// What `User::After` says in a message this client may read only after the
		// world as the last `Publish` had it.
		//
		// A message and the world travel on different channels, so the first can
		// come before the instances it names. The receiver holds it until it has
		// that publication. A client that already holds everything needs no wait,
		// and gets zero.
		//
		// @param bytes The size of the payload.
		// @return Nothing when the client has not answered for as many messages as
		//         it will hold. The caller keeps the message and tries again.
		std::optional<uint64_t> MessageStamp(ClientId client, size_t bytes) const;

		// Counts a message the link took, sent under what `MessageStamp` said.
		void NoteMessage(ClientId client, uint64_t stamp, size_t bytes);

		// Whether any admitted client needs an initial or continuing snapshot stream.
		bool HasPendingSnapshots() const;
		// Applies the same configured interest selector used by component publication.
		// For entity-scoped copied application state; neither selector nor store is modified.
		bool Interested(ClientId client, ecs::Entity entity, const ecs::Store &store) const;

		// What the last `Publish` did.
		//
		// @since v0.3
		struct Statistics {
			// Source component rows hashed by the last survey.
			size_t SignedRows = 0;

			// Bytes hashed, using encoded sizes for nontrivial component values.
			size_t SignedBytes = 0;

			// Signature slots reused without hashing their source rows.
			size_t ReusedSignatures = 0;

			// World candidate scans, shared across every authority in the publication round.
			size_t BearingScans = 0;

			// Rows those scans read. Zero while the rows of the last one still stand.
			size_t BearingRows = 0;

			// Messages built by the last `Publish`.
			size_t Messages = 0;

			// Their total size.
			size_t Bytes = 0;

			// How much of `Bytes` was a joining client's world, and how much was
			// creates, destroys and forgets. The rest is steady rows and audits.
			//@{
			size_t SnapshotBytes = 0;
			size_t StructureBytes = 0;
			//@}

			// Entities that came into a client's view after its join, and those it
			// was told to forget, summed over clients. A forget is an entity that
			// is still alive here, so it is never counted as a destroy.
			//@{
			size_t Entered = 0;
			size_t Forgotten = 0;
			//@}

			// How many entities passed interest, summed over the clients this
			// publish actually asked about.
			//
			// **Not every live client**, and the difference is a walk of the
			// world per client per tick. A client part way through a join is
			// being sent a blob taken when it started, so asking the interest
			// predicate about it again produces an answer nothing reads.
			size_t Visible = 0;

			// Clients re-snapshotted rather than repaired.
			size_t Resnapshots = 0;

			// Messages the transport would not take.
			//
			// **Distinct from `Deferred`, and conflating the two is a mistake
			// people make twice.** This one means the *link* refused: the send
			// window was full or the datagram budget was spent. `Deferred` means
			// this module chose not to send yet. One is the network saying no
			// and the other is the priority ordering saying later.
			size_t Refused = 0;

			// Values this module held back because the budget was already spent.
			size_t Deferred = 0;

			// Rows built for a client because they changed, are new to it or are
			// still unacknowledged, summed over clients. A settled world offers
			// none, whatever its size.
			//
			// @since v0.27
			size_t Offered = 0;

			// Rows given a place in a priority order, summed over clients. Zero
			// on a tick that fits, and otherwise every offered row of the clients
			// it did not fit for.
			//
			// @since v0.27
			size_t Ranked = 0;

			// Questions put to `SetPriorityRefinement`'s hook, summed over
			// clients.
			//
			// @since v0.27
			size_t Refined = 0;

			// Entities a client tried to write and did not own.
			//
			// **The anti-cheat signal, and the only one this module offers.**
			// A steady zero is a game where nobody is trying; anything else is
			// a client submitting state for something it was not handed -
			// which is either a bug in that client or a person editing one.
			// See `SetOwnership` for why the plausibility half deliberately
			// lives in the host instead.
			//
			// Cumulative across `Receive` calls rather than per-`Publish`, so
			// it is a total rather than a rate. Every other figure here is
			// what the last `Publish` did.
			//
			// @since v0.13
			size_t Unowned = 0;

			// How many ticks the longest-waiting deferred value has waited.
			//
			// The number to read when something is not replicating: a rising
			// `Stalest` is a budget too small for the world, where a flat one
			// with a high `Refused` is a link problem.
			uint64_t Stalest = 0;

			// Audits built by the last `Publish`, across every client.
			//
			// @since v0.15
			size_t Audits = 0;

			// Their total size, which is part of `Bytes`. A client at rest is sent little else.
			//
			// @since v0.28
			size_t AuditBytes = 0;

			// Groups a client has said it disagrees with, since this authority
			// was made.
			//
			// **The number that says the delta path let something through.**
			// A steady zero is the state this engine believes it is in; a
			// figure that climbs and then stops is divergence found and
			// repaired, and one that climbs for ever on a quiet link is a
			// client holding something the server has no record of sending it
			// - which the repair below cannot reach, and which nothing else
			// would have reported at all.
			//
			// Cumulative rather than per-`Publish`, like `Unowned`.
			//
			// @since v0.15
			size_t Disputed = 0;

			// Answers to an audit this authority refused.
			//
			// Every one is a client naming an audit it was not asked for,
			// answering one twice, or naming a group outside the slice. See
			// `Receive` for why the limit is enforced here rather than
			// configured.
			//
			// @since v0.15
			size_t DisputesRefused = 0;

			// Entities re-offered because an audit disagreed, since this
			// authority was made.
			//
			// @since v0.15
			size_t Repaired = 0;

			// Rows no delta message could ever carry, since this authority was
			// made.
			//
			// **The number that says a value is crossing by the other path.** A
			// delta row has to fit one message whole, and a `script.Program`
			// holding four kilobytes of Luau does not - so the entity is staged
			// as an overlay blob instead, through the chunking a preface already
			// uses, because a second bulk path would be a second way to do one
			// job. A figure that climbs on a running world is a game creating
			// large values mid-session rather than authoring them; one that
			// climbs every tick is a row being chased rather than staged, which
			// is the bug `Client::Oversize` exists to have fixed.
			//
			// @since v0.15
			size_t Oversized = 0;
		};

		// What the last `Publish` did.
		//
		// @return The statistics.
		const Statistics &Stats() const {
			return Stats_;
		}

	  private:
		static constexpr size_t NOWHERE = static_cast<size_t>(-1);
		static constexpr uint32_t NO_POSE = UINT32_MAX;
		static constexpr uint32_t NO_SEAT = UINT32_MAX;
		// How long an answer is taken to need before there was one, and how many
		// publications past the usual say that ticks are not getting through.
		static constexpr uint64_t FIRST_ANSWER_ROUNDS = 30;
		static constexpr uint64_t SILENT_ROUNDS = 8;

		// One row that changed this tick. Built once in the survey and read by
		// every client, so what moved is located in the store and in `Bearing`
		// once however many clients are told about it.
		struct ChangedRow {
			uint64_t Entity = 0;

			// The component's value in the store's own column, good for the
			// publish that gathered it. Null for an attribute row.
			const std::byte *Value = nullptr;

			// The entity's position in `Bearing`, which is also its position in
			// `Lane::Accepted`.
			uint32_t BearingSlot = NO_SEAT;
		};

		// One entity's value for one component, from the sender's side.
		//
		struct Outstanding {
			// Initial state keeps priority until an admitted value is acknowledged.
			bool Initial = false;

			// Recovery sends a tombstone only after an actual removal was observed.
			bool Removal = false;

			// The low half of a publication, never zero, which means none.
			static uint32_t Low(uint64_t revision) {
				return std::max(static_cast<uint32_t>(revision), 1u);
			}

			// The publication `low` came from, no newer than `now`.
			static uint64_t Full(uint32_t low, uint64_t now) {
				return now - static_cast<uint32_t>(static_cast<uint32_t>(now) - low);
			}

			// The last publication that looked at this row, by its low half.
			uint32_t ConsideredAt = 0;

			// The publication the value last changed in, and the first one with a
			// change the receiver may lack, by their low halves. Both are zero for a
			// row that is only sent again.
			//@{
			uint32_t Changed = 0;
			uint32_t Since = 0;
			//@}

			// The newest publication that carried the row, or zero while none has,
			// and the 64 before that one: bit `k` is `SentRevision - 1 - k`.
			//
			// **Every one of them, because an acknowledgement is always late.** A
			// row is sent again each tick until it is confirmed, so by the time a
			// publication is acknowledged several newer ones have carried the same
			// value. Knowing only the newest would leave a quiet row unconfirmed
			// for as long as it kept being sent.
			//@{
			uint64_t SentRevision = 0;
			uint64_t SentBefore = 0;
			//@}

			uint64_t WaitingSince = 0;

			// For an attribute row, the table revision its last offer brought the
			// receiver up to. Acknowledging the publication that carried it moves
			// `Client::AttributeAcked` there.
			uint64_t Through = 0;

			// Whether `revision` carried this row, whatever its value was then.
			bool CarriedBy(uint64_t revision) const {
				if (revision == 0 || revision >= SentRevision)
					return revision != 0 && revision == SentRevision;
				const uint64_t back = SentRevision - revision - 1;
				return back < 64 && ((SentBefore >> back) & 1) != 0;
			}

			// Notes that `revision`, newer than any before it, carries this value.
			void Carry(uint64_t revision);

			// Takes back the newest `Carry`, for a message the transport refused.
			void Uncarry();

			// Whether an acknowledgement of `revision` covers the value as it stands.
			bool Confirmed(uint64_t revision, uint64_t now) const {
				return CarriedBy(revision) && (Changed == 0 || revision >= Full(Changed, now));
			}

			// Notes that publication `now` has a new value. The sends stay: the
			// receiver that acknowledges one of them held the row as it was then.
			void Change(uint64_t now) {
				Changed = Low(now);
				if (Since == 0) Since = Changed;
			}

			// Starts again for a receiver that has nothing of this row.
			void Restart(uint64_t now) {
				SentRevision = 0;
				SentBefore = 0;
				Changed = Since = Low(now);
			}
		};

		// What one client still owes an acknowledgement for, in one component.
		//
		// **A sorted vector rather than a hash map, and the ordering is the
		// whole reason.** The recovery walk has to visit these in a fixed order
		// or two runs of one server produce different bytes, and an
		// `unordered_map` gave no order at all - so every tick copied every
		// unconfirmed key of every component of every client into a scratch
		// vector and sorted it. On a saturated server the unconfirmed set *is*
		// the world, which made that copy and sort the largest single thing
		// `BuildComponents` did.
		//
		// Held in order instead, the walk is a pass over contiguous memory and
		// the sort does not exist. What it costs is insertion, which moves the
		// tail - and insertion is the rare operation here: an entity enters a
		// client's set once and is looked up every tick until it leaves.
		//
		// **Bulk insertion is a separate call for that reason.** Adding a tick's
		// changed rows one entity at a time moves the tail once each, so
		// `EmplaceSorted` places them all in one merge and hands back where each
		// one landed, which is what lets the rest of the publish reach a row
		// without searching for it.
		class OutstandingSet {
		  public:
			// One entity's outstanding state, as the flat sorted array holds it.
			struct Row {
				// The entity this row is about, and the sort key.
				uint64_t Entity = 0;

				// What is outstanding for it.
				Outstanding Value;
			};

			// Finds or inserts, exactly as a map's `operator[]` does.
			Outstanding &operator[](uint64_t entity);

			// Inserts only when absent, leaving an existing row untouched.
			//
			// A repair must not restart the clock on something genuinely in
			// flight, which is what an assigning insert would do.
			void Emplace(uint64_t entity);

			// Adds every entity of an ascending list that is not already here,
			// in one merge. An existing row is left as it is, as `Emplace` does.
			//
			// @param entities Ascending, without repeats.
			// @param seats    Filled with each entity's position, good until the
			//                 next insertion or erasure.
			void EmplaceSorted(std::span<const uint64_t> entities, std::vector<uint32_t> &seats);

			// The row at a position one of the calls here handed out.
			Row &At(uint32_t seat) {
				return Rows[seat];
			}

			// The row for `entity`, tried at `seat` first and searched for only
			// when an erasure has moved it since.
			Outstanding &Reseat(uint32_t seat, uint64_t entity) {
				return seat < Rows.size() && Rows[seat].Entity == entity ? Rows[seat].Value : (*this)[entity];
			}

			// Erases every entity in an **ascending** span, in one pass.
			//
			// The recovery walk drops rows as it goes and its input is already
			// in order, so erasing them one at a time would move the same tail
			// once per drop.
			void EraseSorted(std::span<const uint64_t> entities);

			bool Contains(uint64_t entity) const;

			// The same for a caller that asks in ascending order, resuming from
			// `cursor`, which starts at zero.
			bool ContainsFrom(uint64_t entity, size_t &cursor) const;

			// Whether no value of `entity` has been acknowledged since it came into
			// the client's view.
			bool AwaitsFirst(uint64_t entity) const;

			void Clear() {
				Rows.clear();
			}

			size_t Size() const {
				return Rows.size();
			}

			// Ascending by entity, which is what the recovery walk relies on.
			std::vector<Row>::const_iterator begin() const {
				return Rows.begin();
			}

			std::vector<Row>::const_iterator end() const {
				return Rows.end();
			}

			// Fills `into` with the positions of up to `limit` rows not considered
			// on `tick`, resuming where the last call stopped and wrapping once.
			//
			// **A bound with a rotation, because the alternative is a bound
			// with a starvation.** A client far enough behind has every entity
			// it knows about unconfirmed, so an unbounded walk rebuilds and
			// re-serialises the whole world to send the forty rows its link will
			// take. Cutting the walk at the front would rebuild the same rows
			// every tick and never reach the rest; resuming past them visits
			// everything within `ceil(held / limit)` ticks, whatever the scores
			// say.
			//
			// **A limit of zero means no limit**, which is what a host that has
			// not thought about this gets and is the behaviour from before there
			// was a cursor.
			//
			// @param tick       The tick being built.
			// @param limit      How many to take, or zero for all of them.
			// @param into       Cleared and filled. Not sorted: the wrap is what
			//                   makes it a rotation.
			// @param considered How many rows are known to be considered on `tick`
			//                   already. The walk ends once it has found the rest,
			//                   which in a world that changes every row is at once.
			// @return Whether the limit may have left rows out.
			bool
			SelectRecovering(uint64_t tick, size_t limit, std::vector<uint32_t> &into, size_t considered = 0);

			// Drops every row a predicate answers true for, in one pass. The
			// predicate may change the value of a row it keeps.
			template <class Match> void EraseIf(Match &&match) {
				size_t kept = 0;
				for (size_t index = 0; index < Rows.size(); index++) {
					if (match(Rows[index])) continue;
					if (kept != index) Rows[kept] = Rows[index];
					kept++;
				}
				Rows.resize(kept);
			}

		  private:
			std::vector<Row> Rows;

			// Where `SelectRecovering` resumes, as an entity handle rather than
			// a position - `Client::AuditCursor`'s rule, and for its reason:
			// entities come and go between ticks, so a position would skip
			// whatever was inserted in front of it.
			uint64_t Cursor = 0;
		};

		// One entity leaving or entering a client's known set.
		struct Edit {
			uint64_t Entity = 0;

			bool Restore = false;
		};

		struct ValueEdit {
			size_t Slot = 0;
			uint64_t Entity = 0;
			uint64_t WaitingSince = 0;
		};

		// What one outgoing message moved, so a refusal can move it back.
		//
		struct Carried {
			size_t SnapshotOffset = NOWHERE;
			size_t SchemaIndex = NOWHERE;
			size_t SchemaOffset = 0;

			// Which blob that offset is into. A refusal that rewound the wrong
			// cursor is the `applied=184 refused=17865` failure with an extra
			// way to reach it.
			SnapshotStage Stage = SnapshotStage::World;

			uint32_t First = 0;
			uint32_t Count = 0;

			bool Values = false;
			uint32_t ValueFirst = 0;
			uint32_t ValueCount = 0;

			// Whether this message was the tick's audit. A refused one leaves
			// the client with nothing to answer, so the record of what it owes
			// an answer for has to go with it - otherwise a later `Disputed`
			// naming that tick would be accepted for an audit that never went.
			bool Audit = false;

			// Whether this was a `Structure` message, which the receiver counts.
			bool Structure = false;
		};

		// One blob of a join, and how far through it this client is.
		struct Staged {
			std::vector<std::byte> Bytes;
			size_t Sent = 0;
			uint64_t Tick = 0;
			uint64_t Revision = 0;
			MessageOrigin Origin{};
			bool Overlay = false;
		};

		static constexpr size_t STAGES = static_cast<size_t>(SnapshotStage::World) + 1;

		// The one audit a client may answer, and what answering it buys.
		//
		// **This record *is* the rate limit, and it is held here rather than
		// asked of the client.** A client claiming everything mismatches is
		// asking the server to resend the world, so the only thing an answer
		// can do is name groups out of a slice the server chose, once, for a
		// tick the server issued. Everything a peer could inflate - how often,
		// how many, and which - is a number on this side of the wire.
		struct AuditRecord {
			// The tick of the audit awaiting an answer, or zero for none.
			uint64_t Tick = 0;

			// Whether it has been answered. A second answer is refused rather
			// than merged: two answers to one question is a client repeating
			// itself or a client pushing.
			bool Answered = false;

			// The groups that went out, and the entities each of them named.
			// The repair is scoped to exactly these, so a client cannot widen
			// it by naming a group with more in it than the server hashed.
			std::vector<AuditGroup> Groups;
		};

		struct Client {
			uint32_t Generation = 0;
			bool Live = false;

			// Indexed by `SnapshotStage`, and streamed in that order. Two
			// cursors rather than one because a snapshot's chunking has no other
			// place ordering could live - see `SetPreface`.
			std::array<Staged, STAGES> Snapshots;

			// Component definition queued for reliable transfer to this client.
			struct PendingSchema {
				// Registered component described by this schema entry.
				core::Name Component;
				// Encoded definition and this client's stream cursor.
				Staged Definition;
			};
			std::vector<PendingSchema> Schemas;
			std::unordered_set<core::Name> KnownSchemas;
			std::unordered_set<core::Name> ActiveSchemas;
			size_t SchemaIndex = 0;
			uint64_t SchemaRevision = 0;

			std::unordered_set<uint64_t> Known;
			// Advances whenever `Known` changes. With the visible list of the
			// last structure pass, an unchanged pair means no create, destroy
			// or forget is owed, so the per-entity diff is skipped.
			uint64_t KnownRevision = 0;
			uint64_t StructureKnownRevision = UINT64_MAX;
			std::vector<ecs::Entity> StructureVisible;

			uint64_t Applied = 0;
			uint64_t AppliedRevision = 0;
			uint64_t IssuedRevision = 0;

			// New state waits until the receiver confirms the complete snapshot.
			uint64_t AwaitingSnapshotRevision = 0;
			uint64_t SnapshotRetryRound = 0;

			// How many `Structure` messages the link took, and the publication of
			// the last one.
			uint32_t Structures = 0;
			uint64_t StructureRevision = 0;

			// The last publication that told this client everything made and gone by
			// then. The next one that does stands in for those between, which were
			// refused by the link or made while a copy of the world was on its way,
			// so what it creates counts as new from then on. A client may not be told
			// that it holds one of those publications: see `SettledBy`.
			uint64_t Said = 0;
			uint64_t UnsaidFrom = 0;
			uint64_t UnsaidTo = 0;

			// Where the last publish put `Delta::Final`, in `Outgoing`.
			size_t FinalAt = NOWHERE;

			// The newest publication the client says it holds everything of, and
			// whether the last publish left it owed anything a message waits for.
			uint64_t SettledHeld = 0;
			bool Owes = true;

			// The messages sent under each publication it has not got to yet,
			// oldest first, and what they come to. See `MessageStamp`.
			struct Stamped {
				uint64_t Revision = 0;
				size_t Messages = 0;
				size_t Bytes = 0;
			};
			std::deque<Stamped> Stamps;
			size_t StampedMessages = 0;
			size_t StampedBytes = 0;

			uint64_t Streamed = 0;

			uint64_t StreamedBefore = 0;

			// The tick of the first values sent since this client had confirmed
			// every one before them. How far behind it is counts from here, so a
			// change after a long quiet spell has its round trip to be confirmed.
			uint64_t BehindSince = 0;

			// How many messages of values one tick may be for this client. Only a
			// tick that arrives whole is acknowledged, and on a lossy link the
			// chance of that falls with every message in it. See `FitTick`.
			size_t MessageRoom = SIZE_MAX;
			// The publication it last changed at.
			uint64_t RoomRound = 0;
			// Messages of values in the last tick that had any.
			size_t LastMessages = 0;
			// Publications an answer takes, smoothed, and the publication the
			// current wait for one started at.
			uint64_t AnswerRounds = FIRST_ANSWER_ROUNDS;
			uint64_t WaitingRound = 0;

			std::vector<Input> Pending;
			// `Input::Sequence` of the newest one taken, and how many of them a
			// repeat brought before the original did.
			uint64_t InputSequence = 0;
			uint64_t InputsFilled = 0;
			uint64_t ConsumedInput = 0;
			uint64_t AcknowledgedInput = 0;
			// Set by `HoldConsumedInput` for one `ClearInputs`.
			std::optional<uint64_t> ConsumedHold;

			// Accepted inbound state, cleared by the host once applied. Same
			// shape as `Pending` and for the same reason: this module carries
			// it and does not read it.
			std::vector<Delta> Submitted;

			// The newest tick this client has submitted for, which is what
			// makes an out-of-order submission a refusal rather than a
			// rewind.
			uint64_t SubmittedTick = 0;

			std::vector<std::vector<std::byte>> Outgoing;

			std::vector<OutstandingSet> Unconfirmed;

			std::vector<Carried> Carried_;

			std::vector<Edit> Edits;
			std::vector<ValueEdit> ValueEdits;
			bool TransportRefusedValues = false;
			// See `ClientStatus::Behind`.
			size_t Behind = 0;

			// The audit this client owes an answer to, and the tick the last
			// one went out on.
			AuditRecord Audit;
			uint64_t AuditedAt = 0;

			// Where the next audit picks up, as an entity handle rather than a
			// position.
			//
			// **A handle, because the set it walks is not a list.** Entities
			// come and go between audits, so a position would skip whatever
			// happened to be inserted in front of it and re-audit whatever was
			// removed behind it - the same reason `Delta::Part` is a position
			// and not an arrival order, one layer up.
			uint64_t AuditCursor = 0;

			// Entities an accepted answer asked to have re-offered, consumed by
			// the next `BuildComponents`. The repair is the recovery walk that
			// already exists - a second path that resent a value would be the
			// second way to do one job.
			std::vector<uint64_t> Repairing;

			// What the link last said the path will carry in a tick, or
			// `SIZE_MAX` for a caller that has never said. See `SetAllowance`.
			size_t AllowanceBytes = SIZE_MAX;
			size_t JoinAllowanceBytes = SIZE_MAX;

			// The pose lane for this client: whether it decodes poses, its slots
			// and the codes carried by publications it has not acknowledged.
			// See `Poses.hpp`.
			//
			// A slot is bound once a publication carrying its `Bind` entry is
			// acknowledged, and its baseline is the code carried by the newest
			// acknowledged publication that sent it.
			struct PoseSlot {
				uint64_t Entity = 0;
				bool Bound = false;
				bool HasBase = false;
				uint64_t BaseRevision = 0;
				PoseCode Base{};
			};
			// One pose code sent in a publication not yet acknowledged.
			struct PoseSent {
				uint64_t Revision = 0;
				uint64_t Entity = 0;
				uint32_t Slot = 0;
				bool Bind = false;
				PoseCode Code{};
			};
			bool PosesAccepted = false;
			std::vector<PoseSlot> PoseSlots;
			// The pose slot of each entity, by entity index, or `NO_POSE`. Pages of a list
			// for each block of indices, made for the first entity in them: a shard's handles
			// start at the hundred millionth, and a handle from another machine can have any.
			std::vector<std::vector<std::vector<uint32_t>>> PoseSlotOf;
			std::vector<uint32_t> FreePoseSlots;
			std::deque<PoseSent> PosesSent;

			// Entities owed an overlay because one of their rows is larger than
			// any delta message.
			//
			// Filled by `BuildComponents` and drained by `StageOversize`, which
			// captures exactly these into the same staged blob a preface uses.
			// See `Statistics::Oversized`.
			std::vector<uint64_t> Oversize;
			// Reliable resource overlays already queued, by encoded value. The
			// resource path is checked every tick, so unchanged bytes need no retry.
			std::vector<std::optional<uint64_t>> OversizeResourceHashes;

			// **Attributes cross per instance, as changes against this.** For
			// each instance the newest table revision this client is known to
			// hold every attribute through: set for every row a snapshot carried
			// to the revision it was taken at, and moved forward when the
			// publication carrying an entry is acknowledged. An instance with no
			// entry is sent its whole row next, which is also what an instance
			// gets after leaving and re-entering interest.
			std::unordered_map<uint64_t, uint64_t> AttributeAcked;

			// The `Authority::AttributeEpoch` the map above was built against.
			// A mismatch means the server's table was replaced and every revision
			// in the map means nothing.
			uint64_t AttributeEpoch = 0;
		};

		// One entity's value for one component, built and waiting for a place
		// in a message.
		//
		struct Candidate {
			uint32_t Entry = 0;

			// Where this row's encoded value sits inside its entry's `Values`,
			// and how long it is.
			//
			// **A span rather than a row number times a stride, because a row is
			// not a fixed width.** A component may serialise to a different
			// number of bytes per entity - `scene.Visual` writes two names and
			// `ecs.InstanceName` writes one, so two parts whose meshes have
			// differently-spelt names are two different lengths in the same
			// entry. `Pack` reorders rows by priority and slices them out again,
			// and slicing at `Row * stride` reads the wrong bytes for every row
			// after the first one whose length differs.
			uint32_t Offset = 0;
			uint32_t Bytes = 0;

			// The entity's position in this tick's `Bearing`, or `NO_SEAT` for a
			// resource, which is where scores and refinements are remembered.
			uint32_t BearingSlot = NO_SEAT;

			ecs::Entity Entity;

			uint64_t WaitingSince = 0;

			// Where the row sat in its slot's `OutstandingSet` when it was
			// offered. See `OutstandingSet::Reseat`.
			uint32_t Seat = NO_SEAT;

			// Index into `Lane::Poses` for a pose-lane row, whose bytes are a
			// whole entry and carry no entity handle.
			uint32_t Pose = NO_POSE;

			// The first publication with a change the client may lack, or zero for
			// one a message does not wait for. See `StreamedComponents`.
			uint64_t Since = 0;

			bool Initial = false;
			bool Removed = false;

			// Whether a message is held for this row, and it is not on its way.
			bool Awaited = false;

			// Whether the last packing pass found it room.
			bool Placed = false;

			// Whether this is a pose with companions, or one of those. See
			// `AuthoritySettings::PoseCompanions`.
			bool Paired = false;

			// Whether it goes in the message of the row before it in `Order`.
			bool Follows = false;

			// What the row costs a message before its entry's overhead: its value
			// and, for anything but a pose, the entity handle beside it.
			size_t WireBytes() const {
				return (Pose == NO_POSE ? sizeof(uint64_t) : 0) + Bytes;
			}
		};

		// One candidate's place in the send order, as integers.
		//
		// **The whole ordering rule is packed here once so a comparison never
		// goes back to the candidate.** `Key` holds, from the top: whether the
		// row has waited its deadline; then for a row that has, how long it has
		// waited and whether it is a first value; and for one that has not,
		// whether it is a first value, its score and how long it has waited.
		// Larger goes first. Equal keys go by entity and then by entry, and by
		// entry first for a first value, whose columns share packet headers.
		struct Rank {
			uint64_t Key = 0;
			uint64_t Entity = 0;
			uint32_t Entry = 0;
			uint32_t Candidate = 0;
		};

		// How much of a delta a packing pass got onto the wire.
		struct Placement {
			size_t Values = 0;
		};

		// One contiguous slice of a store column, borrowed rather than copied.
		//
		// **Gathered on the thread that owns the store and read off it.** The
		// `Each*Runs` family walks the archetype tables and may only be called by
		// the owning thread; reading the block it handed back is a plain memory
		// read that any thread may do. Splitting the two is what lets signing fan
		// out across workers and what lets the per-client loop read this tick's
		// changed rows without walking the store once per client.
		//
		// The pointers are into the store's own columns and stay good until a
		// structural change. `Publish` reads and never writes - a join snapshot
		// is built into a scratch store, not this one - so they are good for the
		// whole of the publish that gathered them.
		struct ColumnRun {
			// The entities in this run, and the component bytes beside them.
			//@{
			const ecs::Entity *Entities = nullptr;
			const std::byte *Values = nullptr;
			//@}

			// How many rows both pointers cover.
			size_t Rows = 0;
		};

		// Where one changed row's value sits in its block of `EncodedBlocks`.
		struct EncodedRow {
			uint32_t Offset = 0;
			uint32_t Bytes = 0;
			// Whether a message of its own can hold it. One that cannot is not kept.
			bool Fits = true;
		};

		// Everything about one declared slot that does not depend on which
		// client is being published to, worked out once per tick by `Survey`.
		//
		// **The point is that none of it depends on the client.** `Publish`'s
		// per-client loop used to ask `ecs::Components` for the id and the
		// descriptor of every declared slot and then walk the store for that
		// slot's changed rows - all three answers identical for every client, and
		// all three re-derived per client. Two hundred clients times two dozen
		// slots is nine thousand acquisitions of the component registry's
		// process-wide mutex and nine thousand archetype walks a tick, where two
		// dozen of each would do.
		struct Crossing {
			uint64_t ObservedStoreIdentity = 0;
			uint64_t ObservedVersion = 0;
			bool ObservedFull = false;
			uint64_t CarrierStoreIdentity = 0;
			ecs::RowStamp CarrierRows{};
			std::vector<uint64_t> Carriers;
			std::vector<uint64_t> Removed;
			uint64_t ResourceStoreIdentity = 0;
			bool ResourcePresent = false;
			bool ResourceChanged = false;
			std::vector<std::byte> ResourceBytes;

			// The registered id, or invalid where this process registered no
			// such component.
			ecs::ComponentId Id;

			// The descriptor behind `Id`, or null with it.
			//
			// A pointer rather than a copy because `Components::Describe` hands
			// back a reference into a `std::deque` that only ever grows, so the
			// address is stable for the life of the process. A slot is allowed
			// to resolve later than the authority that declared it.
			const ecs::TypeDescriptor *Descriptor = nullptr;
			const ecs::Schema *Description = nullptr;
			std::vector<std::byte> Definition;

			// Whether a row of this component may go into a delta at all: it is
			// registered, it has a serialisation, and its widest stored value
			// still leaves room in a message.
			//
			// A refused slot is warned about when it is resolved, where it used to
			// be warned about once per client per tick.
			bool Sendable = false;

			bool Resource = false;

			// Whether this slot is the attribute table, which crosses as one
			// entry per instance holding changed attributes rather than as a
			// resource value. See `Client::AttributeAcked`.
			bool Attributes = false;

			// Whether this slot is `AuthoritySettings::PoseComponent` with a
			// wire form the pose lane can carry.
			bool Pose = false;

			// Whether this slot is `AuthoritySettings::PoseComponent`, in either
			// form, or one of its `PoseCompanions`.
			//@{
			bool Leads = false;
			bool Companion = false;
			//@}

			// Whether this slot is one of `AuthoritySettings::StreamedComponents`.
			bool Streamed = false;

			// This tick's changed rows, ascending by entity, with rows the slot's
			// suppressor covers left out. The attribute slot's are read from the
			// table's change journal, so they cost the changes and not the table.
			std::vector<ChangedRow> Rows;

			// The pose slot's wire codes, one per row of `Rows`, encoded once for
			// all clients. The store and change version they were built at let
			// another authority over the same store copy both lists.
			std::vector<PoseCode> Codes;

			// Whether `Rests` says how this slot's rows cross. See `StandsExact`.
			bool Rests = false;

			uint64_t CodesIdentity = 0;
			uint64_t CodesVersion = 0;

			// The other slots' values, one per row of `Rows` and written once for
			// all clients, or empty where each client writes its own. A block
			// holds `ENCODE_GRAIN` rows and is filled by one worker.
			//@{
			std::vector<EncodedRow> Encoded;
			std::vector<core::ByteWriter> EncodedBlocks;
			//@}

			// The column runs the dirty bits named this tick, which `Rows` is
			// built from. Empty for a signed slot, which carries its changed ids
			// in `Signature::Changed` instead.
			std::vector<ColumnRun> Changed;
		};

		struct Signature {
			bool Complete = false;
			Signature *SharedSource = nullptr;
			uint64_t StoreIdentity = 0;
			uint64_t MutationVersion = 0;
			ecs::ComponentId SourceId;

			// Entity, last hash - ascending by entity id, because `SignSlot`
			// compares it against sorted `Hashed` before swapping the two buffers.
			// For a type with a `ContentRevision` the hash is that revision.
			//
			// **A sorted vector rather than a hash map, as of v0.18.** A tick with
			// twenty thousand signed entities did twenty thousand
			// `unordered_map::try_emplace` calls here, each a scattered heap node;
			// walking two sorted sequences together touches memory in order instead.
			// It also folds in what used to be a second full pass: an entity this
			// tick's carrier set skipped past is simply not carried into the
			// rebuilt vector, so the map's separate dead-entry sweep no longer
			// exists.
			std::vector<std::pair<uint64_t, uint64_t>> Hashes;

			std::vector<uint64_t> Changed;

			// One contiguous block of this slot's column, as `Store::EachConstRuns`
			// hands it over.
			//
			// **Gathered on the owning thread and hashed off it**, which is the
			// whole reason `Resign` is in two passes. `EachConstRuns` walks the
			// archetype tables and may only be called by the thread that owns
			// the store; the hashing that follows touches nothing outside this
			// slot. Splitting them is what lets a dozen signed components be
			// signed at once rather than one after another - measured as a
			// dozen even costs of about 0.3 ms each, so the shape of the work
			// was already a fan-out waiting to happen.
			//
			// See `ColumnRun` for how long the borrowed pointers stay good.
			std::vector<ColumnRun> Runs;

			// Bytes one value occupies, read once on the owning thread because
			// `Components::Describe` takes the registry's process-wide lock.
			size_t Stride = 0;

			// Writes what crosses of a value, for a type whose wire form has no exact
			// one beside it: two values that cross as the same bytes are then the same
			// to every client. Null signs the value as it is stored.
			void (*Crosses)(core::ByteWriter &writer, const void *source, size_t count) = nullptr;

			// This slot's scratch, per slot rather than shared.
			//
			// **One buffer between every slot was right while they were signed
			// one at a time and is a race now.** Held rather than local for the
			// reason it always was: a vector whose size barely moves, rebuilt
			// every tick, should not allocate every tick.
			// After signing it holds the preceding hashes for optional row tracing,
			// of the rows that changed at least.
			std::vector<std::pair<uint64_t, uint64_t>> Hashed;

			// The rows `SignSlot` read last, run after run, and the bytes they had. A component
			// somebody holds a pointer to is read whole every tick, and most rows are then as
			// they were, which costs less to find out than their hashes. Both are empty when
			// `Hashes` came from anywhere else, and the bytes until the rows stood for a tick.
			//@{
			std::vector<ecs::Entity> HeldRows;
			std::vector<std::byte> HeldValues;
			//@}
			// For how many more signings `HeldValues` is not worth its keep, since much moved.
			uint8_t Restless = 0;

			// What this slot cost, so the panel keeps its row per component.
			//
			// **Timed by whichever worker signed it and reported by the owner.**
			// `FrameGraph` drops a span opened off the owning thread, so signing
			// in parallel would have quietly taken away the per-component
			// breakdown - which is the thing that showed signing to be a dozen
			// even costs rather than one expensive one.
			float Milliseconds = 0.0f;
		};

		// One publishing lane, and everything the per-client body writes that
		// does not belong to the client.
		//
		// **The authority used to keep one copy of each of these, which was
		// right while the loop was serial and is a race the moment two clients
		// are published at once.** Held rather than local for the reason they
		// always were: vectors whose size barely moves, rebuilt every tick,
		// should not allocate every tick.
		//
		// **A lane and not a client.** The storage is what keeps the allocation
		// out of the tick, and a server publishing two hundred clients through
		// eight workers needs eight of these, not two hundred. Which lane a
		// client lands in changes nothing it produces: every field here is
		// cleared before it is used and no client reads another's.
		struct Lane {
			// The tick being published.
			uint64_t Tick = 0;

			// The oldest publication a message is held for, or zero.
			uint64_t Awaited = 0;

			// The first publication with a change that no candidate stands for: a
			// row that goes the oversize way, or one the recovery walk did not get
			// to.
			uint64_t LeftOut = UINT64_MAX;

			// The entities this client may be sent, ascending by handle.
			std::vector<ecs::Entity> Visible;

			// Whether interest let this client see each `Bearing` row. Once the
			// structure pass has run this is exactly `Client::Known`, so a row
			// with a `BearingSlot` is tested here instead of in that set.
			std::vector<uint8_t> Accepted;

			// The rows this tick built, their encoded values, and what they come
			// to in a message before any entry overhead.
			//@{
			std::vector<Candidate> Candidates;
			core::ByteWriter Values;
			size_t RowBytes = 0;
			//@}

			// The candidates to pack, first to send first. Every candidate in the
			// order it was built when the tick may fit, and otherwise only as many
			// of the best as the budget can hold.
			std::vector<uint32_t> Order;

			// The rows that travel with a pose, by entity, and the pose slot with
			// the range of its candidates. The first is empty while no body goes
			// through a doorway, and then nothing else is looked at.
			//@{
			struct Companion {
				uint64_t Entity = 0;
				uint32_t Candidate = 0;
				uint32_t Pose = UINT32_MAX;
				// Its pose is owed and not offered in this tick, so it waits.
				bool Waits = false;
				// While `KeepCompanions` runs, on a body's first row: they are in.
				bool Taken = false;
			};
			std::vector<Companion> Companions;
			std::vector<uint32_t> PairedOrder;
			size_t PoseSlot = SIZE_MAX;
			uint32_t FirstPose = 0;
			uint32_t EndPose = 0;
			//@}

			// The candidates' ranks, sorted from the front only as far as `Order`
			// was drawn from, and the heap of rows a refinement moved back.
			//@{
			std::vector<Rank> Ranks;
			std::vector<Rank> Demoted;
			//@}

			// What each pose-lane candidate sends, recorded once it is placed.
			std::vector<Client::PoseSent> Poses;

			// One score per *entity* per client, indexed against `Bearing`.
			//
			// **Because a score is a function of the client and the entity, and
			// a candidate is a row.** An entity with a transform, a motion, a
			// name and a class is four candidates that a host's scorer is asked
			// about four times for one answer - and the answer costs whatever
			// that host's lookup costs, which for `mono.server` includes an
			// occlusion raycast. A quiet NaN is "not asked", and each client's
			// answers are put back to it through the candidates that asked, so
			// nothing walks the world to clear them.
			std::vector<float> Scores;

			// The same, for the refined half, and a second array rather than a
			// flag beside the first.
			//
			// A refinement is asked about the entities inside the window and
			// about no others, so "not asked" and "asked and unchanged" have to
			// stay distinguishable: writing a refined value back over `Scores`
			// would make the second row of an entity already in the window look
			// unrefined the moment the window moved.
			std::vector<float> Refined;

			// Which declared slot each entry's rows came from, and which message
			// each entry is currently open in.
			//@{
			std::vector<size_t> SourceSlot;
			std::vector<size_t> OpenEntry;
			//@}

			// The message being filled, and cleared entries kept for the next one
			// to open, so packing allocates nothing but what it sends.
			//@{
			Delta Piece;
			std::vector<ComponentDelta> SpareEntries;
			//@}

			// The entities being merged into one slot's `OutstandingSet`, and
			// where that set's rows about to be offered sit in it.
			//@{
			std::vector<uint64_t> Joining;
			std::vector<uint32_t> Seats;
			//@}

			// The rows one slot is finished with: nothing stands behind them, or
			// the oversize path carries them. Erased once the slot is built, so
			// `Seats` stays good while it is.
			std::vector<uint64_t> Dropping;

			// The entities this client has just been told about, seeded into
			// every component's unconfirmed set so the recovery walk carries
			// them.
			std::vector<uint64_t> Appearing;

			// The subset of `Resolved` one audit's batch actually carries, which
			// is what its leaf ordinals count in.
			std::vector<ecs::ComponentId> Auditable;

			// What this lane's audits have hashed of values that say when they
			// change, so a picture is not written again for each client.
			AuditLeaves Leaves;

			// Where one audit's walk is in each unconfirmed set that has rows.
			struct Walk {
				const OutstandingSet *Rows = nullptr;
				size_t Cursor = 0;
			};
			std::vector<Walk> Unsettled;

			// The non-overlapping pieces of a client's publish, in nanoseconds.
			//
			// **This is what an `ENGINE_PROFILE` in the per-client path became.**
			// `core::FrameGraph` drops a span it did not open on the recording
			// thread, so the moment the loop went parallel every one of those
			// bars would have turned into a number in the drop counter - which
			// is exactly the way profiling a parallel loop misleads. The lanes
			// count nanoseconds with no lock and `Publish` reports the totals
			// under the names the spans used, so the graph reads the same
			// whether the tick ran on one thread or twenty-three.
			//
			// **Leaves rather than a tree.** `FrameGraph::Report` adds a flat
			// bar, so a total reported beside its own parts would count the
			// parts twice. What is here is exactly the set of blocks that do not
			// contain one another.
			enum class Phase : uint8_t {
				Interest,			///< Filtering `Bearing` through the host's predicate.
				Structure,			///< What this client gained and lost since last tick.
				PrepareOutstanding, ///< Seeding the unconfirmed sets.
				DetectRows,			///< Turning what moved into candidate rows.
				RecoverRows,		///< Re-offering what the client has not confirmed.
				CommitRows,			///< Dropping the rows a component is finished with.
				Score,				///< The host's cheap priority hook.
				Sort,				///< Ordering the candidates.
				Refine,				///< The host's expensive priority hook.
				Pack,				///< Cutting the delta into messages.
				Record,				///< The acknowledgement bookkeeping.
				Audit,				///< Hashing a slice of what the client holds.
				Attributes,			///< Offering and encoding attribute rows.

				Count
			};

			std::array<double, static_cast<size_t>(Phase::Count)> Spent{};

			// Times a block into one of `Spent`.
			//
			// One monotonic clock read at each end and an add, which is what an
			// `ENGINE_PROFILE` costs when nothing is attached - so this is the
			// same price for a number that survives being taken on a worker.
			class Timed {
			  public:
				// Starts timing `phase` on `lane`, which must outlive this.
				Timed(Lane &lane, Phase phase);

				// Adds the elapsed nanoseconds to the phase.
				~Timed();

				// Each instance records exactly once, so there is nothing a copy
				// could mean.
				//@{
				Timed(const Timed &) = delete;
				Timed &operator=(const Timed &) = delete;
				//@}

			  private:
				double &Into;
				uint64_t Began;
			};

			// What this lane's clients contributed to `Statistics`, merged into
			// `Stats_` in lane order once the batch has finished.
			//
			// **Only the counters a per-client publish touches**, rather than a
			// whole `Statistics`: the rest are cumulative across `Receive` and
			// merging them by addition would count them twice. Sums and one
			// maximum, so the merge order does not change the answer - it is
			// done in lane order anyway, because a number that depended on which
			// worker finished first would be a number nobody could reproduce.
			struct Tally {
				// The messages this lane built and their total size. See
				// `Statistics::Messages` and `Statistics::Bytes`.
				//@{
				size_t Messages = 0;
				size_t Bytes = 0;
				//@}

				// Creates, destroys and forgets. See `Statistics::StructureBytes`
				// and `Statistics::Entered`.
				//@{
				size_t StructureBytes = 0;
				size_t Entered = 0;
				size_t Forgotten = 0;
				//@}

				// Entities that passed interest, over this lane's clients only.
				// See `Statistics::Visible` for what summing them means.
				size_t Visible = 0;

				// Values this lane held back because the budget was spent. See
				// `Statistics::Deferred`.
				size_t Deferred = 0;

				// Audits this lane built and their size. See `Statistics::Audits`.
				//@{
				size_t Audits = 0;
				size_t AuditBytes = 0;
				//@}

				// Rows this lane staged as a blob for being too big for any
				// message. See `Statistics::Oversized`.
				size_t Oversized = 0;

				// Rows built, rows ranked and questions asked of the refinement
				// hook. See the `Statistics` fields of the same names.
				//@{
				size_t Offered = 0;
				size_t Ranked = 0;
				size_t Refined = 0;
				//@}

				// The longest deferred wait this lane saw, in ticks.
				//
				// **Merged by maximum where the counts above merge by sum**, and
				// that asymmetry is what keeps the figure independent of how
				// many lanes ran: the stalest value in the world is the stalest
				// one some lane saw, and adding two lanes' worst cases would
				// report a wait nothing waited. See `Statistics::Stalest`.
				uint64_t Stalest = 0;
			};

			Tally Stats;

			// Bytes of the rows sent, by component slot.
			std::vector<uint64_t> SlotBytes;

			// Whether this lane found that one audit group does not fit a
			// message.
			//
			// **A flag rather than the setting itself.** Switching the audit off
			// is a write to `Settings_`, and a worker writing a setting every
			// other worker is reading is the race the whole of this struct
			// exists to avoid. The owner applies it after the batch.
			bool AuditTooLarge = false;
		};

		// Queues an inbound delta, having checked only that somebody has said
		// who owns what. The filtering is `ApplySubmitted`'s.
		//
		// **Takes the resolved `Client` and not its id**, because the one caller
		// has already looked it up and a second lookup from the same id would be
		// a second answer to a question already answered.
		bool Submit(Client &into, Delta &&delta);

		Client *Reach(ClientId client);
		const Client *Reach(ClientId client) const;
		void Survey(ecs::Store &store);
		void ResolveSurvey(ecs::Store &store);
		// Refills `Crossings` and the lists beside it from the registries, when one
		// of those or a declaration has changed.
		void ResolveCrossings();
		// Whether a slot names a type this process has, with a definition that fits.
		static bool Resolves(const Crossing &crossing);
		struct BearingTable {
			// Replicated component IDs carried by this archetype, in sorted order.
			std::vector<ecs::ComponentId> PresentIds;
			// Nonlocal authoritative entity IDs, owned only for this publication round.
			std::vector<uint64_t> EligibleIds;
		};
		struct WorldSurvey {
			// Every component requested by any authority serving this world.
			std::vector<ecs::ComponentId> UnionIds;
			// The union and what makes a row local, reused by each gather.
			std::vector<ecs::ComponentId> Subjects;
			// Current archetype membership and locality, collected once per world.
			std::vector<BearingTable> Tables;
			// Active entries; inactive nested vectors retain only reusable capacity.
			size_t TableCount = 0;
			// The store and layout the active tables were gathered from.
			uint64_t GatheredIdentity = 0;
			uint64_t GatheredLayout = 0;
			// Which rows carried the union then, and the classes they had. While
			// these and the union repeat, the tables hold the same rows, unless a
			// row was local: then its parents count too, and the layout decides.
			ecs::RowStamp GatheredRows{};
			uint64_t GatheredClasses = 0;
			bool GatheredLocal = false;
			// What the last gather read to find out, zero when nothing moved.
			size_t WalkedRows = 0;
			std::vector<ecs::ComponentId> GatheredIds;
		};
		static void GatherBearing(ecs::Store &store, WorldSurvey &survey);
		void
		PrepareSurvey(ecs::Store &store, const WorldSurvey &survey, std::span<Authority *const> shared = {});
		void FinishSurvey(ecs::Store &store, std::span<Authority *const> shared = {});
		void GatherSignatures(ecs::Store &store, std::span<Authority *const> shared = {});
		static void CompareSignature(Signature &signature);
		void SignSignatures();
		void ReportSignatures();
		void ResetPublishStatistics();
		void PublishAfterSurvey(ecs::Store &store, uint64_t tick);

		// Signs one slot from the runs `Resign` gathered for it.
		//
		// **Called from a worker.** It reads the store's columns through those
		// runs and writes only into the signature handed to it, which is what
		// makes a dozen of them at once safe.
		static void SignSlot(Signature &signature);
		// Whether the runs are the rows of the last time, each in its place.
		static bool HoldsRowsOf(const Signature &signature);
		// `SignSlot` for such rows once their values are held: hashes those whose bytes moved.
		static void SignWrittenRows(Signature &signature);

		// Bytes of a join still owed to a client, across both blobs.
		static size_t Owed(const Client &client);
		void DiscoverSchemas();
		void StageSchemas(Client &client, const ecs::Store &store, std::span<const ecs::Entity> visible);
		void StreamSchemas(Client &client);

		// The blobs of one publish and the clients that are owed one or a part of
		// one, defined where they are made.
		//@{
		struct Image;
		struct StagedClient;
		struct ImageSet;
		//@}

		// Copies `entities` out of the world for a blob, or finds the image this
		// publish has already made of the same rows.
		//
		// @return The image's index in the set.
		size_t StageImage(
			ImageSet &images,
			ecs::Store &store,
			std::span<const ecs::Entity> entities,
			bool overlay = false,
			std::optional<std::span<const ecs::Entity>> resourceOwners = std::nullopt
		) const;

		// Fills `into` with the values a client would decode for these entities. `images` keeps
		// what the copies of one publish share.
		void CopyImage(
			ImageSet &images,
			ecs::Store &into,
			ecs::Store &store,
			std::span<const ecs::Entity> entities,
			bool overlay,
			std::optional<std::span<const ecs::Entity>> resourceOwners
		) const;

		// Writes and compresses every staged image, spread over the workers.
		void PackImages(ImageSet &images) const;

		// Writes one image and drops its copy. Called from a worker.
		void PackImage(Image &image) const;

		// Picks the rows of a join and stages the world and its preface.
		void BeginSnapshot(
			Lane &lane,
			ClientId handle,
			Client &client,
			ecs::Store &store,
			ImageSet &images,
			StagedClient &into
		);

		// Puts a client's packed world in its stages and starts it afresh from
		// there. A world that could not be written changes nothing.
		void FinishSnapshot(
			Client &client,
			const ecs::Store &store,
			ImageSet &images,
			const StagedClient &staged,
			uint64_t tick
		);

		// Keeps changes newer than a streaming snapshot eligible for recovery.
		void RetainStreamingChanges(const ecs::Store &store, Client &client, uint64_t tick);

		// Records that a blob about to be sent carries the attribute table as
		// it stands for the instances in `carried`: the client is current
		// through the table's newest revision for each of them that `Known`
		// holds and has a row, and owes a whole row for anything else.
		void SettleAttributes(const ecs::Store &store, Client &client, std::span<const ecs::Entity> carried);

		// Reads the attribute table's journal into the attribute slot's
		// `Crossing::Rows`, or every row when the table is new to this
		// authority.
		void SurveyAttributes(ecs::Store &store, Crossing &crossing);

		// Offers one client the attribute rows owed to it: rows of instances
		// it has just been told about, then a bounded walk of the unconfirmed
		// rest, which this tick's changed rows join. `offer` is
		// `BuildComponents`' row writer.
		//
		// @return Whether the walk's bound may have left rows out.
		template <class Offer>
		bool OfferAttributes(
			Lane &lane,
			const ecs::Store &store,
			const Crossing &crossing,
			Client &client,
			OutstandingSet &unconfirmed,
			Offer &&offer
		);

		// What `OfferAttributes` hands the row writer for one instance: its row
		// and the revision the client already holds it through (zero for the
		// whole row).
		struct AttributeOffer {
			const ecs::AttributeRow *Row = nullptr;
			uint64_t After = 0;
		};

		// Stages the entities `Client::Oversize` names as an overlay blob.
		//
		// **The same three pieces of machinery a preface uses, aimed at a
		// handful of entities instead of at a container.** A value larger than a
		// delta message needs a path that chunks, and this module has exactly
		// one; what it does not need is the whole world, which is what a
		// re-snapshot would have cost - measured at 81 ticks of streaming on a
		// scene of a hundred entities, twice, for three module scripts nothing
		// had edited.
		//
		// @return Whether there was anything to stage.
		bool StageOversize(
			Lane &lane,
			ClientId handle,
			Client &client,
			ecs::Store &store,
			ImageSet &images,
			StagedClient &into
		);

		// Puts the packed slice in the client's preface stage.
		void FinishOversize(
			Client &client,
			const ecs::Store &store,
			ImageSet &images,
			const StagedClient &staged,
			uint64_t tick
		);

		// Sends one client the next part of what it is owed.
		void StreamOwed(ClientId handle, Client &client, uint64_t tick);

		void StreamSnapshot(Client &client);
		// Filters `BearingEntities` through the host's interest selector into
		// `Lane::Visible`, ascending by handle.
		void SelectVisible(Lane &lane, ClientId handle, const ecs::Store &store);

		// Publishes one client that owes no snapshot bytes.
		//
		// **Called from a worker**, so what it may touch is the rule rather than
		// an implementation detail: this client, this lane, and everything
		// `Survey` left read-only. The store is read through `Alive`,
		// `HasComponent` and `GetComponent`, which are `const` and take no
		// affinity; the run walks that do are all in `Survey`, and building a
		// world - which is what a join does - is in `Publish`'s serial pass.
		void PublishOne(Lane &lane, ClientId handle, Client &client, ecs::Store &store, uint64_t tick);

		// How many lanes to publish `clients` steady-state clients through.
		//
		// One below `AuthoritySettings::ParallelClientThreshold`, and otherwise
		// the pool plus the calling thread, capped at the client count.
		size_t LanesFor(size_t clients) const;

		// Folds every lane's phase timings into the frame graph and the metrics
		// sink, on the thread that owns both.
		void ReportPhases(size_t lanes);

		// Counts what each component's rows came to over every client.
		//
		// @return Their sum.
		size_t ReportRowBytes(size_t lanes);

		// Counts the last publish's bytes by what they were for.
		//
		// @param rows What `ReportRowBytes` answered for it.
		void ReportBytes(size_t rows) const;

		// Where `id` sits in `Bearing`, resuming from `cursor`, or `NO_SEAT`.
		uint32_t BearingSlotOf(uint64_t id, size_t &cursor) const;

		void BuildComponents(Lane &lane, ecs::Store &store, Client &client);

		// Fills `Lane::Order` with the best candidates, best first, stopping once
		// their bytes reach `spend`.
		//
		// Nothing past that point is put in order: the packing pass stops there,
		// and on a server over its budget the tail is most of the world.
		void Prioritise(Lane &lane, ClientId client, size_t spend);

		// Asks the host's cheap hook about each candidate's entity once and
		// builds `Lane::Ranks` from the answers.
		void Score(Lane &lane, ClientId client);

		// Finds the pose of each row in `Lane::Companions`.
		void FindPosesOfCompanions(Lane &lane, const Client &client) const;

		// Puts each pose in `Lane::Order` and its companions one after another.
		// Does nothing without companions.
		static void KeepCompanions(Lane &lane);

		// Cuts the rows `Lane::Order` names into messages. `delta` supplies the
		// header every message repeats.
		Placement Pack(Lane &lane, Client &client, const Delta &delta, size_t messageLimit);

		// The newest publication the client holds everything of once it has this
		// one, by what the last packing pass left out.
		uint64_t SettledBy(const Lane &lane, const Client &client) const;

		void Record(Lane &lane, Client &client, const Placement &placed);

		// Whether a publish that offered these rows left the client owed something
		// a message waits for.
		bool StillOwed(const Lane &lane, const Client &client) const;

		// How many messages of values this tick may be for a client, fewer each
		// time no tick has been acknowledged for longer than an answer takes.
		size_t FitTick(Client &client, uint64_t tick) const;

		// Writes one pose-lane entry for `entity` into `into`, binding a slot
		// when the entity has none. Called from a worker; touches only the
		// client and the lane.
		//
		// @return An index into `Lane::Poses`, or `NO_POSE` when the row must
		//         go the generic way.
		uint32_t OfferPose(
			Lane &lane, Client &client, ecs::Entity entity, const PoseCode &code, core::ByteWriter &into
		) const;

		// One value's pose code through its wire form, or `NO_POSE_CODE` when
		// this value's is longer than `POSE_CODE_BYTES`. `exact` as in `StandsExact`.
		static void
		EncodePose(const ecs::TypeDescriptor &descriptor, const void *value, bool exact, PoseCode &code);

		// How one entity's pose crosses: exact while it stands still, compact while
		// it moves. One answer for every client, so the snapshot, the delta and the
		// audit agree on what a client holds.
		struct PoseRest {
			uint64_t Entity = 0;
			// `ObservationRound` of the last change.
			uint64_t ChangedAt = 0;
			bool Exact = true;
		};

		// Whether the pose of this entity crosses by `ecs::WireFormat::WriteExact`.
		// Always `false` for a crossing whose changes are not observed row by row.
		bool StandsExact(const Crossing &crossing, ecs::Entity entity) const;

		// Adds to a pose slot's rows what has just come to a stand and was last sent
		// compact, so that every client gets where it stands.
		void AddRested(ecs::Store &store, Crossing &crossing, std::span<const ecs::ComponentId> suppressors);

		// Makes room for the rests of these rows, which workers then write.
		void ReserveRests(std::span<const ChangedRow> rows);

		// The seat of an entity `ReserveRests` made room for.
		PoseRest &RestAt(uint64_t entity);

		// Builds every slot's `Crossing::Rows` from what its detector named, and
		// the pose slot's codes beside them, or copies that slot from a `shared`
		// authority that already encoded it.
		void GatherRows(ecs::Store &store, std::span<Authority *const> shared);

		// Writes one slot's changed rows once for every client.
		void EncodeRows(Crossing &crossing) const;

		// Frees the slots of entities the client no longer holds.
		static void ReleasePoses(Client &client, std::span<const ecs::Entity> entities);

		// Takes the codes publication `revision` carried as the client's
		// baselines, and its bindings as held.
		static void AcknowledgePoses(Client &client, uint64_t revision);

		// Forgets every slot, so each pose binds again.
		static void ResetPoses(Client &client);

		// Fills `Structure::Owed` from what the survey found each created
		// entity to carry.
		void CountOwed(const ecs::Store &store, Structure &structure) const;

		void EmitStructure(Client &client, const Structure &structure);

		// Builds this tick's audit for one client, if one is due.
		//
		// Emitted after the delta and never before it, so the message the byte
		// budget turns away first is the one whose loss costs nothing.
		void EmitAudit(Lane &lane, const ecs::Store &store, ClientId handle, Client &client, uint64_t tick);

		// Takes a client's answer to an audit, having decided the server agrees
		// it asked the question.
		bool Dispute(ClientId client, Client &into, const replication::Disputed &disputed);

		AuthoritySettings Settings_;
		std::function<bool(ClientId, ecs::Entity, const ecs::Store &)> Interest;
		std::function<void(ClientId, const ecs::Store &, std::span<const ecs::Entity>, std::span<uint8_t>)>
			InterestBatch;
		std::function<float(ClientId, ecs::Entity)> Priority;

		// The expensive half of the score, asked only about the rows in
		// contention. See `SetPriorityRefinement`.
		std::function<float(ClientId, ecs::Entity, float)> Refinement;
		std::function<bool(ecs::Entity, const ecs::Store &)> Preface;
		std::function<float(ClientId, ecs::Entity, const ecs::Store &)> JoinNearness;
		size_t JoinNearbyCount = 0;
		std::function<bool(ClientId, const ecs::Store &)> JoinReady;
		std::function<bool(ClientId, const Identify &)> IdentityCheck;

		// Empty refuses everything, which is the safe half of the default. See
		// `SetOwnership`.
		std::function<bool(ClientId, ecs::Entity, const ecs::Store &)> Ownership;
		// Absent allows every replicated component. See `SetSubmittable`.
		std::optional<std::vector<core::Name>> Submittable;
		std::vector<core::Name> Components;

		// `replication.bytes.row.` and the component's name, by slot.
		std::vector<std::string> RowByteCounters;
		core::Name ObservationWorld;
		core::Name ObservationAuthority;
		ReplicationObservations *Observations = nullptr;
		uint64_t ObservationRound = 0;

		std::vector<ChangeDetection> Detection;
		std::vector<bool> Resources;
		std::vector<bool> Automatic;
		std::vector<bool> Enabled;
		uint64_t ObservedSchemaRevision = 0;
		uint64_t SchemaRevision = 1;

		// What `Crossings` and `ResolvedSuppressors` were resolved from: this
		// authority's own declarations and the process-wide registries. While all
		// three repeat, so do the answers.
		//@{
		uint64_t DeclaredRevision = 1;
		uint64_t ResolvedDeclarations = 0;
		uint64_t ResolvedComponents = 0;
		uint64_t ResolvedSchemas = 0;
		//@}

		// Per slot, the tags whose presence suppresses that component's deltas
		// for one entity, empty for none. See `SuppressWhenTagged`.
		//
		// Parallel to `Components` for the same reason `Detection` is: these are
		// three facts about one slot, and a map keyed by name would be a second
		// place the slot list could be wrong.
		std::vector<std::vector<core::Name>> Suppressors;

		// The same lists resolved to ids, refilled by `Survey` beside `Resolved`.
		// A tag no component is registered under is left out.
		//
		// Held rather than looked up in the delta loop because that loop runs per
		// component per client per tick, and `Components::Find` is a hash of a
		// string each time.
		std::vector<std::vector<ecs::ComponentId>> ResolvedSuppressors;

		// Every tag of those lists once. An audit leaves out whoever carries one.
		std::vector<ecs::ComponentId> DerivingTags;

		// Retain allocation capacity only. Every publication rebuilds all survey values.
		WorldSurvey BearingScratch;

		std::vector<Signature> Signatures;

		std::vector<Client> Clients;
		Statistics Stats_;

		// The subset of `Lane::Visible` the preface predicate claimed, refilled
		// per join rather than per publish because that is the only moment it is
		// asked.
		//
		// **On the authority rather than on a lane, and that is the invariant
		// rather than an oversight.** A join is built on the thread that owns
		// the store - see `Publish` - so there is exactly one of these in flight
		// at a time and a copy per lane would be a copy nothing ever fills.
		std::vector<ecs::Entity> Preceding;

		std::vector<uint64_t> Bearing;

		// `Bearing` as entity handles, materialized once after each survey while a
		// batch selector is installed. `PublishOne` only reads it while client
		// lanes run.
		std::vector<ecs::Entity> BearingEntities;

		// The survey `Bearing` was found from. While the store, its layout, the
		// surveyed component union and this authority's resolved components all
		// repeat, the gathered tables are the same and so is `Bearing`.
		uint64_t BearingIdentity = 0;
		uint64_t BearingLayout = 0;
		std::vector<ecs::ComponentId> BearingUnion;
		std::vector<ecs::ComponentId> BearingResolved;
		bool BearingHasEntities = false;

		// The signed slots this tick, as indices into `Signatures`.
		//
		// Built by `Resign`'s first pass so the second is a flat parallel range
		// rather than a walk that skips most of what it visits.
		std::vector<size_t> ResignWork;

		std::vector<ecs::ComponentId> Resolved;

		// What each declared slot resolves to, indexed by slot.
		//
		// **`Resolved` is compacted and this is not, which is the whole point.**
		// `Detection`, `Signatures` and `Suppressors` are keyed by slot, so a pass
		// over any of them cannot use `Resolved`'s indices - `ResolvedSuppressors`
		// carries the same warning.
		//
		// This is the whole of what `Publish`'s per-client loop needs to know
		// about a component, which is what lets that loop take the registry's
		// process-wide mutex **zero** times. See `Crossing`.
		std::vector<Crossing> Crossings;

		// `PoseRest` by entity index, in pages as `Client::PoseSlotOf` is, for the
		// store of this identity.
		//@{
		std::vector<std::vector<std::vector<PoseRest>>> Rests;
		uint64_t RestsIdentity = 0;
		//@}

		// The attribute table's journal as this authority last read it: which
		// table (`ecs::AttributeTable::JournalId`) in which store, and the
		// cursor after the read. `AttributeEpoch` advances when the table is
		// replaced or removed, which voids every client's `AttributeAcked`.
		uint64_t AttributeJournal = 0;
		uint64_t AttributeStore = 0;
		uint64_t AttributeCursor = 0;
		uint64_t AttributeEpoch = 1;
		std::vector<uint32_t> AttributeIndices;

		// The same list as names, which is what an audit puts on the wire. Kept
		// beside `Resolved` rather than derived from `Components`, because a
		// leaf's ordinal is a position in both and only a shared filling pass
		// keeps them the same positions.
		std::vector<core::Name> ResolvedNames;

		// The lanes, one per thread a publish may use. Never shrunk, so a tick
		// with fewer clients keeps the buffers the busiest tick grew.
		std::vector<Lane> Lanes;

		// The live clients whose publish is neither a join nor a chunk of one,
		// as indices into `Clients`, in ascending index order.
		//
		// Built by the serial pass and spread across the lanes by the parallel
		// one. Ascending, because the bytes a client receives may not depend on
		// which lane it landed in and the order it is *listed* in is the one
		// thing about that split a reader can check.
		std::vector<uint32_t> Steady;
	};
}

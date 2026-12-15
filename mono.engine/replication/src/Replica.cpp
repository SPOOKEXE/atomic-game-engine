#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Observation.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/replication/Submission.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/WallClock.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <unordered_set>

namespace engine::replication {

	const char *Describe(ApplyStatus status) {
		switch (status) {
		case ApplyStatus::Ok:
			return "ok";
		case ApplyStatus::Malformed:
			return "malformed";
		case ApplyStatus::Stale:
			return "stale";
		case ApplyStatus::BadChunk:
			return "bad chunk";
		case ApplyStatus::BadSnapshot:
			return "bad snapshot";
		case ApplyStatus::UnknownComponent:
			return "unknown component";
		}
		return "?";
	}

	size_t Replica::SnapshotOutstanding() const {
		return Assembling ? Outstanding : 0;
	}

	uint64_t Replica::ResourceTick(core::Name component) const {
		const auto found =
			std::find_if(ResourceTicks.begin(), ResourceTicks.end(), [component](const auto &entry) {
				return entry.first == component;
			});
		return found == ResourceTicks.end() ? 0 : found->second;
	}

	void Replica::RememberResource(core::Name component, uint64_t tick) {
		const auto found =
			std::find_if(ResourceTicks.begin(), ResourceTicks.end(), [component](const auto &entry) {
				return entry.first == component;
			});
		if (found == ResourceTicks.end())
			ResourceTicks.emplace_back(component, tick);
		else
			found->second = std::max(found->second, tick);
	}

	void Replica::SetObservations(
		core::Name world, core::Name authority, ClientId client, ReplicationObservations *observations
	) {
		ObservationWorld = world;
		ObservationAuthority = authority;
		ObservationClient = client;
		Observations = observations;
	}

	void Replica::ClearForgotten() {
		Forgotten_.clear();
	}

	bool Replica::Count(const replication::Delta &delta, bool applied) {
		const uint64_t revision = delta.Revision == 0 ? delta.Tick : delta.Revision;
		if (!Counting.Counting || revision > Counting.Revision) {
			if (Counting.Counting && !Counting.Whole) {
				Stats_.Incomplete++;
			}

			Counting = Parts{};
			Counting.Tick = delta.Tick;
			Counting.Revision = revision;
			Counting.ConsumedInput = delta.ConsumedInput;
			Counting.Counting = true;
		} else if (revision < Counting.Revision) {
			return false;
		}

		if (delta.Part >= Counting.Held.size()) {
			Counting.Held.resize(static_cast<size_t>(delta.Part) + 1, false);
		}

		Counting.Held[delta.Part] = Counting.Held[delta.Part] || applied;

		if (delta.Final) {
			Counting.Last = delta.Part;
			Counting.Ended = true;
		}

		if (!Counting.Ended) {
			return false;
		}

		for (size_t part = 0; part <= Counting.Last; part++) {
			if (part >= Counting.Held.size() || !Counting.Held[part]) {
				return false;
			}
		}

		Counting.Whole = true;
		return true;
	}

	ApplyStatus Replica::Apply(const SchemaChunk &chunk) {
		if (chunk.TotalBytes < sizeof(uint32_t) ||
			chunk.TotalBytes > ecs::Schemas::MAXIMUM_DEFINITION_BYTES ||
			static_cast<uint64_t>(chunk.Offset) + chunk.Bytes.size() > chunk.TotalBytes)
			return ApplyStatus::BadChunk;
		if (SchemaComponent != chunk.Component || SchemaBytes.size() != chunk.TotalBytes) {
			if (SchemaOutstanding != 0) return ApplyStatus::BadChunk;
			SchemaComponent = chunk.Component;
			SchemaBytes.assign(chunk.TotalBytes, std::byte{0});
			SchemaReceived.assign(chunk.TotalBytes, false);
			SchemaOutstanding = chunk.TotalBytes;
		}
		for (size_t index = 0; index < chunk.Bytes.size(); ++index) {
			const size_t at = chunk.Offset + index;
			if (SchemaReceived[at] && SchemaBytes[at] != chunk.Bytes[index]) return ApplyStatus::Malformed;
		}
		for (size_t index = 0; index < chunk.Bytes.size(); ++index) {
			const size_t at = chunk.Offset + index;
			if (!SchemaReceived[at]) {
				SchemaReceived[at] = true;
				--SchemaOutstanding;
			}
			SchemaBytes[at] = chunk.Bytes[index];
		}
		if (SchemaOutstanding != 0) return ApplyStatus::Ok;
		core::ByteReader definition(SchemaBytes);
		const bool accepted = ecs::Schemas::ReadDefinition(chunk.Component, definition);
		SchemaComponent = {};
		SchemaBytes.clear();
		SchemaReceived.clear();
		return accepted ? ApplyStatus::Ok : ApplyStatus::Malformed;
	}

	ApplyStatus Replica::Apply(ecs::Store &store, const SnapshotChunk &chunk) {
		ENGINE_PROFILE_CAT("replica.snapshot", core::ProfileCategory::Network);
		const uint64_t revision = chunk.Revision == 0 ? chunk.Tick : chunk.Revision;
		if ((Joined_ && revision == AppliedRevision_) ||
			(chunk.Stage == SnapshotStage::Preface && Prefaced_ && revision == PrefacedRevision))
			return ApplyStatus::Stale;
		if (revision < AppliedRevision_ || (Counting.Counting && revision < Counting.Revision))
			return ApplyStatus::Stale;

		// **The stage is part of the buffer's identity, beside the tick.** A join
		// is two blobs taken at one tick, so two of the same length would
		// otherwise be assembled into one another - half a preface spliced under
		// half a world, restored without a complaint from anything.
		if (!Assembling || revision != SnapshotRevision || chunk.Tick != SnapshotTick ||
			chunk.Stage != Stage || Snapshot.size() != chunk.TotalBytes) {
			if (Assembling && revision < SnapshotRevision) {
				return ApplyStatus::Stale;
			}

			Snapshot.assign(chunk.TotalBytes, std::byte{0});
			Received.assign(chunk.TotalBytes, false);
			Outstanding = chunk.TotalBytes;
			SnapshotTick = chunk.Tick;
			SnapshotRevision = revision;
			Stage = chunk.Stage;
			Assembling = true;
		}

		const size_t end = static_cast<size_t>(chunk.Offset) + chunk.Bytes.size();
		if (end > Snapshot.size()) {
			return ApplyStatus::BadChunk;
		}

		for (size_t index = 0; index < chunk.Bytes.size(); index++) {
			const size_t at = chunk.Offset + index;
			if (!Received[at]) {
				Received[at] = true;
				Outstanding--;
			}
			Snapshot[at] = chunk.Bytes[index];
		}

		if (Outstanding > 0) {
			return ApplyStatus::Ok;
		}

		// **The preface merges and the world sweeps, and swapping them is the
		// bug.** A preface is a slice of a world, so applying it authoritatively
		// would destroy everything it does not mention - which on a re-snapshot
		// is the entire world the client already holds, wiped a moment before
		// being sent it again.
		const bool preface = Stage != SnapshotStage::World;
		std::vector<core::Name> resources;

		core::ByteReader reader(Snapshot);
		if (!store.Apply(
				reader,
				preface ? ecs::ApplyMode::Overlay : ecs::ApplyMode::Authoritative,
				ecs::ApplyClock::PreserveLocal,
				[&](ecs::ComponentId id) {
					const core::Name component = ecs::Components::Describe(id).Name;
					if (ResourceTick(component) > SnapshotRevision) return false;
					resources.push_back(component);
					return true;
				}
			)) {
			// Apply through the store's scratch path to avoid partial state.
			ENGINE_ERROR("replication: the joining snapshot could not be restored.");
			Assembling = false;
			Snapshot.clear();
			Received.clear();
			return ApplyStatus::BadSnapshot;
		}
		for (const auto component : resources)
			RememberResource(component, SnapshotRevision);

		Assembling = false;
		Snapshot.clear();
		Snapshot.shrink_to_fit();
		Received.clear();

		if (Stage == SnapshotStage::Preface) {
			// **The join is not over and `Applied` does not move.** What has
			// arrived is the part a loading screen is made of; acknowledging the
			// tick it was taken at would tell the server this client holds a
			// world it has been sent a corner of.
			Prefaced_ = true;
			PrefacedRevision = SnapshotRevision;
			Stats_.Prefaces++;

			// **Here rather than left to the caller's next poll**, because the
			// caller's next poll is not a moment - `Connector::Poll` applies the
			// preface and whatever of the world arrived with it in one call, so
			// by the time anything outside looks, the window this preface exists
			// to open has already closed. See `OnPreface`.
			if (Preface_) {
				Preface_(store);
			}

			return ApplyStatus::Ok;
		}

		if (Stage == SnapshotStage::Overlay) {
			Stats_.Overlays++;
			Applied_ = SnapshotTick;
			AppliedRevision_ = SnapshotRevision;
			return ApplyStatus::Ok;
		}

		Counting = Parts{};

		// **A snapshot is the whole world, so nothing in it is half-built.**
		// Anything that was being held is either in these bytes with its parent
		// or is not in them at all, and either way the hold has nothing left to
		// say - keeping it would re-parent an entity the snapshot may have put
		// somewhere else.
		Arriving_.clear();

		Applied_ = SnapshotTick;
		AppliedRevision_ = SnapshotRevision;
		Joined_ = true;
		if (auto *marker = store.ResourceMutable<world::Replica>()) marker->Joined = true;
		Stats_.Snapshots++;
		return ApplyStatus::Ok;
	}

	bool Replica::ExpandPoses(replication::Delta &delta, uint64_t revision, bool &whole) {
		for (ComponentDelta &component : delta.Components) {
			if (component.PoseCount == 0) continue;
			const ecs::ComponentId id = ecs::Components::Find(component.Component);
			if (!id.IsValid()) return false;
			const ecs::TypeDescriptor &descriptor = ecs::Components::Describe(id);
			if (!descriptor.Wire.Present() || descriptor.Wire.Size != POSE_CODE_BYTES) return false;

			size_t missed = 0;
			const size_t before = component.Entities.size();
			if (!Poses_.Read(
					component.Poses,
					component.PoseCount,
					revision,
					component.Entities,
					component.Values,
					missed
				))
				return false;
			Stats_.Poses += component.Entities.size() - before;
			Stats_.PoseMisses += missed;
			if (missed > 0) whole = false;
			component.Poses.clear();
			component.PoseCount = 0;
		}
		return true;
	}

	bool Replica::FollowOrigin(ecs::Store &store, const replication::Delta &delta, uint64_t revision) {
		static const core::Name ORIGIN("world.WorldOrigin");
		static const bool registered = (world::RegisterWorldOriginTypes(), true);
		(void)registered;
		for (const ComponentDelta &component : delta.Components) {
			if (component.Component != ORIGIN || component.Entities.size() != 1 ||
				component.Entities.front() != ecs::NULL_ENTITY)
				continue;
			if (ResourceTick(ORIGIN) > revision) return true;
			core::ByteReader reader(component.Values);
			world::WorldOrigin arriving;
			ecs::Components::Describe(ecs::Components::Of<world::WorldOrigin>()).Read(reader, &arriving, 1);
			if (reader.Failed()) return false;
			const world::WorldOrigin held = world::WorldOriginOf(store);
			// A new step means a new world, which arrives whole.
			if (arriving.Step != held.Step) return true;
			std::array<int64_t, 3> steps{};
			for (size_t axis = 0; axis < 3; axis++)
				steps[axis] = arriving.Steps[axis] - held.Steps[axis];
			// A move one shift cannot make is left to the rows themselves.
			(void)world::ShiftWorldOrigin(store, steps);
			return true;
		}
		return true;
	}

	ApplyStatus Replica::Apply(ecs::Store &store, replication::Delta &delta) {
		ENGINE_PROFILE_CAT("replica.delta", core::ProfileCategory::Network);

		if (!Joined_) {
			Stats_.Stale++;
			return ApplyStatus::Stale;
		}

		const uint64_t revision = delta.Revision == 0 ? delta.Tick : delta.Revision;
		if (delta.Tick < Applied_ || revision < AppliedRevision_ ||
			(Counting.Counting && revision < Counting.Revision)) {
			Stats_.Stale++;
			return ApplyStatus::Stale;
		}

		if (delta.ConsumedInput < ConsumedInput_ || (Counting.Counting && revision == Counting.Revision &&
													 delta.ConsumedInput != Counting.ConsumedInput))
			return ApplyStatus::Malformed;

		// **The write itself is shared with the inbound direction**, which is
		// what `Submission.hpp` is for: a delta going up the wire is the same
		// bytes as one coming down, and the only difference is whether the
		// sender was allowed to say it. Authority entity values are accepted;
		// resource values must also respect the reliable channel's accepted tick.
		bool posesWhole = true;
		if (!ExpandPoses(delta, revision, posesWhole)) {
			Stats_.Malformed++;
			return ApplyStatus::Malformed;
		}

		// A new origin moves this world before the rows that came with it are
		// written, so a row that was resent agrees and one that was not is
		// still right.
		if (!FollowOrigin(store, delta, revision)) {
			Stats_.Malformed++;
			return ApplyStatus::Malformed;
		}

		std::vector<core::Name> resources;
		const WriteOutcome outcome = WriteComponents(store, delta, {}, [&](core::Name component) {
			if (ResourceTick(component) > revision) return false;
			resources.push_back(component);
			return true;
		});
		// Submission preserves completed writes when a later row is malformed.
		// Their freshness must survive that same partial application.
		for (const auto component : resources)
			RememberResource(component, revision);
		if (outcome.Status != ApplyStatus::Ok) {
			return outcome.Status;
		}
		const bool whole = outcome.Whole && posesWhole;

		// **A parent that could not be linked joins the queue that already
		// exists for exactly this.** `Arriving_` holds an entity out of the tree
		// until its tick is whole and re-parents it on release, bounded by
		// `HOLD_DELTAS` - which is the same shape a parent waiting for its own
		// row needs. Two queues doing one job would be two bounds to keep in
		// step, and the one nobody looked at would be the one that grew.
		//
		// An entity already waiting has its parent filled in rather than a
		// second entry made: `HoldArrivals` reads a null `Parent` as "not known
		// yet" and would overwrite it from the tree.
		for (const DeferredParent &deferred : outcome.Deferred) {
			const auto held = std::find_if(Arriving_.begin(), Arriving_.end(), [&](const Arrival &one) {
				return one.Entity == deferred.Child;
			});

			if (held != Arriving_.end()) {
				held->Parent = deferred.Parent;
				continue;
			}

			if (Arriving_.size() >= MAXIMUM_DEFERRED) {
				Stats_.Orphaned++;
				continue;
			}
			Arriving_.push_back(Arrival{deferred.Child, deferred.Parent, Stats_.Deltas});
		}

		const bool complete = Count(delta, whole);

		Stats_.Deltas++;

		// **Straight after the write and before anything can draw.** The rows
		// this delta carried may have put an arriving entity into the tree; the
		// hold takes it back out until the rest of its tick is here.
		if (!Arriving_.empty()) {
			HoldArrivals(store);

			// The bound. An entity held past `HOLD_DELTAS` is shown wherever it
			// has got to, because content that is simply missing is worse than
			// content that arrived in two steps - `HOLD_DELTAS` carries why.
			const uint64_t seen = Stats_.Deltas;
			std::vector<Arrival> overdue;
			std::erase_if(Arriving_, [&](const Arrival &arriving) {
				if (seen - arriving.Since < HOLD_DELTAS) {
					return false;
				}
				overdue.push_back(arriving);
				return true;
			});

			for (const Arrival &arriving : overdue) {
				if (arriving.Parent != ecs::NULL_ENTITY) {
					(void)store.SetParent(arriving.Entity, arriving.Parent);
				}
			}
		}

		if (!whole) {
			Stats_.Partial++;
		}
		if (!whole || !complete) {
			return ApplyStatus::Ok;
		}

		// **The tick is whole: everything the sender emitted for it is applied.**
		// That is the moment "all the properties are set", so it is the moment
		// the parents go back on.
		ReleaseArrivals(store);

		Applied_ = delta.Tick;
		AppliedRevision_ = revision;
		ConsumedInput_ = Counting.ConsumedInput;
		return ApplyStatus::Ok;
	}

	void Replica::HoldArrivals(ecs::Store &store) {
		for (Arrival &arriving : Arriving_) {
			if (arriving.Parent != ecs::NULL_ENTITY) {
				// Already held. The server goes on sending this entity's rows
				// while it works through the tick, and re-reading the parent
				// here would read the null this put there.
				continue;
			}

			const ecs::Entity parent = store.ParentOf(arriving.Entity);
			if (parent == ecs::NULL_ENTITY) {
				continue;
			}

			arriving.Parent = parent;
			store.SetParent(arriving.Entity, ecs::NULL_ENTITY);
		}
	}

	void Replica::ReleaseArrivals(ecs::Store &store) {
		for (const Arrival &arriving : Arriving_) {
			if (arriving.Parent == ecs::NULL_ENTITY) {
				// It never had one. A replicated root is an ordinary thing -
				// `Instance.new` with no parent is exactly this - and putting it
				// somewhere would be inventing a tree the server did not send.
				continue;
			}

			// **Destroyed while it was held is not a fault.** The entity can be
			// gone by now: a projectile that lived two ticks, or a spawn the
			// server took back. `SetParent` answering false is the honest
			// outcome and there is nothing to do about it.
			if (!store.SetParent(arriving.Entity, arriving.Parent)) {
				// **Counted, because the child is now a root that the sender
				// never made one.** It is visible in the wrong place rather
				// than missing, which is the better failure, but a figure that
				// climbs means the sender is emitting children of rows this
				// replica is not being sent. See `Statistics::Orphaned`.
				Stats_.Orphaned++;
			}
		}
		Arriving_.clear();
	}

	ApplyStatus Replica::Apply(ecs::Store &store, const replication::Structure &structure) {
		ENGINE_PROFILE_CAT("replica.structure", core::ProfileCategory::Network);

		if (!Joined_) {
			Stats_.Stale++;
			return ApplyStatus::Stale;
		}
		if (!structure.Created.empty() && !structure.Destroyed.empty()) {
			const std::unordered_set<ecs::Entity> created(structure.Created.begin(), structure.Created.end());
			if (std::ranges::any_of(structure.Destroyed, [&](ecs::Entity entity) {
					return created.contains(entity);
				}))
				return ApplyStatus::Malformed;
		}

		// A replacement can reuse the index of a destroyed child in this message.
		// Unlink the old generation before adopting the new directory entry.
		for (const ecs::Entity entity : structure.Destroyed) {
			store.SetParent(entity, ecs::NULL_ENTITY);
			store.Destroy(entity);
		}
		// Nothing to give a parent back to. Left in the list it would be a
		// `SetParent` on a dead handle every time a tick completed. One pass over
		// the held arrivals rather than one per destroyed row.
		if (!structure.Destroyed.empty() && !Arriving_.empty()) {
			static thread_local std::vector<uint64_t> gone;
			gone.clear();
			for (const ecs::Entity entity : structure.Destroyed)
				gone.push_back(entity.Id);
			std::sort(gone.begin(), gone.end());
			std::erase_if(Arriving_, [](const Arrival &arriving) {
				return std::binary_search(gone.begin(), gone.end(), arriving.Entity.Id);
			});
		}
		for (const ecs::Entity entity : structure.Created) {
			// One poll can drain a forget and a later reappearance. The newest
			// structure says this row is visible again. Discard its old row before
			// creating the new arrival, or a component removed while it was hidden
			// would survive because the reappearance only carries what exists now.
			if (std::erase(Forgotten_, entity) > 0) {
				store.Destroy(entity);
			}
			store.CreateAt(entity);

			// **Recorded before a single component of it has arrived.** The
			// hold is what stops a half-built entity being drawn - see
			// `HoldArrivals` - and the moment to start holding is the moment the
			// entity exists, because the delta that parents it may be the very
			// next message.
			Arriving_.push_back(Arrival{entity, ecs::NULL_ENTITY, Stats_.Deltas});
		}
		Forgotten_.insert(Forgotten_.end(), structure.Forgotten.begin(), structure.Forgotten.end());

		Stats_.Structures++;
		return ApplyStatus::Ok;
	}

	ApplyStatus Replica::Check(const ecs::Store &store, const replication::GroupSignatures &signatures) {
		ENGINE_PROFILE_CAT("replica.audit", core::ProfileCategory::Network);

		if (!Joined_) {
			Stats_.Stale++;
			return ApplyStatus::Stale;
		}

		// **Every name resolved before anything is hashed**, exactly as
		// `WriteComponents` does and for the same reason: a build that cannot
		// name one of these would hash a different set of leaves and report a
		// disagreement about a component rather than about a value. That is a
		// build mismatch and it says so, rather than becoming an audit that
		// disputes everything for ever.
		std::vector<ecs::ComponentId> components;
		components.reserve(signatures.Components.size());
		for (const core::Name named : signatures.Components) {
			const ecs::ComponentId component = ecs::Components::Find(named);
			if (!component.IsValid()) {
				ENGINE_ERROR(
					"replication: an audit names component '{}', which this build has not registered.",
					named.Text()
				);
				return ApplyStatus::UnknownComponent;
			}
			components.push_back(component);
		}

		Disputing_ = replication::Disputed{};
		Disputing_.Tick = signatures.Tick;

		for (const AuditGroup &group : signatures.Groups) {
			if (AuditDigest(store, components, group.Entities, AuditSide::Replica) == group.Digest) {
				continue;
			}
			Disputing_.Groups.push_back(group.Group);
		}

		Stats_.Audits++;
		Stats_.Mismatched += Disputing_.Groups.size();
		return ApplyStatus::Ok;
	}

	ApplyStatus Replica::Receive(ecs::Store &store, std::span<const std::byte> message) {
		ObservationRound++;
		core::ByteReader reader(message);

		Message read;
		if (!ReadMessage(reader, read)) {
			Stats_.Malformed++;
			if (Observations != nullptr) {
				Observations->Record({
					ReplicationHook::ReplicaRejected,
					ReplicaRejectedObservation{
						ExchangeIdentity{
							.World = ObservationWorld,
							.Authority = ObservationAuthority,
							.Client = ObservationClient,
							.Round = ObservationRound,
						},
						MessageKind::Applied,
						ApplyStatus::Malformed,
						static_cast<uint64_t>(message.size()),
						false,
					},
				});
			}
			return ApplyStatus::Malformed;
		}

		ApplyStatus result = ApplyStatus::Malformed;
		uint64_t tick = 0;
		uint64_t baseline = 0;
		bool tickAvailable = false;
		bool baselineAvailable = false;
		switch (read.Kind) {
		case MessageKind::Schemas:
			result = Apply(read.Schema);
			break;

		case MessageKind::SnapshotChunk:
			tick = read.Chunk.Tick;
			tickAvailable = true;
			result = Apply(store, read.Chunk);
			break;

		case MessageKind::Delta:
			tick = read.Delta.Tick;
			baseline = read.Delta.Baseline;
			tickAvailable = true;
			baselineAvailable = true;
			result = Apply(store, read.Delta);
			break;

		case MessageKind::Structure:
			tick = read.Structure.Tick;
			tickAvailable = true;
			result = Apply(store, read.Structure);
			break;

		case MessageKind::GroupSignatures:
			tick = read.Signatures.Tick;
			tickAvailable = true;
			result = Check(store, read.Signatures);
			break;

		case MessageKind::Input:
		case MessageKind::Applied:
		case MessageKind::Identify:
		case MessageKind::Disputed:
		// **`User` is refused here rather than ignored.** Its payload is opaque
		// to this module by design - see `MessageKind::User` - so whoever owns
		// the link peels one off before this point. One arriving here means the
		// caller did not, which is a routing mistake worth counting rather than
		// a message to drop quietly.
		case MessageKind::User:
			Stats_.Malformed++;
			result = ApplyStatus::Malformed;
			break;
		}

		// The authority's tick, for `os.time()` and `GetServerTimeNow` on this
		// replica: see `world::AuthorityTick`.
		const bool carriesState = read.Kind == MessageKind::SnapshotChunk ||
								  read.Kind == MessageKind::Delta || read.Kind == MessageKind::Structure;
		if (result == ApplyStatus::Ok && tickAvailable && carriesState) {
			static const bool registered = (world::RegisterWallClockTypes(), true);
			(void)registered;
			store.SetResource(world::AuthorityTick{tick, store.Time().Elapsed});
		}

		if (Observations != nullptr) {
			const ExchangeIdentity identity{
				.World = ObservationWorld,
				.Authority = ObservationAuthority,
				.Client = ObservationClient,
				.Baseline = baseline,
				.Tick = tick,
				.Round = ObservationRound,
				.BaselineAvailable = baselineAvailable,
				.TickAvailable = tickAvailable,
			};
			if (result == ApplyStatus::Ok) {
				Observations->Record({
					ReplicationHook::ReplicaApplied,
					ReplicaAppliedObservation{
						identity, read.Kind, result, static_cast<uint64_t>(message.size())
					},
				});
			} else {
				Observations->Record({
					ReplicationHook::ReplicaRejected,
					ReplicaRejectedObservation{
						identity,
						read.Kind,
						result,
						static_cast<uint64_t>(message.size()),
						true,
					},
				});
			}
		}
		return result;
	}

	std::vector<std::byte> Replica::Acknowledge() const {
		if (!Joined_) {
			return {};
		}

		core::ByteWriter writer;
		WriteMessage(
			writer,
			replication::Applied{
				Applied_, ConsumedInput_, AppliedRevision_, AcceptPoses_ ? LANE_POSES : uint8_t{0}
			}
		);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	std::vector<std::byte> Replica::Dispute() {
		if (Disputing_.Groups.empty()) {
			return {};
		}

		core::ByteWriter writer;
		WriteMessage(writer, Disputing_);
		Disputing_ = replication::Disputed{};
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}
}

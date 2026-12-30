#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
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
#include <cstddef>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace engine::replication {

	namespace {
		// What this process says about its own mirror, which no authority sends.
		//
		// `world.Replica` is why a script here may not post to a bus, and an
		// outbox is what this process posts on a world's behalf. A server that
		// could write either would speak to the client's other worlds as the
		// client.
		bool BelongsToTheReceiver(core::Name resource) {
			const std::string_view name = resource.Text();
			return name == "world.Replica" || name == "world.Outbox" || name == "world.Inbox" ||
				   name == "world.BusBudget";
		}
	}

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
			Publications_++;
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
			Counting.Settled = delta.Settled;
			Counting.Structures = delta.Structures;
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
			Received.Clear();
			Outstanding = chunk.TotalBytes;
			SnapshotTick = chunk.Tick;
			SnapshotRevision = revision;
			SnapshotStructures_ = chunk.Structures;
			Stage = chunk.Stage;
			Assembling = true;
		}

		const size_t end = static_cast<size_t>(chunk.Offset) + chunk.Bytes.size();
		if (end > Snapshot.size()) {
			return ApplyStatus::BadChunk;
		}

		Outstanding -= Received.Mark(chunk.Offset, end);
		std::ranges::copy(chunk.Bytes, Snapshot.begin() + chunk.Offset);

		if (Outstanding > 0) {
			return ApplyStatus::Ok;
		}

		// **The preface merges and the world sweeps, and swapping them is the
		// bug.** A preface is a slice of a world, so applying it authoritatively
		// would destroy everything it does not mention - which on a re-snapshot
		// is the entire world the client already holds, wiped a moment before
		// being sent it again.
		FollowOrigin(store, chunk.Origin);
		const bool preface = Stage != SnapshotStage::World;
		std::vector<core::Name> resources;

		std::vector<std::byte> world;
		const bool unpacked = UnpackSnapshot(Snapshot, world);
		core::ByteReader reader(world);
		if (!unpacked || !store.Apply(
							 reader,
							 preface ? ecs::ApplyMode::Overlay : ecs::ApplyMode::Authoritative,
							 ecs::ApplyClock::PreserveLocal,
							 [&](ecs::ComponentId id) {
								 const core::Name component = ecs::Components::Describe(id).Name;
								 if (BelongsToTheReceiver(component) ||
									 ResourceTick(component) > SnapshotRevision)
									 return false;
								 resources.push_back(component);
								 return true;
							 }
						 )) {
			// Apply through the store's scratch path to avoid partial state.
			ENGINE_ERROR("replication: the joining snapshot could not be restored.");
			Assembling = false;
			Snapshot.clear();
			Received.Clear();
			return ApplyStatus::BadSnapshot;
		}
		for (const auto component : resources)
			RememberResource(component, SnapshotRevision);

		Assembling = false;
		Snapshot.clear();
		Snapshot.shrink_to_fit();
		Received.Clear();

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
			TakeRows(world);
			// Its rows may hold the node somebody waits for.
			LinkWaiting(store);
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
		Waiting_.clear();
		ArrivingMoved_ = true;
		Stats_.Waiting = 0;

		// What was said before it was taken is in it, though it may still come.
		Structures_ = SnapshotStructures_;
		WorldRevision_ = SnapshotRevision;
		Promises_.clear();
		Settled_ = std::max(Settled_, SnapshotRevision);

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

	void Replica::FollowOrigin(ecs::Store &store, const MessageOrigin &arriving) {
		world::WorldOrigin held = world::WorldOriginOf(store);
		const bool home = arriving.Steps == std::array<int64_t, 3>{};
		if (arriving.Steps == held.Steps && (home || arriving.Step == held.Step)) return;

		static const bool registered = (world::RegisterWorldOriginTypes(), true);
		(void)registered;
		const auto moveTo = [&store](const std::array<int64_t, 3> &target) {
			world::WorldOrigin now = world::WorldOriginOf(store);
			std::array<int64_t, 3> steps{};
			for (size_t axis = 0; axis < 3; axis++)
				steps[axis] = target[axis] - now.Steps[axis];
			if (world::ShiftWorldOrigin(store, steps)) return;
			// Farther than one shift goes. What this world holds is past any
			// use there, and the authority sends what it holds again.
			now.Steps = target;
			store.SetResource(now);
		};
		// Steps of another size are counted from zero.
		if (!home && arriving.Step != held.Step) {
			moveTo({});
			held = world::WorldOriginOf(store);
			held.Step = arriving.Step;
			held.RebaseDistance = 0.0f;
			store.SetResource(held);
		}
		moveTo(arriving.Steps);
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
		if (delta.Settled > revision) return ApplyStatus::Malformed;

		// **The write itself is shared with the inbound direction**, which is
		// what `Submission.hpp` is for: a delta going up the wire is the same
		// bytes as one coming down, and the only difference is whether the
		// sender was allowed to say it. Authority entity values are accepted;
		// resource values must also respect the reliable channel's accepted tick.
		ENGINE_DELTA("replication.replica.values.apply");
		bool posesWhole = true;
		if (!ExpandPoses(delta, revision, posesWhole)) {
			Stats_.Malformed++;
			return ApplyStatus::Malformed;
		}

		// Before the rows, so one that was sent again agrees and one that was
		// not is still right.
		FollowOrigin(store, delta.Origin);

		std::vector<core::Name> resources;
		const WriteOutcome outcome = WriteComponents(store, delta, {}, [&](core::Name component) {
			if (BelongsToTheReceiver(component) || ResourceTick(component) > revision) return false;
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

		TakeParents(outcome);
		const bool relink = !outcome.Deferred.empty() || !outcome.Linked.empty();

		const bool complete = Count(delta, whole);

		Stats_.Deltas++;
		for (const auto &component : delta.Components)
			Stats_.Rows += component.Entities.size();

		TakeRows(delta);

		// **Straight after the write and before anything can draw.** The rows
		// this delta carried may have put an arriving entity into the tree; the
		// hold takes it back out until the rest of its tick is here.
		if (!Arriving_.empty()) {
			HoldArrivals(store);

			// The bound. An entity held past `HOLD_PUBLICATIONS` is shown
			// wherever it has got to, because content that is simply missing is
			// worse than content that arrived in two steps.
			std::vector<Arrival> overdue;
			std::erase_if(Arriving_, [&](const Arrival &arriving) {
				// Nothing of it has come, so there is nothing to show early.
				if (arriving.Owed > 0 && arriving.Rows.empty()) return false;
				if (Publications_ - arriving.Since < HOLD_PUBLICATIONS) return false;
				overdue.push_back(arriving);
				ArrivingMoved_ = true;
				return true;
			});

			for (const Arrival &arriving : overdue) {
				if (arriving.Parent != ecs::NULL_ENTITY &&
					!store.SetParent(arriving.Entity, arriving.Parent)) {
					WaitForParent(arriving.Entity, arriving.Parent);
				}
			}
		}
		if (relink) LinkWaiting(store);

		if (!whole) {
			Stats_.Partial++;
		}
		if (!whole || !complete) {
			return ApplyStatus::Ok;
		}

		// **The tick is whole: everything the sender emitted for it is applied.**
		// The parents go back on for every arrival whose rows are all here. One
		// the budget left rows of for a later tick stays held.
		Promise(Counting.Structures, Counting.Settled);
		Settle();
		ReleaseArrivals(store, true);

		Applied_ = delta.Tick;
		AppliedRevision_ = revision;
		ConsumedInput_ = Counting.ConsumedInput;
		return ApplyStatus::Ok;
	}

	void Replica::TakeRows(const replication::Delta &delta) {
		if (Arriving_.empty()) return;
		for (const ComponentDelta &component : delta.Components) {
			const auto take = [&](ecs::Entity entity) {
				const auto at = std::lower_bound(
					Arriving_.begin(), Arriving_.end(), entity.Id, [](const Arrival &arriving, uint64_t id) {
						return arriving.Entity.Id < id;
					}
				);
				if (at == Arriving_.end() || at->Entity != entity || at->Owed == 0) return;
				if (std::ranges::find(at->Rows, component.Component) != at->Rows.end()) return;
				at->Rows.push_back(component.Component);
				at->Since = Publications_;
			};
			std::ranges::for_each(component.Entities, take);
			std::ranges::for_each(component.Removed, take);
		}
	}

	void Replica::TakeRows(std::span<const std::byte> overlay) {
		if (Arriving_.empty()) return;
		// Read again into an empty store, because the live one cannot say which of
		// its rows came from here and which this client added itself.
		ecs::Store carried("replica.overlay");
		core::ByteReader reader(overlay);
		if (!carried.Apply(reader, ecs::ApplyMode::Overlay)) return;
		const auto *attributes = carried.Resource<ecs::AttributeTable>();
		for (Arrival &arriving : Arriving_) {
			const auto take = [&](core::Name row) {
				if (std::ranges::find(arriving.Rows, row) == arriving.Rows.end())
					arriving.Rows.push_back(row);
			};
			if (carried.Alive(arriving.Entity)) {
				arriving.Since = Publications_;
				for (const ecs::ComponentId id : carried.ComponentsOf(arriving.Entity))
					take(ecs::Components::Describe(id).Name);
			}
			if (attributes != nullptr &&
				attributes->Find(static_cast<uint32_t>(arriving.Entity.Id)) != nullptr)
				take(ecs::Components::Describe(ecs::Components::Of<ecs::AttributeTable>()).Name);
		}
	}

	void Replica::HoldArrivals(ecs::Store &store) {
		static thread_local std::vector<ecs::Entity> held;
		held.clear();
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
			held.push_back(arriving.Entity);
		}
		// Scripts hear of an arrival once, when it is put back for good.
		store.ForgetTreeChanges(held);
	}

	void Replica::Promise(uint32_t structures, uint64_t settled) {
		if (settled <= Settled_) return;
		if (!Promises_.empty() &&
			(Promises_.back().Structures == structures || Promises_.size() >= MAXIMUM_PROMISES)) {
			Promises_.back() = {structures, std::max(Promises_.back().Settled, settled)};
			return;
		}
		Promises_.push_back({structures, settled});
	}

	void Replica::Settle() {
		while (!Promises_.empty() && Promises_.front().Structures <= Structures_) {
			Settled_ = std::max(Settled_, Promises_.front().Settled);
			Promises_.pop_front();
		}
	}

	bool Replica::RoomToHold(size_t messages, size_t bytes) const {
		return Held_.size() + messages <= 2 * MAXIMUM_STAMPED_MESSAGES &&
			   Stats_.HeldBytes + bytes <= 2 * MAXIMUM_STAMPED_BYTES;
	}

	bool Replica::Await(replication::User &&message) {
		if (!RoomToHold(1, message.Bytes.size())) return false;
		Stats_.HeldBytes += message.Bytes.size();
		Held_.push_back({message.After, Publications_, std::move(message.Bytes)});
		Stats_.Held = Held_.size();
		Stats_.EverHeld++;
		return true;
	}

	std::vector<std::vector<std::byte>> Replica::TakeReady() {
		std::vector<std::vector<std::byte>> ready;
		while (!Held_.empty() && Held_.front().After <= Settled_) {
			Stats_.LongestHeld = std::max(Stats_.LongestHeld, Publications_ - Held_.front().Since);
			Stats_.HeldBytes -= Held_.front().Bytes.size();
			ready.push_back(std::move(Held_.front().Bytes));
			Held_.pop_front();
		}
		Stats_.Held = Held_.size();
		return ready;
	}

	std::vector<std::vector<std::byte>> Replica::TakeHeld() {
		std::vector<std::vector<std::byte>> held;
		held.reserve(Held_.size());
		for (HeldMessage &message : Held_)
			held.push_back(std::move(message.Bytes));
		Held_.clear();
		Stats_.Held = 0;
		Stats_.HeldBytes = 0;
		return held;
	}

	bool Replica::Resume(std::vector<std::vector<std::byte>> &&held) {
		size_t bytes = 0;
		for (const auto &message : held)
			bytes += message.size();
		if (!RoomToHold(held.size(), bytes)) return false;
		Stats_.HeldBytes += bytes;
		Stats_.EverHeld += held.size();
		// The first world there is settles its own publication, which is one or
		// more.
		for (size_t index = held.size(); index-- > 0;)
			Held_.push_front({1, Publications_, std::move(held[index])});
		Stats_.Held = Held_.size();
		return true;
	}

	bool Replica::Overdue() const {
		return !Held_.empty() && Publications_ - Held_.front().Since >= HELD_PUBLICATIONS;
	}

	void Replica::ShareArriving(ecs::Store &store) {
		if (!std::exchange(ArrivingMoved_, false)) return;
		const auto *marker = store.Resource<world::Replica>();
		if (marker == nullptr) return;
		std::vector<uint64_t> arriving;
		arriving.reserve(Arriving_.size() + Waiting_.size());
		for (const Arrival &each : Arriving_)
			arriving.push_back(each.Entity.Id);
		// Those are in order already.
		const auto waiting = static_cast<ptrdiff_t>(arriving.size());
		for (const auto &[child, parent] : Waiting_)
			arriving.push_back(child.Id);
		std::sort(arriving.begin() + waiting, arriving.end());
		std::inplace_merge(arriving.begin(), arriving.begin() + waiting, arriving.end());
		arriving.erase(std::unique(arriving.begin(), arriving.end()), arriving.end());
		if (marker->Arriving != arriving)
			store.ResourceMutable<world::Replica>()->Arriving = std::move(arriving);
	}

	void Replica::ReleaseArrivals(ecs::Store &store, bool whole) {
		const auto released = [this, whole](const Arrival &arriving) {
			return (whole && arriving.Whole()) || (arriving.Revision != 0 && arriving.Revision <= Settled_);
		};
		for (const Arrival &arriving : Arriving_) {
			if (!released(arriving)) continue;
			if (arriving.Parent == ecs::NULL_ENTITY) {
				// It never had one. A replicated root is an ordinary thing -
				// `Instance.new` with no parent is exactly this - and putting it
				// somewhere would be inventing a tree the server did not send.
				continue;
			}

			// The tick being whole does not put the parent in the tree: the
			// budget may have left the parent's own row for a later one.
			if (!store.SetParent(arriving.Entity, arriving.Parent)) {
				WaitForParent(arriving.Entity, arriving.Parent);
			}
		}
		if (std::erase_if(Arriving_, released) > 0) ArrivingMoved_ = true;
	}

	void Replica::TakeParents(const WriteOutcome &outcome) {
		if (outcome.Deferred.empty() && outcome.Linked.empty()) return;

		struct Named {
			ecs::Entity Child;
			ecs::Entity Parent;
			bool Held = false;
		};
		std::vector<Named> named;
		named.reserve(outcome.Deferred.size() + outcome.Linked.size());
		for (const DeferredParent &deferred : outcome.Deferred)
			named.push_back({deferred.Child, deferred.Parent});
		for (const ecs::Entity child : outcome.Linked)
			named.push_back({child, ecs::NULL_ENTITY});
		std::sort(named.begin(), named.end(), [](const Named &left, const Named &right) {
			return left.Child.Id < right.Child.Id;
		});
		const auto find = [&named](ecs::Entity child) -> Named * {
			const auto at =
				std::lower_bound(named.begin(), named.end(), child.Id, [](const Named &one, uint64_t id) {
					return one.Child.Id < id;
				});
			return at != named.end() && at->Child == child ? &*at : nullptr;
		};

		if (std::erase_if(Waiting_, [&find](const auto &waiting) { return find(waiting.first) != nullptr; }) >
			0)
			ArrivingMoved_ = true;
		// A linked arrival forgets the parent it was held for, so that
		// `HoldArrivals` takes the new one from the tree.
		for (Arrival &arriving : Arriving_) {
			if (Named *one = find(arriving.Entity)) {
				arriving.Parent = one->Parent;
				one->Held = true;
			}
		}
		for (const Named &one : named) {
			if (!one.Held && one.Parent != ecs::NULL_ENTITY) WaitForParent(one.Child, one.Parent);
		}
		Stats_.Waiting = Waiting_.size();
	}

	void Replica::WaitForParent(ecs::Entity child, ecs::Entity parent) {
		if (Waiting_.size() >= MAXIMUM_DEFERRED) {
			Stats_.Orphaned++;
			return;
		}
		Waiting_.emplace_back(child, parent);
		ArrivingMoved_ = true;
		Stats_.Waiting = Waiting_.size();
	}

	void Replica::LinkWaiting(ecs::Store &store) {
		if (std::erase_if(Waiting_, [&store](const auto &waiting) {
				return !store.Alive(waiting.first) || store.SetParent(waiting.first, waiting.second);
			}) > 0)
			ArrivingMoved_ = true;
		Stats_.Waiting = Waiting_.size();
	}

	ApplyStatus Replica::Apply(ecs::Store &store, const replication::Structure &structure) {
		ENGINE_PROFILE_CAT("replica.structure", core::ProfileCategory::Network);

		if (!Joined_) {
			Stats_.Stale++;
			return ApplyStatus::Stale;
		}
		// Sent before the copy of the world this replica has, and in it.
		if (structure.Revision != 0 && structure.Revision <= WorldRevision_) {
			Stats_.Stale++;
			return ApplyStatus::Stale;
		}
		ENGINE_DELTA("replication.replica.structure.apply");
		if (!structure.Created.empty() && !structure.Destroyed.empty()) {
			const std::unordered_set<ecs::Entity> created(structure.Created.begin(), structure.Created.end());
			if (std::ranges::any_of(structure.Destroyed, [&](ecs::Entity entity) {
					return created.contains(entity);
				}))
				return ApplyStatus::Malformed;
		}

		// Before anything is destroyed for a message that is refused whole.
		if (!store.CanCreateAt(structure.Created)) return ApplyStatus::Malformed;

		// A replacement can reuse the index of a destroyed child in this message.
		// Unlink the old generation before adopting the new directory entry.
		for (const ecs::Entity entity : structure.Destroyed) {
			store.SetParent(entity, ecs::NULL_ENTITY);
			store.Destroy(entity);
		}
		// Nothing to give a parent back to. Left in the list it would be a
		// `SetParent` on a dead handle every time a tick completed. One pass over
		// the held arrivals rather than one per destroyed row.
		if (!structure.Destroyed.empty() && (!Arriving_.empty() || !Waiting_.empty())) {
			static thread_local std::vector<uint64_t> gone;
			gone.clear();
			for (const ecs::Entity entity : structure.Destroyed)
				gone.push_back(entity.Id);
			std::sort(gone.begin(), gone.end());
			const auto isGone = [](ecs::Entity entity) {
				return std::binary_search(gone.begin(), gone.end(), entity.Id);
			};
			std::erase_if(Arriving_, [&isGone](const Arrival &arriving) { return isGone(arriving.Entity); });
			std::erase_if(Waiting_, [&isGone](const auto &waiting) {
				return isGone(waiting.first) || isGone(waiting.second);
			});
		}
		// What an earlier life of a returning entity waited for is not this one's.
		if (!structure.Created.empty() && !Waiting_.empty()) {
			const std::unordered_set<ecs::Entity> created(structure.Created.begin(), structure.Created.end());
			std::erase_if(Waiting_, [&created](const auto &waiting) {
				return created.contains(waiting.first);
			});
		}
		Stats_.Waiting = Waiting_.size();
		if (!structure.Created.empty() && !Arriving_.empty()) {
			const std::unordered_set<ecs::Entity> created(structure.Created.begin(), structure.Created.end());
			std::erase_if(Arriving_, [&created](const Arrival &arriving) {
				return created.contains(arriving.Entity);
			});
		}
		// One poll can drain a forget and a later reappearance. The newest
		// structure says this row is visible again. Discard its old row before
		// creating the new arrival, or a component removed while it was hidden
		// would survive because the reappearance only carries what exists now.
		for (const ecs::Entity entity : structure.Created)
			if (std::erase(Forgotten_, entity) > 0) store.Destroy(entity);
		// All at once: one at a time, each index a churning world reuses
		// rebuilt the directory's free list over every index it ever issued.
		store.CreateAt(structure.Created);
		for (size_t at = 0; at < structure.Created.size(); at++) {
			const ecs::Entity entity = structure.Created[at];
			// **Recorded before a single component of it has arrived.** The
			// hold is what stops a half-built entity being drawn - see
			// `HoldArrivals` - and the moment to start holding is the moment the
			// entity exists, because the delta that parents it may be the very
			// next message.
			Arriving_.push_back(
				Arrival{
					.Entity = entity,
					.Since = Publications_,
					.Owed =
						structure.Owed.empty() ? uint8_t{0} : std::to_integer<uint8_t>(structure.Owed[at]),
					.Revision = structure.Revision,
				}
			);
		}
		if (!structure.Created.empty()) {
			std::sort(Arriving_.begin(), Arriving_.end(), [](const Arrival &left, const Arrival &right) {
				return left.Entity.Id < right.Entity.Id;
			});
		}
		Forgotten_.insert(Forgotten_.end(), structure.Forgotten.begin(), structure.Forgotten.end());
		if (!structure.Created.empty() || !structure.Destroyed.empty()) ArrivingMoved_ = true;

		// A tick that was only short of this message is met by it.
		Structures_++;
		const uint64_t before = Settled_;
		Settle();
		if (Settled_ != before) ReleaseArrivals(store, false);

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

		static const bool clocksRegistered = (world::RegisterWallClockTypes(), true);
		(void)clocksRegistered;
		// **A world stamps a `ServerClock` of its own when it is made**, before anybody
		// says it is a replica. Read as the server's, it would start this replica's time
		// as far off as the two worlds are apart in age, and a clock is only drawn back.
		static const core::Name serverClock("world.ServerClock");
		if (!Joined_ && ResourceTick(serverClock) == 0) store.RemoveResource<world::ServerClock>();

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
		case MessageKind::InputsAgain:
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
		if (result == ApplyStatus::Ok && tickAvailable && carriesState) world::HearAuthorityTick(store, tick);
		if (carriesState) ShareArriving(store);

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
				Applied_,
				ConsumedInput_,
				AppliedRevision_,
				AcceptPoses_ ? LANE_POSES : uint8_t{0},
				Settled_,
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

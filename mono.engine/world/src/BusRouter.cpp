#include "BusRouter.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace engine::world {

	World *WorldDirectory::Reach(WorldId id) const {
		if (!id.IsValid() || id.Index >= Registry.size()) {
			return nullptr;
		}
		return Registry[id.Index].get();
	}

	WorldId WorldDirectory::Find(core::Name name) const {
		for (size_t index = 0; index < Registry.size(); index++) {
			if (Registry[index] != nullptr && Registry[index]->Name() == name) {
				return WorldId{static_cast<uint32_t>(index)};
			}
		}
		return WorldId{};
	}

	core::Name WorldDirectory::HostOf(WorldId id) const {
		if (Reach(id) == nullptr || id.Index >= Hosts.size()) {
			return {};
		}
		return Hosts[id.Index];
	}

	namespace {
		// How many topics one world may listen to. A topic costs one request to
		// name and stays in the table and in every snapshot until it is let go.
		// Above the 256 channels because a game names one topic per player or per
		// match, and a publish is fanned out rather than queued.
		constexpr uint32_t TOPICS_PER_WORLD = 4096;

		// Which of two envelopes the barrier applies first.
		//
		// **`(From.Text(), Sequence)`, and the text half is rule 4 rather than a
		// preference.** `Name::Id()` is handed out in interning order, so it
		// depends on which world was named first *in this process* - a universe
		// restored from a snapshot interns in file order where the run that wrote
		// it interned in creation order, and the same two envelopes then apply in
		// the opposite order. That is a replay diverging from its recording
		// through the one mechanism meant to prevent it.
		//
		// `SortedKeys` below already argues exactly this for the snapshot codec.
		// The barrier's sort is the same rule and had the same bug: it compared
		// ids until v0.17.
		//
		// The comparison costs a string compare where it used to cost an integer
		// one, over a range that is already nearly sorted - each world's outbox is
		// ordered by construction, so this is a merge of sorted runs.
		bool Earlier(const std::pair<World *, Envelope> &left, const std::pair<World *, Envelope> &right) {
			if (left.second.From != right.second.From) {
				return left.second.From.Text() < right.second.From.Text();
			}
			return left.second.Sequence < right.second.Sequence;
		}
	}

	bool BusRouter::Deliver(WorldId id, Delivery delivery) {
		if (!id.IsValid() || id.Index >= Fanout.size()) {
			return false;
		}
		Fanout[id.Index].push_back(std::move(delivery));
		return true;
	}

	void BusRouter::RemoveWorld(WorldId id, core::Name name) {
		if (!id.IsValid()) return;
		DiscardPendingDeliveries(id);
		Backends.Messaging.CloseAll(id.Index);
		Backends.Channels.CloseAll(id.Index);
		if (id.Index < Fanout.size()) Fanout[id.Index].clear();
		if (id.Index < ChannelQueued.size()) ChannelQueued[id.Index] = 0;
		if (id.Index < DeliveredAt.size()) DeliveredAt[id.Index] = 0;
		if (name.IsValid()) {
			// Accepted requests belong to the retiring sender, not a replacement
			// later given its name. Already-applied mail to live worlds survives.
			std::erase_if(Ingested, [&](const Envelope &message) { return message.From == name; });
			std::erase_if(Injected, [&](const Envelope &message) { return message.From == name; });
			std::erase_if(Outgoing, [&](const RemoteDelivery &delivery) { return delivery.World == name; });
		}
	}

	void BusRouter::DiscardPendingDeliveries(WorldId id) {
		std::erase_if(PendingDeliveries, [&](const auto &pending) {
			if (pending.World != id) return false;
			PendingDeliveryBytes -= pending.EncodedBytes;
			return true;
		});
		if (id.Index < PendingDeliveryCounts.size()) PendingDeliveryCounts[id.Index] = 0;
	}

	bool BusRouter::QueueDelivery(
		WorldId id,
		const Delivery &delivery,
		const WorldDirectory &directory,
		const UniverseSettings &settings
	) {
		if (directory.Reach(id) == nullptr || PendingDeliveries.size() == MAXIMUM_PENDING_DELIVERIES)
			return false;
		PendingDeliveryCounts.resize(directory.Registry.size());
		if (PendingDeliveryCounts[id.Index] >= settings.ChannelQueueLimit) return false;
		if (delivery.Payload.size() > MAXIMUM_PENDING_DELIVERY_BYTES - PendingDeliveryBytes) return false;
		core::ByteWriter encoded;
		WriteDelivery(encoded, delivery);
		if (encoded.Size() > MAXIMUM_PENDING_DELIVERY_BYTES - PendingDeliveryBytes) return false;
		ENGINE_HEAP_SCOPE("world queued delivery");
		PendingDeliveries.push_back({id, delivery, encoded.Size()});
		core::Metrics::Count("world.delivery.staged.messages", 1);
		core::Metrics::Count("world.delivery.staged.bytes", encoded.Size());
		PendingDeliveryBytes += encoded.Size();
		PendingDeliveryCounts[id.Index]++;
		return true;
	}

	void BusRouter::ApplyEnvelope(
		World &sender,
		const Envelope &envelope,
		const WorldDirectory &directory,
		const UniverseSettings &settings
	) {
		const uint32_t key = envelope.Key.Id();

		// The reply this operation produces, if it asked for one. Built here
		// and posted at the end, so every path fills the same record.
		Delivery reply;
		reply.Bus = envelope.Bus;
		reply.Key = envelope.Key;
		reply.Reply = envelope.Reply;
		reply.Status = BusStatus::Ok;

		if (!envelope.Key.IsValid()) {
			// A record with no name cannot be written to a store image, and one
			// would stop the whole store from being saved.
			reply.Status = BusStatus::Unsupported;
			if (envelope.Reply.Expected()) {
				Deliver(sender.Id(), std::move(reply));
			}
			return;
		}

		switch (envelope.Bus) {
		case BusKind::Messaging: {
			const auto &topics = Backends.Messaging.Open;

			if (envelope.Operation == BusOperation::Subscribe) {
				if (!Backends.Messaging.OpenFor(key, sender.Id().Index, TOPICS_PER_WORLD)) {
					ENGINE_WARN(
						"world '{}' holds {} topics and asked for '{}', which is refused.",
						sender.Name().Text(),
						TOPICS_PER_WORLD,
						envelope.Key.Text()
					);
				}
				break;
			}
			if (envelope.Operation == BusOperation::Unsubscribe) {
				Backends.Messaging.CloseFor(key, sender.Id().Index);
				break;
			}
			if (envelope.Operation != BusOperation::Publish) {
				reply.Status = BusStatus::Unsupported;
				break;
			}

			const auto found = topics.find(key);
			if (found == topics.end()) {
				// A publish with no subscribers is a quiet afternoon, not
				// an error.
				break;
			}

			for (const uint32_t listener : found->second) {
				if (listener == sender.Id().Index) {
					// Not delivered back to the publisher. A world that had
					// to filter its own messages out of its own inbox would
					// get it wrong exactly once.
					continue;
				}

				Delivery message;
				message.Bus = BusKind::Messaging;
				message.Key = envelope.Key;
				message.From = sender.Name();
				message.Payload = envelope.Payload;
				Deliver(WorldId{listener}, std::move(message));
			}
			break;
		}

		case BusKind::MemoryStore: {
			const auto &values = Backends.Memory.Values;

			switch (envelope.Operation) {
			case BusOperation::Get: {
				const auto found = values.find(key);
				if (found == values.end()) {
					reply.Status = BusStatus::NotFound;
				} else {
					reply.Payload = found->second;
				}
				break;
			}
			case BusOperation::Set:
				if (!Backends.Memory.Set(key, envelope.Payload)) {
					reply.Status = BusStatus::Overflow;
				}
				break;
			case BusOperation::Remove:
				if (!Backends.Memory.Remove(key)) {
					reply.Status = BusStatus::NotFound;
				}
				break;
			case BusOperation::Push:
				if (!Backends.Memory.Push(key, envelope.Payload)) {
					reply.Status = BusStatus::Overflow;
				}
				break;
			case BusOperation::Pop:
				// One at a time, in barrier order. Several worlds popping the
				// same queue each get a different entry because the barrier
				// applies them one after another rather than concurrently.
				if (!Backends.Memory.Pop(key, reply.Payload)) {
					reply.Status = BusStatus::NotFound;
				}
				break;
			default:
				reply.Status = BusStatus::Unsupported;
				break;
			}
			break;
		}

		case BusKind::DataStore: {
			const auto &records = Backends.Data.Records;
			const auto write = [&] {
				reply.Version = Backends.Data.Set(key, envelope.Payload);
				if (reply.Version == 0) {
					reply.Status = BusStatus::Overflow;
				}
			};

			switch (envelope.Operation) {
			case BusOperation::Get: {
				const auto found = records.find(key);
				if (found == records.end()) {
					reply.Status = BusStatus::NotFound;
				} else {
					reply.Payload = found->second.Value;
					reply.Version = found->second.Version;
				}
				break;
			}
			case BusOperation::Set:
				write();
				break;
			case BusOperation::Update: {
				const auto found = records.find(key);
				const uint64_t current = found == records.end() ? 0 : found->second.Version;

				if (current != envelope.Version) {
					// The value moved between the caller's read and its
					// write. Refused rather than overwritten, because
					// two worlds updating one player's inventory must
					// not silently lose one of the writes.
					reply.Status = BusStatus::Conflict;
					reply.Version = current;
					if (found != records.end()) {
						reply.Payload = found->second.Value;
					}
					break;
				}

				write();
				break;
			}
			case BusOperation::Remove:
				if (!Backends.Data.Remove(key)) {
					reply.Status = BusStatus::NotFound;
				}
				break;
			default:
				reply.Status = BusStatus::Unsupported;
				break;
			}
			break;
		}

		case BusKind::Teleport: {
			if (envelope.Operation != BusOperation::Send) {
				reply.Status = BusStatus::Unsupported;
				break;
			}

			const WorldId destination = directory.Find(envelope.Key);
			if (!destination.IsValid()) {
				reply.Status = BusStatus::NoSuchWorld;
				break;
			}

			// The payload crosses, not an entity. The destination rebuilds
			// the player from its own class definitions, which is what
			// keeps two worlds from having to agree on class versions.
			Delivery arrival;
			arrival.Bus = BusKind::Teleport;
			arrival.Key = sender.Name();
			arrival.From = sender.Name();
			arrival.Payload = envelope.Payload;
			Deliver(destination, std::move(arrival));
			break;
		}

		case BusKind::Channel: {
			auto &channels = Backends.Channels;
			auto &open = channels.Open;

			// **Opening a channel is `Subscribe` one bus along**, which is
			// `BusOperation`'s argument: the act is the same one and the kind is
			// what tells them apart. What differs from `Messaging` is who the
			// list is for - a topic's subscribers are fanned out to, and a
			// channel's are *checked* before one addressed delivery is made.
			if (envelope.Operation == BusOperation::Subscribe) {
				// **The one refusal on this bus a world earns for itself, and it
				// is refused *here* because here is the only place that knows.** A
				// world's own store cannot count its channels without holding a
				// second copy of the router's table, and the copy would drift the
				// first time an open was refused. So the authority rations it at
				// the barrier and the world is told by reply, which is why
				// `Postbox::OpenChannel` hands back a ticket where `CloseChannel`
				// beside it hands back a boolean.
				//
				// Named in the log as well, because the one caller that cannot
				// read the reply is a script: `CrossWorldService:OpenChannel`
				// returns the channel's signal on the spot, so the verdict a
				// barrier later has nowhere to be returned to.
				if (!channels.OpenFor(key, sender.Id().Index, settings.ChannelsPerWorld)) {
					ENGINE_WARN(
						"world '{}' holds {} channels and asked for '{}'. See "
						"UniverseSettings::ChannelsPerWorld.",
						sender.Name().Text(),
						settings.ChannelsPerWorld,
						envelope.Key.Text()
					);
					reply.Status = BusStatus::TooManyChannels;
				}
				break;
			}
			if (envelope.Operation == BusOperation::Unsubscribe) {
				channels.CloseFor(key, sender.Id().Index);
				break;
			}
			if (envelope.Operation != BusOperation::Send) {
				reply.Status = BusStatus::Unsupported;
				break;
			}

			// **Four refusals, and each is a different thing to go and fix.**
			// `Bus.hpp`'s table is the contract; this is where it is enforced,
			// and the order matters - a closed channel on a world that is not
			// there should name the world, because that is the first thing wrong.
			const WorldId destination = directory.Find(envelope.Target);
			if (!destination.IsValid()) {
				// **Named rather than silent.** A publish with no subscribers is
				// a quiet afternoon; a message addressed to a world that is not
				// running is a sender holding a name nothing answers to, and it
				// wants to know. `MessagingService` cannot tell the difference
				// and this can, which is half the reason to have it.
				reply.Status = BusStatus::NoSuchWorld;
				break;
			}

			if (directory.Reach(destination)->State() == WorldState::Faulted) {
				// The supervisor is about to restore it from its snapshot, which
				// takes its inbox with it - so this would be accepted and then
				// thrown away. A **suspended** world is deliberately not refused:
				// its inbox is what wakes it, which is
				// `LifecycleInputs::InboxWaiting`.
				reply.Status = BusStatus::WorldNotReady;
				break;
			}

			const auto listening = open.find(key);
			if (listening == open.end() || !listening->second.contains(destination.Index)) {
				// **The channel half of the address, refused by name.** Without
				// this a send to a channel nobody opened would be delivered and
				// then dropped by whatever was listening for something else,
				// which is the v0.15 shape this replaces.
				reply.Status = BusStatus::NoSuchChannel;
				break;
			}

			if (ChannelQueued[destination.Index] >= settings.ChannelQueueLimit) {
				// **The bound made visible.** `UniverseSettings::
				// ChannelQueueLimit` carries the argument; what matters here is
				// that the sender is told, because it is the only party that can
				// slow down.
				reply.Status = BusStatus::Overflow;
				break;
			}

			Delivery arrival;
			arrival.Bus = BusKind::Channel;

			// **`Key` is the channel and `From` is the sender**, which is
			// `Messaging`'s shape. v0.15 put the sender in both because there was
			// no channel to name.
			arrival.Key = envelope.Key;
			arrival.From = sender.Name();
			arrival.Payload = envelope.Payload;

			if (Deliver(destination, std::move(arrival))) {
				ChannelQueued[destination.Index]++;
			}
			break;
		}
		}

		if (envelope.Reply.Expected()) {
			Deliver(sender.Id(), std::move(reply));
		}
	}

	BarrierCounts BusRouter::Route(const WorldDirectory &directory, const UniverseSettings &settings) {
		ENGINE_PROFILE_CAT("world bus route", engine::core::ProfileCategory::Simulation);
		// Resized and cleared, never reassigned. `assign(N, {})` destroys every
		// per-world vector and default-constructs a replacement, which throws
		// away the capacity each world built up - once per world per tick,
		// forever. Clearing keeps the buffer, which is this version's standing
		// discipline: preallocate and reuse by default.
		Fanout.resize(directory.Registry.size());
		DeliveredAt.resize(directory.Registry.size(), 0);
		for (std::vector<Delivery> &pending : Fanout) {
			pending.clear();
		}

		// Reset with the fanout, which is what makes `ChannelQueueLimit` a
		// per-barrier bound rather than a lifetime one.
		ChannelQueued.assign(directory.Registry.size(), 0);
		for (auto &pending : PendingDeliveries) {
			if (directory.Reach(pending.World) == nullptr) continue;
			if (pending.Message.Bus == BusKind::Channel && !pending.Message.Reply.Expected())
				ChannelQueued[pending.World.Index]++;
			Deliver(pending.World, std::move(pending.Message));
		}
		PendingDeliveries.clear();
		std::fill(PendingDeliveryCounts.begin(), PendingDeliveryCounts.end(), 0);
		PendingDeliveryBytes = 0;

		// Every pending envelope from every world, stamped with its sender and
		// sorted by `(From.Text(), Sequence)` - see `Earlier`.
		//
		// The sort is what makes this deterministic: two worlds publishing in
		// the same tick would otherwise be applied in whatever order the world
		// list happened to be walked in, and a replay would diverge. Each
		// world's outbox is already ordered by construction, so this is a merge
		// of sorted runs rather than a general sort - and `std::stable_sort`
		// over a nearly-sorted range is close to linear.
		std::vector<std::pair<World *, Envelope>> traffic;

		BarrierCounts counts;

		if (Replaying) {
			// A replayed world re-derives the same requests it made the first
			// time, so its outbox is discarded rather than merged - applying
			// both copies would double every operation.
			{
				ENGINE_PROFILE_CAT("world bus collect", engine::core::ProfileCategory::Simulation);
				size_t pending = 0;
				for (const Envelope &envelope : Injected) {
					if (directory.Reach(directory.Find(envelope.From)) != nullptr) ++pending;
				}
				traffic.reserve(pending);
				for (const auto &world : directory.Registry) {
					if (world == nullptr) {
						continue;
					}
					world->Storage().BindToCallingThread();
					if (Outbox *outbox = world->Storage().ResourceMutable<Outbox>(); outbox != nullptr) {
						outbox->Pending.clear();
					}
				}

				for (const Envelope &envelope : Injected) {
					World *world = directory.Reach(directory.Find(envelope.From));
					if (world != nullptr) {
						traffic.emplace_back(world, envelope);
					}
				}
				Injected.clear();
			}

			// Already in the order it was applied, so no sort: re-sorting a
			// recording would be trusting this build's comparator over what
			// actually happened.
			{
				ENGINE_PROFILE_CAT("world bus apply", engine::core::ProfileCategory::Simulation);
				Applied.clear();
				for (const auto &[sender, envelope] : traffic) {
					ApplyEnvelope(*sender, envelope, directory, settings);
					Applied.push_back(envelope);
				}
			}
			counts.BusOperations = traffic.size();

			counts.Deliveries = DeliverInboxes(directory, settings);
			return counts;
		}

		{
			ENGINE_PROFILE_CAT("world bus collect", engine::core::ProfileCategory::Simulation);
			// Count without draining so one allocation covers all accepted traffic.
			size_t pending = 0;
			const auto count = [&](size_t requests) {
				if (requests > traffic.max_size() - pending)
					throw std::length_error("bus traffic exceeds vector capacity");
				pending += requests;
			};
			for (size_t index = 0; index < directory.Registry.size(); ++index) {
				const auto &world = directory.Registry[index];
				if (world == nullptr || (index < directory.Hosts.size() && directory.Hosts[index].IsValid()))
					continue;
				world->Storage().BindToCallingThread();
				if (const Outbox *outbox = world->Storage().ResourceMutable<Outbox>(); outbox != nullptr)
					count(outbox->Pending.size());
			}
			if (!settings.Federated) {
				for (const Envelope &envelope : Ingested) {
					if (directory.Reach(directory.Find(envelope.From)) != nullptr) count(1);
				}
			}
			traffic.reserve(pending);
			for (size_t index = 0; index < directory.Registry.size(); index++) {
				const auto &world = directory.Registry[index];
				if (world == nullptr) {
					continue;
				}
				if (index < directory.Hosts.size() && directory.Hosts[index].IsValid()) {
					// Its outbox is in another process. What it posted arrives
					// through `Ingest` instead.
					continue;
				}

				// Rebound first: the last thread to hold this store was a job
				// worker, and reading a resource from the driver without the
				// handoff is exactly what the affinity check aborts on.
				world->Storage().BindToCallingThread();

				Outbox *outbox = world->Storage().ResourceMutable<Outbox>();
				if (outbox == nullptr || outbox->Pending.empty()) {
					continue;
				}

				for (Envelope &envelope : outbox->Pending) {
					// Stamped by the driver rather than by the sender. A world does
					// not get to say who it is, and every ordering decision here
					// depends on that field.
					envelope.From = world->Name();
					traffic.emplace_back(world.get(), std::move(envelope));
				}
				outbox->Pending.clear();
			}
		}

		if (settings.Federated) {
			// The buses are somebody else's. Collected, stamped, ordered the
			// same way - and then handed up the link instead of applied,
			// because a host that answered its own DataStore read would be a
			// second source of truth for the same key.
			{
				if (!traffic.empty()) ENGINE_DELTA("world.bus.collect");
				ENGINE_PROFILE_CAT("world bus order", engine::core::ProfileCategory::Simulation);
				std::stable_sort(traffic.begin(), traffic.end(), Earlier);
			}

			{
				ENGINE_PROFILE_CAT("world bus apply", engine::core::ProfileCategory::Simulation);
				Applied.clear();
				for (auto &[sender, envelope] : traffic) {
					Applied.push_back(std::move(envelope));
				}
			}
			counts.BusOperations = Applied.size();

			counts.Deliveries = DeliverInboxes(directory, settings);
			return counts;
		}

		// What hosts handed over, merged in as though those worlds were local.
		// Their `From` was checked against the host that sent it in `Ingest`, so
		// by here a remote envelope is exactly as trusted as a local one - which
		// is the point: one routing path, not two.
		{
			ENGINE_PROFILE_CAT("world bus collect", engine::core::ProfileCategory::Simulation);
			for (Envelope &envelope : Ingested) {
				World *sender = directory.Reach(directory.Find(envelope.From));
				if (sender != nullptr) {
					traffic.emplace_back(sender, std::move(envelope));
				}
			}
			Ingested.clear();
		}

		{
			if (!traffic.empty()) ENGINE_DELTA("world.bus.route");
			ENGINE_PROFILE_CAT("world bus order", engine::core::ProfileCategory::Simulation);
			std::stable_sort(traffic.begin(), traffic.end(), Earlier);
		}

		{
			ENGINE_PROFILE_CAT("world bus apply", engine::core::ProfileCategory::Simulation);
			Applied.clear();
			for (const auto &[sender, envelope] : traffic) {
				ApplyEnvelope(*sender, envelope, directory, settings);

				// Retained in applied order, which is what a recording records. A
				// replay that re-sorted would be trusting this build's comparator
				// over what actually happened.
				Applied.push_back(envelope);
			}
		}
		counts.BusOperations = traffic.size();

		counts.Deliveries = DeliverInboxes(directory, settings);
		return counts;
	}

	uint64_t BusRouter::DeliverInboxes(const WorldDirectory &directory, const UniverseSettings &settings) {
		ENGINE_PROFILE_CAT("world bus delivery", engine::core::ProfileCategory::Simulation);
		// Replacing rather than appending: a system that forgets to drain its
		// inbox misses messages, which is visible, rather than accumulating an
		// unbounded backlog, which is not.
		uint64_t delivered = 0;

		for (size_t index = 0; index < directory.Registry.size(); index++) {
			if (directory.Registry[index] == nullptr) {
				continue;
			}

			if (index < directory.Hosts.size() && directory.Hosts[index].IsValid()) {
				// A world that lives elsewhere has no inbox here. What the
				// barrier decided for it goes out to its host instead, and the
				// count is the same count - a delivery is a delivery whichever
				// process ends up holding it.
				delivered += Fanout[index].size();
				for (Delivery &delivery : Fanout[index]) {
					Outgoing.push_back(
						RemoteDelivery{
							directory.Hosts[index], directory.Registry[index]->Name(), std::move(delivery)
						}
					);
				}
				Fanout[index].clear();
				continue;
			}

			ecs::Store &store = directory.Registry[index]->Storage();
			store.BindToCallingThread();

			delivered += Fanout[index].size();

			// Swapped, not assigned. `SetResource` copies, and a resource
			// column holding a non-trivial type *destroys and re-copies* on
			// assignment - so handing over an inbox this way used to free the
			// world's delivery buffer and allocate a new one every barrier, per
			// world, whether or not anything had arrived.
			//
			// Swapping gives the world its arrivals and gives the fanout the
			// world's old buffer, which is cleared at the next barrier. Neither
			// side allocates once the high-water mark is reached, and an inbox
			// is still replaced wholesale rather than appended to, so a system
			// that forgets to drain it still misses messages rather than
			// accumulating them.
			if (Inbox *inbox = store.ResourceMutable<Inbox>(); inbox != nullptr) {
				// **An empty barrier leaves a full inbox alone.** A barrier runs
				// once per host frame and a world's systems run at the world's
				// own tick rate, so a host drawing faster than it ticks holds
				// two or three barriers per tick - this editor measured 200
				// against 91. Replacing unconditionally therefore handed the
				// world an empty buffer and took an unread delivery away with
				// it, and a teleport could be sent, routed, delivered and lost.
				//
				// Replacement itself is kept, because a barrier that *does*
				// carry mail is the case this file's opening line is about: a
				// world that forgets to drain misses messages rather than
				// accumulating a backlog. What clears a read inbox is the tick
				// that read it - `world::World::Tick` - which is the only place
				// that knows a tick happened at all.
				if (!Fanout[index].empty()) {
					inbox->Arrived.swap(Fanout[index]);
					DeliveredAt[index] = store.Time().Tick;
				} else if (!inbox->Arrived.empty() && store.Time().Tick != DeliveredAt[index]) {
					// The world's clock has moved since this arrived, so its
					// systems have had their look. Dropped here rather than
					// replaced, which is the same promise this file opens with -
					// a system that forgets to drain misses messages rather than
					// accumulating a backlog - now kept without also taking mail
					// from a world that never got a tick to read it in.
					inbox->Arrived.clear();
				}
			} else {
				// First barrier for this world. One copy, once.
				Inbox first;
				first.Arrived = std::move(Fanout[index]);
				store.SetResource(first);
				DeliveredAt[index] = store.Time().Tick;
			}

			// The budget is per tick, so it resets where every other per-tick
			// thing does. Written in place for the same reason: `SetResource`
			// is a hash lookup and a copy, and this one runs per world per
			// tick to move eight bytes.
			if (BusBudget *budget = store.ResourceMutable<BusBudget>(); budget != nullptr) {
				budget->PerTick = settings.BusBudgetPerTick;
				budget->Spent = 0;
			} else {
				BusBudget first;
				first.PerTick = settings.BusBudgetPerTick;
				store.SetResource(first);
			}
		}

		if (delivered != 0) ENGINE_DELTA("world.bus.deliver");
		return delivered;
	}

	void BusRouter::Inject(std::vector<Envelope> traffic) {
		Injected = std::move(traffic);
		Replaying = true;
	}

	size_t
	BusRouter::Ingest(core::Name host, std::span<const Envelope> traffic, const WorldDirectory &directory) {
		size_t accepted = 0;
		for (const Envelope &envelope : traffic) {
			const WorldId sender = directory.Find(envelope.From);

			// `Envelope::From` is stamped rather than trusted, and this is that
			// rule carried across a process boundary. A host that could claim
			// to be a world it does not hold could read that world's replies
			// and publish in its name.
			if (!sender.IsValid() || directory.HostOf(sender) != host) {
				ENGINE_WARN(
					"host '{}' sent traffic claiming to be world '{}', which it does not hold.",
					host.Text(),
					envelope.From.Text()
				);
				continue;
			}

			Ingested.push_back(envelope);
			accepted++;
		}
		return accepted;
	}

	std::vector<core::Name> BusRouter::AbsentDestinations(const WorldDirectory &directory) const {
		std::vector<core::Name> absent;
		const auto note = [&](const Envelope &envelope) {
			if (envelope.Bus == BusKind::Teleport && envelope.Operation == BusOperation::Send &&
				envelope.Key.IsValid() && !envelope.Key.Text().empty() &&
				!directory.Find(envelope.Key).IsValid()) {
				absent.push_back(envelope.Key);
			}
		};
		// A host's envelope whose sender has since gone is never applied.
		const auto noteSent = [&](std::span<const Envelope> traffic) {
			for (const Envelope &envelope : traffic) {
				if (directory.Find(envelope.From).IsValid()) note(envelope);
			}
		};

		if (Replaying) {
			noteSent(Injected);
		} else {
			for (size_t index = 0; index < directory.Registry.size(); index++) {
				const auto &world = directory.Registry[index];
				if (world == nullptr ||
					(index < directory.Hosts.size() && directory.Hosts[index].IsValid())) {
					continue;
				}
				world->Storage().BindToCallingThread();
				if (const Outbox *outbox = world->Storage().ResourceMutable<Outbox>(); outbox != nullptr) {
					for (const Envelope &envelope : outbox->Pending) {
						note(envelope);
					}
				}
			}
			noteSent(Ingested);
		}

		// By text, so the order worlds are provisioned in does not depend on
		// which name this process met first.
		std::sort(absent.begin(), absent.end(), [](core::Name left, core::Name right) {
			return left.Text() < right.Text();
		});
		absent.erase(std::unique(absent.begin(), absent.end()), absent.end());
		return absent;
	}

	std::vector<RemoteDelivery> BusRouter::TakeOutbound() {
		std::vector<RemoteDelivery> taken;
		taken.swap(Outgoing);
		return taken;
	}

	size_t BusRouter::SubscriberCount(core::Name topic) const {
		const auto found = Backends.Messaging.Open.find(topic.Id());
		return found == Backends.Messaging.Open.end() ? 0 : found->second.size();
	}

	BusStatus BusRouter::Peek(BusKind bus, core::Name key, std::vector<std::byte> *value) const {
		if (bus == BusKind::MemoryStore) {
			const auto found = Backends.Memory.Values.find(key.Id());
			if (found == Backends.Memory.Values.end()) {
				return BusStatus::NotFound;
			}
			if (value != nullptr) {
				*value = found->second;
			}
			return BusStatus::Ok;
		}

		if (bus == BusKind::DataStore) {
			const auto found = Backends.Data.Records.find(key.Id());
			if (found == Backends.Data.Records.end()) {
				return BusStatus::NotFound;
			}
			if (value != nullptr) {
				*value = found->second.Value;
			}
			return BusStatus::Ok;
		}

		return BusStatus::Unsupported;
	}

	std::vector<SharedStoreEntry> BusRouter::SharedStoreEntries(BusKind store) const {
		std::vector<SharedStoreEntry> entries;
		if (store == BusKind::MemoryStore) {
			entries.reserve(Backends.Memory.Values.size());
			for (const auto &[key, value] : Backends.Memory.Values) {
				entries.push_back({store, core::Name::FromId(key), value, 0});
			}
		} else if (store == BusKind::DataStore) {
			entries.reserve(Backends.Data.Records.size());
			for (const auto &[key, record] : Backends.Data.Records) {
				entries.push_back({store, core::Name::FromId(key), record.Value, record.Version});
			}
		}

		std::sort(
			entries.begin(), entries.end(), [](const SharedStoreEntry &left, const SharedStoreEntry &right) {
				return left.Key.Text() < right.Key.Text();
			}
		);
		return entries;
	}

	BusStatus
	BusRouter::SetSharedStoreValue(BusKind store, core::Name key, std::span<const std::byte> value) {
		if (!key.IsValid()) {
			return BusStatus::Unsupported;
		}
		if (store == BusKind::MemoryStore) {
			return Backends.Memory.Set(key.Id(), value) ? BusStatus::Ok : BusStatus::Overflow;
		}
		if (store == BusKind::DataStore) {
			return Backends.Data.Set(key.Id(), value) != 0 ? BusStatus::Ok : BusStatus::Overflow;
		}
		return BusStatus::Unsupported;
	}

	BusStatus BusRouter::RemoveSharedStoreValue(BusKind store, core::Name key) {
		if (store == BusKind::MemoryStore) {
			return Backends.Memory.Remove(key.Id()) ? BusStatus::Ok : BusStatus::NotFound;
		}
		if (store == BusKind::DataStore) {
			return Backends.Data.Remove(key.Id()) ? BusStatus::Ok : BusStatus::NotFound;
		}
		return BusStatus::Unsupported;
	}

	BusStatus BusRouter::ReplaceSharedStoreEntries(BusKind store, std::span<const SharedStoreEntry> entries) {
		if (store != BusKind::MemoryStore && store != BusKind::DataStore) {
			return BusStatus::Unsupported;
		}

		std::unordered_set<uint32_t> keys;
		keys.reserve(entries.size());
		for (const SharedStoreEntry &entry : entries) {
			if (entry.Store != store || !entry.Key.IsValid() || !keys.insert(entry.Key.Id()).second ||
				(store == BusKind::DataStore && entry.Version == 0) ||
				(store == BusKind::MemoryStore && entry.Version != 0)) {
				return BusStatus::Unsupported;
			}
		}

		if (store == BusKind::MemoryStore) {
			std::unordered_map<uint32_t, std::vector<std::byte>> replacement;
			replacement.reserve(entries.size());
			for (const SharedStoreEntry &entry : entries) {
				replacement.emplace(entry.Key.Id(), entry.Value);
			}
			Backends.Memory.Values.swap(replacement);
			Backends.Memory.Recount();
			return BusStatus::Ok;
		}

		std::unordered_map<uint32_t, DataBus::Record> replacement;
		replacement.reserve(entries.size());
		for (const SharedStoreEntry &entry : entries) {
			replacement.emplace(entry.Key.Id(), DataBus::Record{entry.Value, entry.Version});
		}
		Backends.Data.Records.swap(replacement);
		Backends.Data.Recount();
		return BusStatus::Ok;
	}

	void BusRouter::Reset() {
		PendingDeliveries.clear();
		PendingDeliveryCounts.clear();
		PendingDeliveryBytes = 0;
		Backends = Buses{};
		Applied.clear();
		Injected.clear();
		Ingested.clear();
		Outgoing.clear();
	}

	// --- the snapshot codec ------------------------------------------------

	namespace {
		// The keys of a map, ordered by their *text*.
		//
		// Not by name id: an id is assigned in interning order, and a universe
		// restored from a snapshot interns in a different order than the one
		// that wrote it. Sorting by id therefore made a re-save differ from the
		// original byte for byte, which is exactly the property a recording
		// needs to be comparable.
		template <class Map> std::vector<uint32_t> SortedKeys(const Map &map) {
			std::vector<uint32_t> keys;
			keys.reserve(map.size());
			for (const auto &entry : map) {
				keys.push_back(entry.first);
			}
			std::sort(keys.begin(), keys.end(), [](uint32_t left, uint32_t right) {
				return core::Name::FromId(left).Text() < core::Name::FromId(right).Text();
			});
			return keys;
		}

		void WriteBytes(core::ByteWriter &writer, const std::vector<std::byte> &bytes) {
			writer.WriteUInt32(static_cast<uint32_t>(bytes.size()));
			writer.WriteRaw(bytes.data(), bytes.size());
		}

		std::vector<std::byte> ReadBytes(core::ByteReader &reader) {
			const uint32_t size = reader.ReadUInt32();
			std::vector<std::byte> bytes(reader.Failed() ? 0 : size);
			if (!bytes.empty()) {
				reader.ReadRaw(bytes.data(), bytes.size());
			}
			return bytes;
		}

		// A name-to-worlds table, written by world *name* and never by index.
		//
		// **One writer for the topics and the channels**, because they are the
		// same shape and a second copy would agree with this one until the day
		// somebody fixed only one of them. An index means something different in
		// the process that reads this, which is why the names go out as text.
		using Listeners = std::unordered_map<uint32_t, std::unordered_set<uint32_t>>;

		void
		WriteListeners(core::ByteWriter &writer, const Listeners &table, const WorldDirectory &directory) {
			const std::vector<uint32_t> keys = SortedKeys(table);
			writer.WriteUInt32(static_cast<uint32_t>(keys.size()));

			for (const uint32_t key : keys) {
				writer.WriteName(core::Name::FromId(key));

				// Only the ones that still exist, so a restored universe does not
				// carry subscriptions for worlds nobody will recreate. Sorted by
				// name for the same reason the keys are.
				std::vector<std::string_view> names;
				for (const uint32_t index : table.at(key)) {
					if (index < directory.Registry.size() && directory.Registry[index] != nullptr) {
						names.push_back(directory.Registry[index]->Name().Text());
					}
				}
				std::sort(names.begin(), names.end());

				writer.WriteUInt32(static_cast<uint32_t>(names.size()));
				for (const std::string_view name : names) {
					writer.WriteString(name);
				}
			}
		}

		// Reads one back over whatever is there.
		//
		// A listener naming a world the reader does not hold is dropped rather
		// than refused: the worlds block is read first, so by here the registry is
		// everything this snapshot is going to have.
		void ReadListeners(core::ByteReader &reader, Listeners &table, const WorldDirectory &directory) {
			const uint32_t keys = reader.ReadUInt32();
			for (uint32_t index = 0; index < keys && !reader.Failed(); index++) {
				const core::Name key = reader.ReadName();
				const uint32_t listeners = reader.ReadUInt32();

				for (uint32_t listener = 0; listener < listeners && !reader.Failed(); listener++) {
					const WorldId id = directory.Find(core::Name(reader.ReadString()));
					if (id.IsValid()) {
						table[key.Id()].insert(id.Index);
					}
				}
			}
		}
	}

	void BusRouter::WriteBuses(core::ByteWriter &writer, const WorldDirectory &directory) const {
		WriteListeners(writer, Backends.Messaging.Open, directory);

		const std::vector<uint32_t> values = SortedKeys(Backends.Memory.Values);
		writer.WriteUInt32(static_cast<uint32_t>(values.size()));
		for (const uint32_t key : values) {
			writer.WriteName(core::Name::FromId(key));
			WriteBytes(writer, Backends.Memory.Values.at(key));
		}

		const std::vector<uint32_t> queues = SortedKeys(Backends.Memory.Queues);
		writer.WriteUInt32(static_cast<uint32_t>(queues.size()));
		for (const uint32_t key : queues) {
			writer.WriteName(core::Name::FromId(key));
			const auto &entries = Backends.Memory.Queues.at(key);
			writer.WriteUInt32(static_cast<uint32_t>(entries.size()));
			for (const auto &entry : entries) {
				WriteBytes(writer, entry);
			}
		}

		const std::vector<uint32_t> records = SortedKeys(Backends.Data.Records);
		writer.WriteUInt32(static_cast<uint32_t>(records.size()));
		for (const uint32_t key : records) {
			writer.WriteName(core::Name::FromId(key));
			writer.WriteUInt64(Backends.Data.Records.at(key).Version);
			WriteBytes(writer, Backends.Data.Records.at(key).Value);
		}

		// **An open channel is universe state, exactly as a topic subscription
		// is.** A snapshot that dropped it would restore a universe where every
		// addressed send answers `NoSuchChannel` until each world happened to open
		// its channels again - which for a world whose open ran once at startup is
		// never.
		WriteListeners(writer, Backends.Channels.Open, directory);
		const auto pendingCount =
			std::count_if(PendingDeliveries.begin(), PendingDeliveries.end(), [&](const auto &entry) {
				return directory.Reach(entry.World) != nullptr;
			});
		writer.WriteUInt32(static_cast<uint32_t>(pendingCount));
		for (const auto &entry : PendingDeliveries) {
			const auto *world = directory.Reach(entry.World);
			if (world == nullptr) continue;
			writer.WriteName(world->Name());
			core::ByteWriter encoded;
			WriteDelivery(encoded, entry.Message);
			writer.WriteUInt32(static_cast<uint32_t>(encoded.Size()));
			writer.WriteRaw(encoded.Bytes().data(), encoded.Size());
		}
	}

	void BusRouter::ReadBuses(core::ByteReader &reader, const WorldDirectory &directory) {
		ReadListeners(reader, Backends.Messaging.Open, directory);

		const uint32_t values = reader.ReadUInt32();
		for (uint32_t index = 0; index < values && !reader.Failed(); index++) {
			const core::Name key = reader.ReadName();
			Backends.Memory.Values[key.Id()] = ReadBytes(reader);
		}

		const uint32_t queues = reader.ReadUInt32();
		for (uint32_t index = 0; index < queues && !reader.Failed(); index++) {
			const core::Name key = reader.ReadName();
			const uint32_t entries = reader.ReadUInt32();
			for (uint32_t entry = 0; entry < entries && !reader.Failed(); entry++) {
				Backends.Memory.Queues[key.Id()].push_back(ReadBytes(reader));
			}
		}

		const uint32_t records = reader.ReadUInt32();
		for (uint32_t index = 0; index < records && !reader.Failed(); index++) {
			const core::Name key = reader.ReadName();
			DataBus::Record record;
			record.Version = reader.ReadUInt64();
			record.Value = ReadBytes(reader);
			Backends.Data.Records[key.Id()] = std::move(record);
		}

		ReadListeners(reader, Backends.Channels.Open, directory);

		// The codec fills the tables directly, so the counts and accounts are
		// rebuilt from what landed. Without this a restored world could fill each
		// cap again on top of what it came back holding.
		Backends.Channels.Recount();
		Backends.Messaging.Recount();
		Backends.Memory.Recount();
		Backends.Data.Recount();
		const uint32_t pending = reader.ReadUInt32();
		if (pending > MAXIMUM_PENDING_DELIVERIES) {
			reader.Fail();
			return;
		}
		PendingDeliveries.clear();
		PendingDeliveryCounts.assign(directory.Registry.size(), 0);
		PendingDeliveryBytes = 0;
		for (uint32_t index = 0; index < pending; ++index) {
			const auto name = reader.ReadName();
			const auto world = directory.Find(name);
			const uint32_t bytes = reader.ReadUInt32();
			if (!world.IsValid() || bytes > reader.Remaining() ||
				bytes > MAXIMUM_PENDING_DELIVERY_BYTES - PendingDeliveryBytes) {
				reader.Fail();
				return;
			}
			core::ByteReader encoded(reader.ReadRawView(bytes));
			auto message = ReadDelivery(encoded);
			if (encoded.Failed() || !encoded.AtEnd()) {
				reader.Fail();
				return;
			}
			PendingDeliveries.push_back({world, std::move(message), bytes});
			PendingDeliveryCounts[world.Index]++;
			PendingDeliveryBytes += bytes;
		}
	}
}

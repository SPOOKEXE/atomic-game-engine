#include "RowHash.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/Packet.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Observation.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace engine::replication {

	namespace {
		// Multiplies and stops at the maximum rather than wrapping.
		//
		// The refinement window is a tick's reach times a configured factor, and
		// both are settings a host writes. A wrap would turn "look at more rows"
		// into "look at almost none", which reads as the second hook silently
		// not running.
		size_t SaturatingProduct(size_t value, size_t factor) {
			if (factor == 0 || value == 0) {
				return 0;
			}
			return value > SIZE_MAX / factor ? SIZE_MAX : value * factor;
		}

		// @param reserve What the message is expected to come to, so that
		//        writing it allocates once.
		template <class T> std::vector<std::byte> Encode(const T &message, size_t reserve = 0) {
			core::ByteWriter writer(reserve);
			WriteMessage(writer, message);
			return writer.TakeBytes();
		}

		constexpr size_t MESSAGE_OVERHEAD = 92;

		constexpr size_t ENTRY_OVERHEAD = 100;

		// Inputs one client may have waiting between two ticks. A client sends one a
		// frame, so an honest one never gets near it.
		constexpr size_t MAXIMUM_WAITING = 1024;

		// Pose-lane sends kept for one client while it has not acknowledged them.
		constexpr size_t MAXIMUM_POSES_SENT = 1u << 20;

		// Submissions kept for one client until a host applies them: two seconds of a
		// client at 60 Hz. Each is a client's whole answer, so the oldest goes first.
		constexpr size_t MAXIMUM_SUBMISSIONS = 128;

		// Changed poses one worker encodes at a time: about 0.1 ms of work, so a
		// few thousand moved parts stay on the owning thread.
		constexpr size_t POSE_ENCODE_GRAIN = 4096;

		// Changed rows of another kind in one block, written by one worker. Their
		// lengths vary, so a block is what a worker can fill on its own.
		constexpr size_t ENCODE_GRAIN = 256;

		size_t WireBytes(const ecs::TypeDescriptor &descriptor) {
			return descriptor.Wire.Present() ? descriptor.Wire.Size : descriptor.Size;
		}

		bool CanStageOversize(const ecs::TypeDescriptor &descriptor) {
			return !descriptor.Wire.Present() && descriptor.MaximumSerialisedBytes > 0;
		}

		// Rounds a pose must not change for before it counts as standing still. Longer
		// than the gaps of a thing animated at a few steps a second would be sent long
		// on each step; shorter and a body that slows down is.
		constexpr uint64_t REST_ROUNDS = 16;

		// Poses that may start exact in one tick. A crowd that begins to move all at
		// once goes compact, and what stands of it is made exact after `REST_ROUNDS`.
		constexpr size_t MAXIMUM_EXACT_STARTS = 4096;

		void WriteValue(
			core::ByteWriter &writer,
			const ecs::TypeDescriptor &descriptor,
			const void *value,
			bool exact = false
		) {
			if (descriptor.Wire.Present()) {
				(exact ? descriptor.Wire.WriteExact : descriptor.Wire.Write)(writer, value, 1);
				return;
			}
			descriptor.Write(writer, value, 1);
		}

		// Writes one value unless it is over the limit `into` was made with. Only
		// writing it says how long a value of varying length is, and a mesh was
		// written whole to learn that it is too long for a message.
		//
		// @return `false` when it did not fit. `into` then holds part of it.
		bool WriteBounded(core::ByteWriter &into, const ecs::TypeDescriptor &descriptor, const void *value) {
			into.Clear();
			try {
				WriteValue(into, descriptor, value);
			} catch (const std::length_error &) {
				return false;
			}
			return true;
		}

		constexpr size_t LARGEST_CHUNK = net::Packet::MAXIMUM_MESSAGE_BYTES - MESSAGE_OVERHEAD;

		// What a message costs around the value of its only row.
		constexpr size_t ROW_OVERHEAD = MESSAGE_OVERHEAD + ENTRY_OVERHEAD + sizeof(uint64_t);

		// The longest value a message of its own can hold.
		size_t RowRoom(size_t chunkBytes) {
			return chunkBytes - std::min(chunkBytes, ROW_OVERHEAD);
		}

		// Whether only writing a value says how long it is.
		bool VariesInLength(const ecs::TypeDescriptor &descriptor) {
			return !descriptor.Wire.Present() && !descriptor.RawSerialisation;
		}

		// Whether entities carry any of one slot's suppressing tags. See
		// `SuppressWhenTagged`.
		//
		// **Decided once per table, not per tag per row.** `scene.Transform` has
		// seven tags and StressPhysics offers it 100,000 rows a tick; rows come
		// table by table, so the last table's answer is nearly always the one
		// asked for, and a row costs the one lookup a single tag cost before:
		// in the 20,000-mover link bench `Authority::GatherRows` took 0.64 to
		// 0.67 ms with seven tags against 0.70 to 0.71 with only the limb tag.
		class SuppressorCheck {
		  public:
			SuppressorCheck(const ecs::Store &store, std::span<const ecs::ComponentId> tags)
				: Store_(store), Tags_(tags) {}

			bool operator()(ecs::Entity entity) {
				if (Tags_.empty()) return false;
				if (Tags_.size() == 1) return Store_.HasComponent(entity, Tags_.front());
				const std::span<const ecs::ComponentId> carried = Store_.ComponentsOf(entity);
				if (Primed_ && carried.data() == Table_) return Carries_;
				Primed_ = true;
				Table_ = carried.data();
				Carries_ = std::ranges::any_of(Tags_, [&carried](ecs::ComponentId tag) {
					return std::binary_search(carried.begin(), carried.end(), tag);
				});
				return Carries_;
			}

		  private:
			const ecs::Store &Store_;
			std::span<const ecs::ComponentId> Tags_;
			const ecs::ComponentId *Table_ = nullptr;
			bool Primed_ = false;
			bool Carries_ = false;
		};
	}

	namespace {
		// Where an entity sits, or would sit, in a sorted row list.
		template <class Rows> auto SeatFor(Rows &rows, uint64_t entity) {
			return std::lower_bound(rows.begin(), rows.end(), entity, [](const auto &row, uint64_t id) {
				return row.Entity < id;
			});
		}

		// The first position from `from` on whose entity is not below `entity`,
		// in an ascending list, by doubling steps out from `from`.
		//
		// A caller walking two ascending lists together pays a step or two per
		// row when they are dense in each other, and a search of the gap rather
		// than of the list when they are not.
		template <class List, class IdOf>
		size_t GallopTo(const List &list, size_t from, uint64_t entity, IdOf &&idOf) {
			size_t low = from;
			size_t step = 1;
			while (low < list.size() && idOf(list[low]) < entity) {
				from = low + 1;
				low += step;
				step *= 2;
			}
			size_t high = std::min(low, list.size());
			while (from < high) {
				const size_t middle = from + (high - from) / 2;
				if (idOf(list[middle]) < entity)
					from = middle + 1;
				else
					high = middle;
			}
			return from;
		}

		// `Rank::Key`'s layout. See `Authority::Rank` for the rule it packs.
		constexpr uint64_t URGENT = uint64_t{1} << 63;
		constexpr uint64_t FIRST_VALUE = uint64_t{1} << 62;
		constexpr uint32_t HINT_SHIFT = 30;
		constexpr uint64_t LONGEST_WAIT = (uint64_t{1} << HINT_SHIFT) - 1;

		// A finite score's bits, reordered so that comparing them as integers
		// compares the scores. Both zeroes are one score.
		uint32_t HintBits(float hint) {
			const uint32_t bits = std::bit_cast<uint32_t>(hint == 0.0f ? 0.0f : hint);
			return (bits >> 31) != 0 ? ~bits : bits | 0x80000000u;
		}

		float HintOf(uint64_t key) {
			const uint32_t bits = static_cast<uint32_t>(key >> HINT_SHIFT);
			return std::bit_cast<float>((bits >> 31) != 0 ? bits & 0x7fffffffu : ~bits);
		}

		uint64_t WithHint(uint64_t key, float hint) {
			return (key & ~(uint64_t{UINT32_MAX} << HINT_SHIFT)) | (uint64_t{HintBits(hint)} << HINT_SHIFT);
		}

		uint64_t RankKey(uint64_t waited, uint64_t deadline, bool initial, float hint) {
			// Older updates retain their deadline even under continuous creation.
			if (waited >= deadline) {
				return URGENT | (std::min(waited, FIRST_VALUE - 1) << 1) | (initial ? 1 : 0);
			}
			return WithHint((initial ? FIRST_VALUE : 0) | std::min(waited, LONGEST_WAIT), hint);
		}

		// The send order, total so that two runs of one server agree. Equal keys
		// are both first values or neither, so one side answers for both.
		constexpr auto GoesBefore = [](const auto &first, const auto &second) {
			if (first.Key != second.Key) return first.Key > second.Key;

			// Initial columns share packet headers. Interleaving every component of
			// each new instance repeatedly spends the same entry overhead.
			const bool initial =
				(first.Key & URGENT) != 0 ? (first.Key & 1) != 0 : (first.Key & FIRST_VALUE) != 0;
			if (initial && first.Entry != second.Entry) return first.Entry < second.Entry;
			if (first.Entity != second.Entity) return first.Entity < second.Entity;
			return first.Entry < second.Entry;
		};
	}

	void Authority::Outstanding::Carry(uint64_t revision) {
		const uint64_t forward = revision - SentRevision;
		if (SentRevision == 0 || forward > 64)
			SentBefore = 0;
		else
			SentBefore = (forward == 64 ? 0 : SentBefore << forward) | (uint64_t{1} << (forward - 1));
		SentRevision = revision;
	}

	void Authority::Outstanding::Uncarry() {
		if (SentBefore == 0) {
			SentRevision = 0;
			return;
		}
		const int back = std::countr_zero(SentBefore);
		SentRevision -= static_cast<uint64_t>(back) + 1;
		SentBefore = back == 63 ? 0 : SentBefore >> (back + 1);
	}

	Authority::Outstanding &Authority::OutstandingSet::operator[](uint64_t entity) {
		const auto seat = SeatFor(Rows, entity);
		if (seat != Rows.end() && seat->Entity == entity) {
			return seat->Value;
		}
		return Rows.insert(seat, Row{entity, Outstanding{}})->Value;
	}

	void Authority::OutstandingSet::Emplace(uint64_t entity) {
		const auto seat = SeatFor(Rows, entity);
		if (seat != Rows.end() && seat->Entity == entity) {
			return;
		}
		Rows.insert(seat, Row{entity, Outstanding{}});
	}

	void Authority::OutstandingSet::EmplaceSorted(
		std::span<const uint64_t> entities, std::vector<uint32_t> &seats
	) {
		seats.clear();
		seats.reserve(entities.size());

		// Where each one will sit: what is in front of it now, and how many of
		// the new ones are.
		const auto idOf = [](const Row &row) { return row.Entity; };
		size_t at = 0;
		size_t added = 0;
		for (const uint64_t entity : entities) {
			at = GallopTo(Rows, at, entity, idOf);
			seats.push_back(static_cast<uint32_t>(at + added));
			if (at == Rows.size() || Rows[at].Entity != entity) added++;
		}
		if (added == 0) return;

		// Merged from the back, in place. A row moves at most once and the ones
		// in front of the first new entity do not move at all.
		size_t from = Rows.size();
		size_t to = from + added;
		Rows.resize(to);
		for (size_t index = entities.size(); index-- > 0 && to > from;) {
			while (from > 0 && Rows[from - 1].Entity > entities[index])
				Rows[--to] = Rows[--from];
			if (from > 0 && Rows[from - 1].Entity == entities[index])
				Rows[--to] = Rows[--from];
			else
				Rows[--to] = Row{entities[index], Outstanding{}};
		}
	}

	void Authority::OutstandingSet::EraseSorted(std::span<const uint64_t> entities) {
		if (entities.empty()) {
			return;
		}

		size_t cursor = 0;
		size_t kept = static_cast<size_t>(SeatFor(Rows, entities.front()) - Rows.begin());
		for (size_t index = kept; index < Rows.size(); index++) {
			while (cursor < entities.size() && entities[cursor] < Rows[index].Entity) {
				cursor++;
			}
			if (cursor < entities.size() && entities[cursor] == Rows[index].Entity) {
				continue;
			}
			Rows[kept++] = Rows[index];
		}
		Rows.resize(kept);
	}

	bool Authority::OutstandingSet::SelectRecovering(
		uint64_t tick, size_t limit, std::vector<uint32_t> &into, size_t considered
	) {
		into.clear();
		if (Rows.empty()) {
			return false;
		}
		const uint32_t now = Outstanding::Low(tick);

		const size_t take = limit == 0 ? Rows.size() : limit;
		const size_t left = Rows.size() - std::min(considered, Rows.size());

		size_t index = static_cast<size_t>(SeatFor(Rows, Cursor) - Rows.begin());
		if (index >= Rows.size()) {
			index = 0;
		}

		// Every row is examined even when only `take` are kept, so the walk
		// stops on the first tick where fewer than `take` are outstanding rather
		// than spinning to find them. Examining is a compare; keeping is a
		// serialisation, and it is the second one this bounds.
		const size_t first = index;
		const size_t most = std::min(take, left);
		for (size_t step = 0; step < Rows.size() && into.size() < most; step++) {
			if (Rows[index].Value.ConsideredAt != now) {
				into.push_back(static_cast<uint32_t>(index));
			}
			index = index + 1 < Rows.size() ? index + 1 : 0;
		}
		// With nothing left to find, the walk is round.
		if (into.size() < take) index = first;

		Cursor = Rows[index].Entity;
		return limit != 0 && into.size() >= limit;
	}

	bool Authority::OutstandingSet::Contains(uint64_t entity) const {
		const auto seat = SeatFor(Rows, entity);
		return seat != Rows.end() && seat->Entity == entity;
	}

	bool Authority::OutstandingSet::ContainsFrom(uint64_t entity, size_t &cursor) const {
		cursor = GallopTo(Rows, cursor, entity, [](const Row &row) { return row.Entity; });
		return cursor < Rows.size() && Rows[cursor].Entity == entity;
	}

	bool Authority::OutstandingSet::AwaitsFirst(uint64_t entity) const {
		const auto seat = SeatFor(Rows, entity);
		return seat != Rows.end() && seat->Entity == entity && seat->Value.Initial;
	}

	Authority::Authority(const AuthoritySettings &settings) : Settings_(settings) {
		if (Settings_.ChunkBytes > LARGEST_CHUNK) {
			ENGINE_WARN(
				"replication: a chunk of {} bytes cannot fit a sealed datagram, so it is capped at {}.",
				Settings_.ChunkBytes,
				LARGEST_CHUNK
			);
			Settings_.ChunkBytes = LARGEST_CHUNK;
		}

		if (Settings_.Audit.EntitiesPerGroup == 0 || Settings_.Audit.GroupsPerAudit == 0) {
			Settings_.Audit.Enabled = false;
		}

		if (Settings_.Audit.EveryTicks == 0) {
			Settings_.Audit.EveryTicks = 1;
		}

		if (Settings_.Audit.GroupsPerAudit > MAXIMUM_AUDIT_GROUPS) {
			Settings_.Audit.GroupsPerAudit = MAXIMUM_AUDIT_GROUPS;
		}

		if (Settings_.MessagesPerTick > MAXIMUM_PARTS) {
			ENGINE_WARN(
				"replication: {} delta messages a tick is more than the {} parts a tick may be split "
				"into, so it is capped.",
				Settings_.MessagesPerTick,
				MAXIMUM_PARTS
			);
			Settings_.MessagesPerTick = MAXIMUM_PARTS;
		}
	}

	void Authority::Replicate(core::Name component, ChangeDetection detection, bool resource) {
		if (!component.IsValid()) {
			return;
		}

		DeclaredRevision++;
		const auto at = std::find(Components.begin(), Components.end(), component);
		if (at != Components.end()) {
			const size_t slot = static_cast<size_t>(std::distance(Components.begin(), at));
			Detection[slot] = detection;
			Resources[slot] = resource;
			Automatic[slot] = false;
			Enabled[slot] = true;
			return;
		}

		Components.push_back(component);
		Detection.push_back(detection);
		Resources.push_back(resource);
		Automatic.push_back(false);
		Enabled.push_back(true);
		if (ecs::Schemas::Find(component) != nullptr) ++SchemaRevision;
		Suppressors.emplace_back();
		Signatures.emplace_back();
	}

	void Authority::SuppressWhenTagged(core::Name component, core::Name tag) {
		// **Only a component already declared can be filtered.** The alternative
		// is remembering a filter for a name nothing sends, which would apply
		// silently the day somebody replicated that component for an unrelated
		// reason - a row going missing with nothing in this file naming it.
		const auto at = std::find(Components.begin(), Components.end(), component);
		if (at == Components.end()) {
			return;
		}

		std::vector<core::Name> &tags =
			Suppressors[static_cast<size_t>(std::distance(Components.begin(), at))];
		if (!tag.IsValid())
			tags.clear();
		else if (std::ranges::find(tags, tag) == tags.end())
			tags.push_back(tag);
		DeclaredRevision++;
	}

	bool Authority::Replicated(core::Name component) const {
		const auto at = std::find(Components.begin(), Components.end(), component);
		return at != Components.end() && Enabled[static_cast<size_t>(at - Components.begin())];
	}

	void Authority::SetInterest(std::function<bool(ClientId, ecs::Entity, const ecs::Store &)> predicate) {
		Interest = std::move(predicate);
		InterestBatch = {};
	}

	void Authority::SetInterestBatch(
		std::function<void(ClientId, const ecs::Store &, std::span<const ecs::Entity>, std::span<uint8_t>)>
			selector
	) {
		InterestBatch = std::move(selector);
		Interest = {};
	}

	void Authority::SetIdentityCheck(std::function<bool(ClientId, const Identify &)> check) {
		IdentityCheck = std::move(check);
	}

	void Authority::SetOwnership(std::function<bool(ClientId, ecs::Entity, const ecs::Store &)> predicate) {
		Ownership = std::move(predicate);
	}

	void Authority::SetSubmittable(std::vector<core::Name> components) {
		Submittable = std::move(components);
	}

	void Authority::SetPriorityRefinement(std::function<float(ClientId, ecs::Entity, float)> refine) {
		Refinement = std::move(refine);
	}

	void Authority::SetPriority(std::function<float(ClientId, ecs::Entity)> score) {
		Priority = std::move(score);
	}

	void Authority::SetPreface(std::function<bool(ecs::Entity, const ecs::Store &)> predicate) {
		Preface = std::move(predicate);
	}

	void Authority::SetJoinReady(std::function<bool(ClientId, const ecs::Store &)> ready) {
		JoinReady = std::move(ready);
	}

	void Authority::SetJoinNearness(
		std::function<float(ClientId, ecs::Entity, const ecs::Store &)> nearness, size_t count
	) {
		JoinNearness = std::move(nearness);
		JoinNearbyCount = count;
	}

	ClientId Authority::Admit() {
		for (size_t index = 0; index < Clients.size(); index++) {
			if (Clients[index].Live) {
				continue;
			}

			Client &client = Clients[index];
			const uint32_t generation = client.Generation;

			client = Client{};
			client.Generation = generation + 1;
			client.Live = true;
			return ClientId{static_cast<uint32_t>(index), client.Generation};
		}

		Client client;
		client.Generation = 1;
		client.Live = true;
		Clients.push_back(std::move(client));
		return ClientId{static_cast<uint32_t>(Clients.size() - 1), 1};
	}

	Authority::Client *Authority::Reach(ClientId client) {
		if (!client.IsValid() || client.Index >= Clients.size()) {
			return nullptr;
		}

		Client &found = Clients[client.Index];
		if (!found.Live || found.Generation != client.Generation) {
			return nullptr;
		}
		return &found;
	}

	const Authority::Client *Authority::Reach(ClientId client) const {
		return const_cast<Authority *>(this)->Reach(client);
	}

	bool Authority::Remove(ClientId client) {
		Client *found = Reach(client);
		if (found == nullptr) {
			return false;
		}

		*found = Client{};
		found->Generation = client.Generation;
		return true;
	}

	size_t Authority::Count() const {
		return static_cast<size_t>(std::count_if(Clients.begin(), Clients.end(), [](const Client &client) {
			return client.Live;
		}));
	}

	bool Authority::Holds(ClientId client) const {
		return Reach(client) != nullptr;
	}

	bool Authority::HasPendingSnapshots() const {
		return std::any_of(Clients.begin(), Clients.end(), [&](const Client &client) {
			return client.Live &&
				   (Owed(client) != 0 || (client.Known.empty() && client.AppliedRevision == 0));
		});
	}

	bool Authority::Interested(ClientId client, ecs::Entity entity, const ecs::Store &store) const {
		if (!Reach(client) || !store.Alive(entity)) return false;
		if (InterestBatch) {
			uint8_t accepted = 0;
			InterestBatch(client, store, {&entity, 1}, {&accepted, 1});
			return accepted != 0;
		}
		return !Interest || Interest(client, entity, store);
	}

	void Authority::DiscoverSchemas() {
		const uint64_t revision = ecs::Schemas::Revision();
		if (revision == ObservedSchemaRevision) return;
		ObservedSchemaRevision = revision;
		std::vector<core::Name> tagged;
		for (const ecs::ComponentId id : ecs::Schemas::All()) {
			const auto tags = ecs::Schemas::Tags(id);
			if (std::find(tags.begin(), tags.end(), "replicated") == tags.end()) continue;
			const core::Name name = ecs::Components::Describe(id).Name;
			tagged.push_back(name);
			if (std::find(Components.begin(), Components.end(), name) != Components.end()) continue;
			Replicate(name, ChangeDetection::Observed);
			Automatic.back() = true;
		}
		for (size_t slot = 0; slot < Components.size(); ++slot) {
			if (!Automatic[slot]) continue;
			const bool enabled = std::find(tagged.begin(), tagged.end(), Components[slot]) != tagged.end();
			if (Enabled[slot] != enabled) {
				Enabled[slot] = enabled;
				++SchemaRevision;
				DeclaredRevision++;
			}
		}
	}

	void
	Authority::StageSchemas(Client &client, const ecs::Store &store, std::span<const ecs::Entity> visible) {
		client.Schemas.clear();
		client.SchemaIndex = 0;
		client.ActiveSchemas.clear();
		for (const Crossing &crossing : Crossings) {
			if (!crossing.Sendable || !crossing.Id.IsValid() || crossing.Description == nullptr) continue;
			const bool carried = std::any_of(visible.begin(), visible.end(), [&](ecs::Entity entity) {
				return store.HasComponent(entity, crossing.Id);
			});
			if (!carried && !(crossing.Resource && store.ResourceById(crossing.Id) != nullptr)) continue;
			client.ActiveSchemas.insert(crossing.Descriptor->Name);
			if (client.KnownSchemas.contains(crossing.Descriptor->Name)) continue;
			client.KnownSchemas.insert(crossing.Descriptor->Name);
			client.Schemas.push_back({crossing.Descriptor->Name, {crossing.Definition, 0, 0}});
		}
	}

	void Authority::StreamSchemas(Client &client) {
		while (client.SchemaIndex < client.Schemas.size()) {
			auto &schema = client.Schemas[client.SchemaIndex];
			auto &definition = schema.Definition;
			if (definition.Sent == definition.Bytes.size()) {
				++client.SchemaIndex;
				continue;
			}
			const size_t overhead = 19 + schema.Component.Text().size();
			const size_t room = std::min(Settings_.ChunkBytes, net::Packet::MAXIMUM_MESSAGE_BYTES - overhead);
			for (size_t index = 0;
				 index < Settings_.ChunksPerTick && definition.Sent < definition.Bytes.size();
				 ++index) {
				const size_t take = std::min(room, definition.Bytes.size() - definition.Sent);
				SchemaChunk chunk;
				chunk.Component = schema.Component;
				chunk.TotalBytes = static_cast<uint32_t>(definition.Bytes.size());
				chunk.Offset = static_cast<uint32_t>(definition.Sent);
				chunk.Bytes.assign(
					definition.Bytes.begin() + static_cast<ptrdiff_t>(definition.Sent),
					definition.Bytes.begin() + static_cast<ptrdiff_t>(definition.Sent + take)
				);
				Carried carried;
				carried.SchemaIndex = client.SchemaIndex;
				carried.SchemaOffset = definition.Sent;
				client.Outgoing.push_back(Encode(chunk));
				client.Carried_.push_back(carried);
				definition.Sent += take;
			}
			return;
		}
	}

	void Authority::Survey(ecs::Store &store) {
		ENGINE_PROFILE_CAT("Authority::Survey", core::ProfileCategory::Network);
		ResolveSurvey(store);
		WorldSurvey &survey = BearingScratch;
		survey.UnionIds = Resolved;
		GatherBearing(store, survey);
		++Stats_.BearingScans;
		Stats_.BearingRows += survey.WalkedRows;
		PrepareSurvey(store, survey);
		SignSignatures();
		FinishSurvey(store);
	}

	void Authority::ResolveSurvey(ecs::Store &store) {
		DiscoverSchemas();

		ENGINE_PROFILE_CAT("Authority::ResolveComponents", core::ProfileCategory::Network);
		ResolveCrossings();

		for (size_t slot = 0; slot < Crossings.size(); slot++) {
			// Cleared rather than assigned, so `Changed` keeps the capacity it
			// grew last tick.
			Crossing &crossing = Crossings[slot];
			crossing.Changed.clear();
			crossing.ObservedFull = false;

			// **A component declared `Observed` is observed here rather than by
			// whoever built the authority, because the pairing is worth nothing
			// if its two halves can disagree.** `Observed` means "read the
			// store's dirty bits", and a store that is not recording them
			// answers `false` for every row - so a host that declared the
			// detector and forgot `Store::Observe` sends nothing, reports
			// nothing, and looks exactly like a component nobody wrote to. That
			// is the failure `ReplicatedComponent::Detection`'s own comment
			// calls silent in both directions, and there were three hosts to
			// forget it in.
			//
			// `ObserveComponent` is idempotent, so the steady cost is a set
			// lookup per replicated component per tick. The *first* call is not
			// free: it moves every entity already carrying the component into an
			// archetype with somewhere to put the bits, which happens once, on
			// the tick the first client makes this run.
			if (!Resolves(crossing) || Detection[slot] != ChangeDetection::Observed) continue;

			// Schemas are process-wide. An opt-in type from another world
			// must not change this world's observation metadata or saved bytes.
			if (!Automatic[slot] ||
				store.CountMatching(std::span<const ecs::ComponentId>(&crossing.Id, 1)) > 0)
				store.ObserveComponent(crossing.Id);
		}
	}

	bool Authority::Resolves(const Crossing &crossing) {
		return crossing.Id.IsValid() && (crossing.Description == nullptr || !crossing.Definition.empty());
	}

	void Authority::ResolveCrossings() {
		// Read before the answers, so a type registered meanwhile by another
		// thread is asked about again next time.
		const uint64_t components = ecs::Components::Revision();
		const uint64_t schemas = ecs::Schemas::Revision();
		if (ResolvedDeclarations == DeclaredRevision && ResolvedComponents == components &&
			ResolvedSchemas == schemas)
			return;
		ResolvedDeclarations = DeclaredRevision;
		ResolvedComponents = components;
		ResolvedSchemas = schemas;

		// **`Resolved` and `ResolvedNames` are one list in two spellings, filled
		// in one pass.** The audit puts an *ordinal* in every leaf and the names
		// on the wire, so the two ends agree only while both spellings skip the
		// same unregistered slots - and two loops is two chances for them not
		// to. See `Audit.hpp`.
		Resolved.clear();
		ResolvedNames.clear();

		// **This is the only place in a publish that reads the component
		// registry, and that is the invariant rather than an
		// optimisation.** `Components::Find` and `Components::Describe`
		// both take the registry's process-wide mutex; every world in the
		// process publishes through the same one. Asking it per slot per
		// *client* made a two-hundred-client tick take that lock some nine
		// thousand times, which is a serialisation point no amount of
		// parallelism downstream can get past. `Crossing` holds the answers
		// until a registry or a declaration changes.
		//
		// Indexed by slot rather than compacted, because `Detection`,
		// `Signatures` and `Suppressors` are all keyed by slot and a pass
		// over them cannot use `Resolved`'s indices.
		Crossings.resize(Components.size());

		for (size_t slot = 0; slot < Components.size(); slot++) {
			// Field by field, because the rest is what this authority knew of
			// the slot in earlier ticks.
			Crossing &crossing = Crossings[slot];
			const ecs::ComponentId previousId = crossing.Id;
			crossing.Id = ecs::ComponentId{};
			crossing.Descriptor = nullptr;
			crossing.Sendable = false;
			crossing.Resource = false;
			crossing.Attributes = false;
			crossing.Pose = false;
			crossing.Leads = false;
			crossing.Companion = false;
			crossing.Streamed = false;

			if (!Enabled[slot]) continue;
			const core::Name name = Components[slot];
			const ecs::ComponentId id = ecs::Components::Find(name);
			if (!id.IsValid()) {
				ENGINE_WARN("replication: '{}' is replicated but not registered here.", name.Text());
				continue;
			}

			crossing.Id = id;
			crossing.Descriptor = &ecs::Components::Describe(id);
			if (id != previousId) crossing.Description = ecs::Schemas::Of(id);
			crossing.Resource = Resources[slot];
			crossing.Attributes = crossing.Resource && id == ecs::Components::Assigned<ecs::AttributeTable>();
			if (crossing.Description != nullptr && crossing.Definition.empty()) {
				core::ByteWriter definition;
				if (crossing.Descriptor->Name.Text().size() > ecs::Schemas::MAXIMUM_DEFINITION_NAME_BYTES ||
					!ecs::Schemas::WriteDefinition(id, definition)) {
					ENGINE_WARN("replication: schema '{}' exceeds the description limits.", name.Text());
					continue;
				}
				crossing.Definition = definition.TakeBytes();
			}

			// **The two guards a delta row has to pass, asked about the
			// component rather than about a row or a client.** A
			// type with no serialisation has no bytes to write, and a type
			// whose *stored* size already exceeds a message can never
			// produce a row that fits. Both are properties of the type.
			const ecs::TypeDescriptor &descriptor = *crossing.Descriptor;
			if (descriptor.Size > 0 && !descriptor.Serialisable) {
				ENGINE_WARN("replication: '{}' has no serialisation and cannot cross.", name.Text());
			} else if (const size_t crossingBytes = WireBytes(descriptor);
					   crossing.Description == nullptr && !crossing.Resource &&
					   !CanStageOversize(descriptor) &&
					   MESSAGE_OVERHEAD + ENTRY_OVERHEAD + sizeof(uint64_t) + crossingBytes >
						   Settings_.ChunkBytes) {
				ENGINE_WARN(
					"replication: '{}' is {} bytes stored and cannot fit a delta message.",
					name.Text(),
					crossingBytes
				);
			} else {
				crossing.Sendable = true;
				crossing.Streamed = std::ranges::find(Settings_.StreamedComponents, name) !=
									Settings_.StreamedComponents.end();
				crossing.Leads = !crossing.Resource && name == Settings_.PoseComponent;
				crossing.Companion =
					!crossing.Resource &&
					std::ranges::find(Settings_.PoseCompanions, name) != Settings_.PoseCompanions.end();
				crossing.Pose = !crossing.Resource && name == Settings_.PoseComponent &&
								descriptor.Wire.Present() && descriptor.Wire.Size == POSE_CODE_BYTES;
			}

			Resolved.push_back(id);
			ResolvedNames.push_back(Components[slot]);
		}

		// **Indexed by slot, so it is filled for every slot including the ones
		// that resolve to nothing.** `Resolved` above is a compacted list - it
		// skips a component this process has not registered - and using its
		// indices for anything slot-shaped is how the wrong component gets
		// filtered. See `SuppressWhenTagged`.
		ResolvedSuppressors.resize(Components.size());
		DerivingTags.clear();
		for (size_t slot = 0; slot < Suppressors.size(); slot++) {
			ResolvedSuppressors[slot].clear();
			for (const core::Name tag : Suppressors[slot]) {
				const ecs::ComponentId id = ecs::Components::Find(tag);
				if (!id.IsValid()) continue;
				ResolvedSuppressors[slot].push_back(id);
				if (std::ranges::find(DerivingTags, id) == DerivingTags.end()) DerivingTags.push_back(id);
			}
		}
	}

	void Authority::GatherBearing(ecs::Store &store, WorldSurvey &survey) {
		ENGINE_PROFILE_CAT("Authority::CollectBearing", core::ProfileCategory::Network);
		std::sort(survey.UnionIds.begin(), survey.UnionIds.end());
		survey.UnionIds.erase(
			std::unique(survey.UnionIds.begin(), survey.UnionIds.end()), survey.UnionIds.end()
		);
		// Membership, locality and handles all come from the layout, so an
		// unchanged layout means the previous tables are exactly what a fresh
		// walk would collect. Presented frames between ticks usually hit this.
		// A world that tags parts for its own use moves its layout every tick
		// though, and with no local row in it only the rows of the union count.
		const ecs::ComponentId classes = ecs::Components::Of<ecs::InstanceClass>();
		survey.WalkedRows = 0;
		std::vector<ecs::ComponentId> &subjects = survey.Subjects;
		subjects.assign(survey.UnionIds.begin(), survey.UnionIds.end());
		subjects.push_back(ecs::Components::Of<ecs::ClientLocal>());
		const ecs::RowStamp carried = ecs::MembershipStamp(store, subjects);
		const uint64_t classWrites = store.ComponentMutationVersion(classes);
		if (survey.GatheredIdentity != 0 && survey.GatheredIdentity == store.Identity() &&
			survey.GatheredIds == survey.UnionIds &&
			(survey.GatheredLayout == store.LayoutRevision() ||
			 (!survey.GatheredLocal && survey.GatheredRows == carried &&
			  survey.GatheredClasses == classWrites && !store.ComponentMutationEscaped(classes))))
			return;
		ENGINE_DELTA("replication.bearing.tables.gather");
		survey.TableCount = 0;
		for (BearingTable &table : survey.Tables) {
			table.PresentIds.clear();
			table.EligibleIds.clear();
		}
		const bool hasLocalInstances = ecs::HasClientLocalInstances(store);
		struct ParentAnswer {
			uint64_t Parent = 0;
			bool Known = false;
			bool Local = false;
		};
		std::array<ParentAnswer, 64> parentAnswers{};
		const auto clientLocal = [&](ecs::Entity entity) {
			if (store.Has<ecs::ClientLocal>(entity) ||
				ecs::Classes::Describe(store.ClassOf(entity)).RuntimeLocal)
				return true;
			const ecs::Entity parent = store.ParentOf(entity);
			if (parent == ecs::NULL_ENTITY) return false;
			ParentAnswer &answer = parentAnswers[(parent.Id ^ (parent.Id >> 7)) % parentAnswers.size()];
			if (!answer.Known || answer.Parent != parent.Id) {
				answer.Parent = parent.Id;
				answer.Local = ecs::IsClientLocalInstance(store, parent);
				answer.Known = true;
			}
			return answer.Local;
		};
		// EachMatchingAny calls once per archetype, so the first row proves
		// component membership for every row. Locality is evaluated once per entity.
		store.EachMatchingAny(survey.UnionIds, [&](const ecs::Entity *entities, size_t rows) {
			if (rows == 0) return;
			survey.WalkedRows += rows;
			if (survey.TableCount == survey.Tables.size()) survey.Tables.emplace_back();
			BearingTable &table = survey.Tables[survey.TableCount++];
			for (const ecs::ComponentId id : survey.UnionIds)
				if (store.HasComponent(entities[0], id)) table.PresentIds.push_back(id);
			table.EligibleIds.reserve(rows);
			for (size_t row = 0; row < rows; ++row) {
				const ecs::Entity entity = entities[row];
				if (ecs::Store::IsPredicted(entity) || (hasLocalInstances && clientLocal(entity))) continue;
				table.EligibleIds.push_back(entity.Id);
			}
		});
		survey.GatheredIdentity = store.Identity();
		survey.GatheredLayout = store.LayoutRevision();
		survey.GatheredRows = carried;
		survey.GatheredClasses = classWrites;
		survey.GatheredLocal = hasLocalInstances;
		survey.GatheredIds = survey.UnionIds;
	}

	void Authority::PrepareSurvey(
		ecs::Store &store, const WorldSurvey &survey, std::span<Authority *const> shared
	) {
		for (Signature &signature : Signatures)
			signature.SharedSource = nullptr;
		{
			ENGINE_PROFILE_CAT("Authority::FindBearing", core::ProfileCategory::Network);
			const bool wantEntities = static_cast<bool>(InterestBatch);
			const bool repeated =
				survey.GatheredIdentity != 0 && BearingIdentity == survey.GatheredIdentity &&
				BearingLayout == survey.GatheredLayout && BearingUnion == survey.GatheredIds &&
				BearingResolved == Resolved && (!wantEntities || BearingHasEntities);
			if (!repeated) {
				Bearing.clear();
				for (size_t index = 0; index < survey.TableCount; ++index) {
					const BearingTable &table = survey.Tables[index];
					const bool carried =
						std::any_of(Resolved.begin(), Resolved.end(), [&](ecs::ComponentId id) {
							return std::binary_search(table.PresentIds.begin(), table.PresentIds.end(), id);
						});
					if (carried)
						Bearing.insert(Bearing.end(), table.EligibleIds.begin(), table.EligibleIds.end());
				}
				std::sort(Bearing.begin(), Bearing.end());
				if (wantEntities) {
					BearingEntities.clear();
					BearingEntities.reserve(Bearing.size());
					for (const uint64_t id : Bearing)
						BearingEntities.push_back(ecs::Entity{id});
				}
				BearingIdentity = survey.GatheredIdentity;
				BearingLayout = survey.GatheredLayout;
				BearingUnion = survey.GatheredIds;
				BearingResolved = Resolved;
				BearingHasEntities = wantEntities;
			}
		}
		{
			ENGINE_PROFILE_CAT("Authority::Resign::gather", core::ProfileCategory::Network);
			GatherSignatures(store, shared);
		}
	}

	void Authority::FinishSurvey(ecs::Store &store, std::span<Authority *const> shared) {
		for (Crossing &crossing : Crossings) {
			crossing.Removed.clear();
			crossing.ResourceChanged = false;
			if (!crossing.Sendable) continue;
			const Crossing *current = nullptr;
			for (Authority *source : shared) {
				for (const Crossing &candidate : source->Crossings) {
					if (candidate.Id == crossing.Id && candidate.Sendable) {
						current = &candidate;
						break;
					}
				}
				if (current) break;
			}
			// Carriers change only with membership, which value writes leave still,
			// so a column written every tick (a moving Transform) is not walked again.
			const ecs::RowStamp membership =
				ecs::MembershipStamp(store, std::span<const ecs::ComponentId>(&crossing.Id, 1));
			if (crossing.CarrierStoreIdentity != store.Identity() || crossing.CarrierRows != membership) {
				std::vector<uint64_t> carriers;
				if (current)
					carriers = current->Carriers;
				else if (const size_t slot = static_cast<size_t>(&crossing - Crossings.data());
						 Detection[slot] == ChangeDetection::Signature && Signatures[slot].Complete) {
					carriers.reserve(Signatures[slot].Hashes.size());
					for (const auto &[entity, hash] : Signatures[slot].Hashes)
						carriers.push_back(entity);
				} else {
					store.EachConstRuns(
						crossing.Id, [&](const ecs::Entity *entities, const void *, size_t rows) {
							for (size_t row = 0; row < rows; ++row)
								carriers.push_back(entities[row].Id);
						}
					);
					// Tables hand rows back in id order unless the world churned.
					if (!std::is_sorted(carriers.begin(), carriers.end()))
						std::sort(carriers.begin(), carriers.end());
				}
				std::set_difference(
					crossing.Carriers.begin(),
					crossing.Carriers.end(),
					carriers.begin(),
					carriers.end(),
					std::back_inserter(crossing.Removed)
				);
				const size_t slot = static_cast<size_t>(&crossing - Crossings.data());
				if (Detection[slot] == ChangeDetection::Signature && crossing.Descriptor->Size == 0) {
					std::set_difference(
						carriers.begin(),
						carriers.end(),
						crossing.Carriers.begin(),
						crossing.Carriers.end(),
						std::back_inserter(Signatures[slot].Changed)
					);
				}
				crossing.Carriers.swap(carriers);
				crossing.CarrierStoreIdentity = store.Identity();
				crossing.CarrierRows = membership;
			}
			if (crossing.Attributes) {
				// Read through the table's journal rather than encoded whole:
				// what changed is the rows, and what a client is sent is too.
				const bool present = store.ResourceById(crossing.Id) != nullptr;
				crossing.ResourceChanged =
					crossing.ResourceStoreIdentity != store.Identity() || crossing.ResourcePresent != present;
				crossing.ResourcePresent = present;
				crossing.ResourceStoreIdentity = store.Identity();
				crossing.ResourceBytes.clear();
				SurveyAttributes(store, crossing);
			} else if (crossing.Resource) {
				const void *value = store.ResourceById(crossing.Id);
				const bool present = value != nullptr;
				std::vector<std::byte> bytes;
				if (current && current->Resource)
					bytes = current->ResourceBytes;
				else if (present) {
					core::ByteWriter encoded;
					WriteValue(encoded, *crossing.Descriptor, value);
					bytes = encoded.TakeBytes();
				}
				crossing.ResourceChanged = crossing.ResourceStoreIdentity != store.Identity() ||
										   crossing.ResourcePresent != present ||
										   crossing.ResourceBytes != bytes;
				crossing.ResourceBytes.swap(bytes);
				crossing.ResourcePresent = present;
				crossing.ResourceStoreIdentity = store.Identity();
			}
		}
		{
			ENGINE_PROFILE_CAT("Authority::GatherChanged", core::ProfileCategory::Network);

			// **What moved is a fact about the world, not about a client, so it
			// is collected once.** `BuildComponents` used to call
			// `Store::EachConstChangedRuns` per slot per *client* - a walk of the
			// archetype tables, a deferral scope and a query plan, all to hand
			// back the identical runs it had handed back for the previous
			// client. Two hundred clients over two dozen slots is nine thousand
			// walks a tick where two dozen answer the same question.
			//
			// It is also what makes the per-client loop reach the store through
			// nothing but `Alive`, `HasComponent` and `GetComponent`, which are
			// `const` and take no affinity - the run walk is the one call in
			// that loop that `Store::RequireOwningThread` would have aborted on
			// a worker.
			//
			// A signed slot has no runs here: it carries its changed ids in
			// `Signature::Changed`, which `Resign` has just rebuilt.
			for (size_t slot = 0; slot < Crossings.size(); slot++) {
				Crossing &crossing = Crossings[slot];
				if (!crossing.Sendable || Detection[slot] != ChangeDetection::Observed) {
					continue;
				}

				if (!crossing.Resource && store.ComponentMutationEscaped(crossing.Id) &&
					crossing.Descriptor->Size > 0) {
					const Signature &signature = Signatures[slot];
					// `Changed` is sorted and rows usually arrive in id order, so
					// a forward cursor answers most rows in a step or two; a row
					// below the cursor searches the whole list again.
					auto cursor = signature.Changed.begin();
					for (const ColumnRun &run : signature.Runs) {
						size_t row = 0;
						while (row < run.Rows) {
							const auto changed = [&](size_t at) {
								const uint64_t id = run.Entities[at].Id;
								const auto end = signature.Changed.end();
								if (cursor != signature.Changed.begin() && *std::prev(cursor) >= id) {
									cursor = std::lower_bound(signature.Changed.begin(), end, id);
								} else {
									for (int step = 0; step < 8 && cursor != end && *cursor < id; ++step)
										++cursor;
									if (cursor != end && *cursor < id)
										cursor = std::lower_bound(cursor, end, id);
								}
								return cursor != end && *cursor == id;
							};
							while (row < run.Rows && !changed(row))
								++row;
							const size_t first = row;
							while (row < run.Rows && changed(row))
								++row;
							if (row > first)
								crossing.Changed.push_back(
									{run.Entities + first, run.Values + first * signature.Stride, row - first}
								);
						}
					}
					crossing.ObservedStoreIdentity = store.Identity();
					crossing.ObservedVersion = store.ComponentChangeVersion(crossing.Id);
					continue;
				}

				const auto gather =
					[&crossing](const ecs::Entity *entities, const void *values, size_t rows) {
						crossing.Changed.push_back(
							ColumnRun{entities, static_cast<const std::byte *>(values), rows}
						);
					};
				const bool lostChanges =
					store.ComponentMutationEscaped(crossing.Id) ||
					crossing.ObservedStoreIdentity != store.Identity() ||
					store.ComponentClearedChangeVersion(crossing.Id) > crossing.ObservedVersion;
				if (!lostChanges && crossing.ObservedVersion == store.ComponentChangeVersion(crossing.Id))
					continue;
				bool gathered = false;
				for (Authority *source : shared) {
					for (size_t other = 0; other < source->Crossings.size(); ++other) {
						const Crossing &candidate = source->Crossings[other];
						if (!candidate.Sendable || candidate.Id != crossing.Id ||
							source->Detection[other] != ChangeDetection::Observed ||
							(!candidate.ObservedFull && (lostChanges || candidate.Changed.empty())))
							continue;
						crossing.Changed = candidate.Changed;
						crossing.ObservedFull = candidate.ObservedFull;
						gathered = true;
						break;
					}
					if (gathered) break;
				}
				if (!gathered) {
					if (lostChanges)
						store.EachConstRuns(crossing.Id, gather);
					else
						store.EachConstChangedRuns(crossing.Id, gather);
					crossing.ObservedFull = lostChanges;
				}
				crossing.ObservedStoreIdentity = store.Identity();
				crossing.ObservedVersion = store.ComponentChangeVersion(crossing.Id);
			}
		}
		GatherRows(store, shared);
	}

	uint32_t Authority::BearingSlotOf(uint64_t id, size_t &cursor) const {
		if (cursor > 0 && (cursor >= Bearing.size() || Bearing[cursor] > id)) cursor = 0;
		cursor = GallopTo(Bearing, cursor, id, std::identity{});
		return cursor < Bearing.size() && Bearing[cursor] == id ? static_cast<uint32_t>(cursor) : NO_SEAT;
	}

	void Authority::EncodeRows(Crossing &crossing) const {
		const ecs::TypeDescriptor &descriptor = *crossing.Descriptor;
		if (crossing.Rows.empty() || descriptor.Size == 0) return;
		const size_t rows = crossing.Rows.size();
		const size_t blocks = (rows + ENCODE_GRAIN - 1) / ENCODE_GRAIN;
		crossing.Encoded.resize(rows);
		if (crossing.EncodedBlocks.size() < blocks) crossing.EncodedBlocks.resize(blocks);

		// A row's bytes and its place in its block depend on the rows alone, so
		// they are the same however the blocks are split.
		const auto fill = [this, rows, &crossing, &descriptor](size_t begin, size_t end) {
			core::ByteWriter bounded(0, RowRoom(Settings_.ChunkBytes));
			for (size_t block = begin; block < end; block++) {
				core::ByteWriter &into = crossing.EncodedBlocks[block];
				into.Clear();
				const size_t last = std::min(rows, (block + 1) * ENCODE_GRAIN);
				for (size_t row = block * ENCODE_GRAIN; row < last; row++) {
					EncodedRow &encoded = crossing.Encoded[row];
					encoded.Offset = static_cast<uint32_t>(into.Size());
					encoded.Fits = true;
					if (VariesInLength(descriptor)) {
						encoded.Fits = WriteBounded(bounded, descriptor, crossing.Rows[row].Value);
						if (encoded.Fits) into.WriteRaw(bounded.Bytes().data(), bounded.Bytes().size());
					} else {
						WriteValue(into, descriptor, crossing.Rows[row].Value);
					}
					encoded.Bytes = static_cast<uint32_t>(into.Size()) - encoded.Offset;
				}
			}
		};
		const parallel::Jobs::Itemised itemised;
		parallel::Jobs::For(blocks, 1, fill);
	}

	void Authority::GatherRows(ecs::Store &store, std::span<Authority *const> shared) {
		ENGINE_PROFILE_CAT("Authority::GatherRows", core::ProfileCategory::Network);
		ENGINE_DELTA("replication.rows.gather");

		// **Written once where the clients are published on workers anyway.** A
		// codec has to stand a worker there already, and with that many clients a
		// row that none of them is shown costs less than each writing its own.
		// One that is still owed a blob is sent no rows.
		const auto takesRows = [](const Client &client) {
			return client.Live && client.AppliedRevision != 0 && Owed(client) == 0;
		};
		const size_t taking = static_cast<size_t>(std::ranges::count_if(Clients, takesRows));
		const bool once = taking != 0 && taking >= Settings_.ParallelClientThreshold;

		const auto place = [this](Crossing &crossing) {
			size_t cursor = 0;
			for (ChangedRow &row : crossing.Rows)
				row.BearingSlot = BearingSlotOf(row.Entity, cursor);
		};

		for (size_t slot = 0; slot < Crossings.size(); slot++) {
			Crossing &crossing = Crossings[slot];
			if (crossing.Attributes) {
				place(crossing);
				continue;
			}
			crossing.Rows.clear();
			crossing.Codes.clear();
			crossing.Encoded.clear();
			if (!crossing.Sendable || crossing.Resource) continue;

			const std::span<const ecs::ComponentId> suppressors =
				slot < ResolvedSuppressors.size()
					? std::span<const ecs::ComponentId>(ResolvedSuppressors[slot])
					: std::span<const ecs::ComponentId>();
			const bool poses = crossing.Pose && Detection[slot] == ChangeDetection::Observed;
			crossing.Rests = poses && crossing.Descriptor->Wire.WriteExact != nullptr;
			// What this authority knew was of another world.
			if (crossing.Rests && RestsIdentity != store.Identity()) {
				Rests.clear();
				RestsIdentity = store.Identity();
			}

			// Another authority over this store has already encoded the same rows.
			bool copied = false;
			for (size_t at = 0; poses && !copied && at < shared.size(); ++at) {
				const Authority *source = shared[at];
				if (source == this) continue;
				for (size_t other = 0; other < source->Crossings.size() && !copied; ++other) {
					const Crossing &candidate = source->Crossings[other];
					const std::span<const ecs::ComponentId> theirs =
						other < source->ResolvedSuppressors.size()
							? std::span<const ecs::ComponentId>(source->ResolvedSuppressors[other])
							: std::span<const ecs::ComponentId>();
					if (!candidate.Pose || candidate.Id != crossing.Id ||
						!std::ranges::equal(theirs, suppressors) ||
						candidate.CodesIdentity != store.Identity() ||
						candidate.CodesVersion != crossing.ObservedVersion)
						continue;
					crossing.Rows = candidate.Rows;
					crossing.Codes = candidate.Codes;
					copied = true;
					if (!crossing.Rests) continue;
					// A row with a code goes by that code, whatever this authority thought.
					ReserveRests(crossing.Rows);
					for (size_t row = 0; row < crossing.Rows.size(); ++row) {
						const uint64_t entity = crossing.Rows[row].Entity;
						RestAt(entity) = {entity, ObservationRound, !HasPoseCode(crossing.Codes[row])};
					}
				}
			}

			if (!copied) {
				SuppressorCheck suppressed(store, suppressors);
				const auto add = [&](ecs::Entity entity, const void *value) {
					if (value == nullptr) return;
					if (suppressed(entity)) return;
					crossing.Rows.push_back({entity.Id, static_cast<const std::byte *>(value)});
				};
				if (Detection[slot] == ChangeDetection::Signature) {
					for (const uint64_t changed : Signatures[slot].Changed)
						add(ecs::Entity{changed}, store.GetComponent(ecs::Entity{changed}, crossing.Id));
				} else {
					for (const ColumnRun &run : crossing.Changed)
						for (size_t row = 0; row < run.Rows; row++)
							add(run.Entities[row], run.Values + row * crossing.Descriptor->Size);
				}

				if (crossing.Rests) AddRested(store, crossing, suppressors);

				// Tables hand rows back in id order unless the world churned.
				const auto byEntity = [](const ChangedRow &left, const ChangedRow &right) {
					return left.Entity < right.Entity;
				};
				if (!std::is_sorted(crossing.Rows.begin(), crossing.Rows.end(), byEntity))
					std::sort(crossing.Rows.begin(), crossing.Rows.end(), byEntity);
				// One that moves on in the round it was found at rest was named twice.
				if (crossing.Rests) {
					const auto same = std::ranges::unique(crossing.Rows, {}, &ChangedRow::Entity);
					crossing.Rows.erase(same.begin(), same.end());
				}

				if (poses) {
					if (crossing.Rests) ReserveRests(crossing.Rows);
					const bool few = crossing.Rows.size() <= MAXIMUM_EXACT_STARTS;
					// Each row writes only its own code, so the codes are the same
					// however the rows are split. About 24 ns a row on one thread:
					// StressPhysics moves 100,000 bodies a tick, 2.4 ms of encoding.
					crossing.Codes.resize(crossing.Rows.size());
					const ecs::TypeDescriptor &descriptor = *crossing.Descriptor;
					parallel::Jobs::For(
						crossing.Rows.size(),
						POSE_ENCODE_GRAIN,
						[this, few, &crossing, &descriptor](size_t begin, size_t end) {
							for (size_t row = begin; row < end; row++) {
								const ChangedRow &changed = crossing.Rows[row];
								bool exact = false;
								if (crossing.Rests) {
									PoseRest &rest = RestAt(changed.Entity);
									const bool known = rest.Entity == changed.Entity;
									const bool rested = known && rest.ChangedAt == ObservationRound;
									const bool stood =
										!known || ObservationRound - rest.ChangedAt > REST_ROUNDS;
									exact = rested ? rest.Exact : few && stood;
									rest = {changed.Entity, ObservationRound, exact};
								}
								EncodePose(descriptor, changed.Value, exact, crossing.Codes[row]);
							}
						}
					);
				}
			}
			if (poses) {
				crossing.CodesIdentity = store.Identity();
				crossing.CodesVersion = crossing.ObservedVersion;
			} else if (once) {
				EncodeRows(crossing);
			}
			place(crossing);
		}
	}

	// Signs one slot: hashes its gathered runs, merges against last tick, and
	// records what moved.
	//
	// **Touches nothing outside the signature it is given**, which is what makes
	// it safe to run a dozen of these at once. It reads the store's columns
	// through the pointers `Resign`'s first pass collected and writes only into
	// this slot.
	void Authority::SignSlot(Signature &signature) {
		const auto began = std::chrono::steady_clock::now();
		const auto finish = [&] {
			signature.Milliseconds = static_cast<float>(
				std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count()
			);
		};
		const bool stood = HoldsRowsOf(signature);
		if (stood && signature.HeldValues.size() == signature.HeldRows.size() * signature.Stride) {
			SignWrittenRows(signature);
			return finish();
		}

		signature.Hashed.clear();
		core::ByteWriter crossing;
		for (const ColumnRun &run : signature.Runs) {
			for (size_t row = 0; row < run.Rows; row++) {
				const std::byte *value = run.Values + row * signature.Stride;
				if (signature.Crosses == nullptr) {
					signature.Hashed.emplace_back(run.Entities[row].Id, HashBytes(value, signature.Stride));
					continue;
				}
				crossing.Clear();
				signature.Crosses(crossing, value, 1);
				signature.Hashed.emplace_back(
					run.Entities[row].Id, HashBytes(crossing.Bytes().data(), crossing.Bytes().size())
				);
			}
		}

		// `EachConstRuns` visits table by table, not id order, and the merge below
		// needs id order to walk `signature.Hashes` alongside it.
		//
		// On the entity id alone rather than on the whole pair. Ids are unique
		// within this list, so the hash beside one is never reached as a
		// tie-break - and the default comparison for a pair loads and compares
		// it anyway, on every comparison of the sort.
		//
		// **Tested for order before being put in it, because most ticks are
		// already in order.** A table holds its rows in the order the entities
		// arrived and tables are visited in id order, so a scene that has not
		// created or destroyed anything since it was built hands this back
		// ascending - and a sort would spend a few thousand comparisons
		// discovering that. The test is one linear pass with no swaps and no
		// recursion; a world that has churned pays it on top of a sort it was
		// paying anyway.
		const auto byId = [](const std::pair<uint64_t, uint64_t> &left,
							 const std::pair<uint64_t, uint64_t> &right) { return left.first < right.first; };
		if (!std::is_sorted(signature.Hashed.begin(), signature.Hashed.end(), byId)) {
			std::sort(signature.Hashed.begin(), signature.Hashed.end(), byId);
		}

		CompareSignature(signature);
		// The values are worth a copy where the rows stay and most are as they were. Where some
		// come and go in every tick the copy would be thrown away each time, and where all of them
		// move it is one more thing to read.
		if (signature.Restless > 0) signature.Restless--;
		const bool holds = stood && signature.Restless == 0;
		for (const ColumnRun &run : signature.Runs) {
			signature.HeldRows.insert(signature.HeldRows.end(), run.Entities, run.Entities + run.Rows);
			if (holds)
				signature.HeldValues.insert(
					signature.HeldValues.end(), run.Values, run.Values + run.Rows * signature.Stride
				);
		}
		finish();
	}

	bool Authority::HoldsRowsOf(const Signature &signature) {
		size_t rows = 0;
		for (const ColumnRun &run : signature.Runs) {
			if (rows + run.Rows > signature.HeldRows.size() ||
				std::memcmp(signature.HeldRows.data() + rows, run.Entities, run.Rows * sizeof(ecs::Entity)) !=
					0)
				return false;
			rows += run.Rows;
		}
		return rows != 0 && rows == signature.HeldRows.size();
	}

	void Authority::SignWrittenRows(Signature &signature) {
		const size_t stride = signature.Stride;
		// Equal bytes have the hash they had, so only a row that was written is hashed.
		constexpr size_t BLOCK = 64;
		core::ByteWriter crossing;
		signature.Hashed.clear();
		size_t held = 0, cursor = 0;
		for (const ColumnRun &run : signature.Runs) {
			for (size_t first = 0; first < run.Rows; first += BLOCK) {
				const size_t last = std::min(first + BLOCK, run.Rows);
				std::byte *const kept = signature.HeldValues.data() + (held + first) * stride;
				const std::byte *const values = run.Values + first * stride;
				if (std::memcmp(kept, values, (last - first) * stride) == 0) continue;
				for (size_t row = first; row < last; row++) {
					const std::byte *const value = run.Values + row * stride;
					if (std::memcmp(kept + (row - first) * stride, value, stride) == 0) continue;
					std::span<const std::byte> signs(value, stride);
					if (signature.Crosses != nullptr) {
						crossing.Clear();
						signature.Crosses(crossing, value, 1);
						signs = crossing.Bytes();
					}
					const uint64_t entity = run.Entities[row].Id;
					const uint64_t hash = HashBytes(signs.data(), signs.size());
					// Rows are mostly in the order of their ids. One before the last looks from the start.
					if (cursor >= signature.Hashes.size() || signature.Hashes[cursor].first > entity)
						cursor = 0;
					cursor = GallopTo(signature.Hashes, cursor, entity, [](const auto &pair) {
						return pair.first;
					});
					uint64_t &known = signature.Hashes[cursor].second;
					if (known != hash) signature.Hashed.emplace_back(entity, std::exchange(known, hash));
				}
				std::memcpy(kept, values, (last - first) * stride);
			}
			held += run.Rows;
		}
		if (!std::ranges::is_sorted(signature.Hashed)) std::ranges::sort(signature.Hashed);
		for (const auto &[entity, before] : signature.Hashed)
			signature.Changed.push_back(entity);
		signature.Complete = true;
		if (signature.Hashed.size() * 4 > signature.HeldRows.size()) {
			signature.Restless = 60;
			signature.HeldValues.clear();
		}
	}

	void Authority::CompareSignature(Signature &signature) {
		// The hashes may come from another authority, and then nothing here holds their values.
		signature.HeldRows.clear();
		signature.HeldValues.clear();
		// A merge against `Hashed`, which is now sorted the same way
		// `signature.Hashes` already is. `previous` only ever moves forward, so
		// an entity the candidate set skipped past departed since last tick and
		// is absent from the new hashes already gathered above.
		size_t previous = 0;
		for (const auto &[id64, hash] : signature.Hashed) {
			while (previous < signature.Hashes.size() && signature.Hashes[previous].first < id64) {
				previous++;
			}

			const bool known = previous < signature.Hashes.size() && signature.Hashes[previous].first == id64;
			if (!known || signature.Hashes[previous].second != hash) {
				signature.Changed.push_back(id64);
			}
		}
		signature.Hashes.swap(signature.Hashed);
		signature.Complete = true;
	}

	void Authority::GatherSignatures(ecs::Store &store, std::span<Authority *const> shared) {
		// --- what to sign, on the thread that owns the store -----------------
		//
		// `Store::EachConstRuns` walks the archetype tables and may only be called by
		// the owning thread, so this pass collects the column blocks and the
		// next one does the work. Gathering is a handful of table lookups a
		// slot; signing is every carrier of every signed component, which at
		// twelve thousand parts was measured as a dozen even costs of about
		// 0.3 ms and most of `Authority::Publish`.
		ResignWork.clear();

		for (size_t slot = 0; slot < Components.size(); slot++) {
			const bool escapedObserved = Detection[slot] == ChangeDetection::Observed &&
										 !Crossings[slot].Resource && Crossings[slot].Id.IsValid() &&
										 store.ComponentMutationEscaped(Crossings[slot].Id);
			if (!Enabled[slot] || (Detection[slot] != ChangeDetection::Signature && !escapedObserved)) {
				continue;
			}

			Signature &signature = Signatures[slot];
			signature.Changed.clear();
			signature.SharedSource = nullptr;
			signature.Runs.clear();
			signature.Milliseconds = 0.0f;

			// Resolved by `Survey` a moment ago rather than looked up again
			// here: both registry calls take its process-wide mutex, and this
			// loop runs once per signed slot per tick.
			const Crossing &crossing = Crossings[slot];
			if (!crossing.Id.IsValid() || !crossing.Sendable) {
				continue;
			}

			const ecs::ComponentId id = crossing.Id;
			const ecs::TypeDescriptor &descriptor = *crossing.Descriptor;
			if (descriptor.Size == 0) {
				continue;
			}

			if (!descriptor.Trivial && !escapedObserved) {
				ENGINE_WARN(
					"replication: '{}' is not trivially copyable and cannot be signed; "
					"observe it instead.",
					Components[slot].Text()
				);
				continue;
			}

			// This slot's actual carriers - not `Bearing` filtered down to them
			// and not read back through `GetComponent`. `Bearing` is the union
			// of every replicated component's carriers, and a scene usually
			// declares far more replicated component types than any one entity
			// has: walking `Bearing` here would spend a miss on every entity
			// that does not happen to carry *this* component. `EachConstRuns` visits
			// only the archetype tables that do, chunk by chunk, and hands back
			// the raw column alongside the entities - so a component nothing in
			// the scene carries costs one table lookup and touches no entity at
			// all, and hashing a populated one reads contiguous memory instead
			// of paying a directory lookup and an archetype fetch per entity.
			const uint64_t mutation = store.ComponentMutationVersion(id);
			if (signature.Complete && signature.StoreIdentity == store.Identity() &&
				signature.SourceId == id && signature.MutationVersion == mutation &&
				!store.ComponentMutationEscaped(id)) {
				Stats_.ReusedSignatures++;
				continue;
			}
			const uint64_t revisionStore = signature.StoreIdentity;
			signature.Complete = false;
			signature.StoreIdentity = store.Identity();
			signature.SourceId = id;
			signature.MutationVersion = mutation;
			signature.Stride = descriptor.Size;
			signature.Crosses = descriptor.Wire.Present() && descriptor.Wire.WriteExact == nullptr
									? descriptor.Wire.Write
									: nullptr;
			for (Authority *source : shared) {
				for (size_t other = 0; other < source->Crossings.size(); ++other) {
					const bool sourceSigns =
						(source->Detection[other] == ChangeDetection::Signature && descriptor.Trivial) ||
						(source->Detection[other] == ChangeDetection::Observed &&
						 !source->Crossings[other].Resource && store.ComponentMutationEscaped(id));
					if (source->Crossings[other].Id != id || !sourceSigns ||
						!source->Crossings[other].Sendable)
						continue;
					Signature &candidate = source->Signatures[other];
					if (candidate.StoreIdentity != store.Identity() || candidate.SourceId != id ||
						candidate.MutationVersion != mutation)
						continue;
					signature.SharedSource = candidate.SharedSource ? candidate.SharedSource : &candidate;
					break;
				}
				if (signature.SharedSource) break;
			}
			if (signature.SharedSource) {
				signature.Runs = signature.SharedSource->Runs;
				continue;
			}
			store.EachConstRuns(id, [&](const ecs::Entity *entities, const void *values, size_t rows) {
				Stats_.SignedRows += rows;
				if (descriptor.Trivial) Stats_.SignedBytes += rows * signature.Stride;
				signature.Runs.push_back(ColumnRun{entities, static_cast<const std::byte *>(values), rows});
			});

			if (!descriptor.Trivial) {
				// Codecs may depend on the owning thread. Only trivial source bytes
				// are handed to the signing workers.
				const auto began = std::chrono::steady_clock::now();
				signature.Hashed.clear();
				core::ByteWriter encoded;
				// A type that names its content revision is signed by that
				// revision and never encoded here: the key moves whenever the
				// encoded bytes would, so comparing keys finds the same changed
				// rows as comparing hashes of the bytes. Encoding whole meshes
				// every tick to hash them was most of a Planet tick, and in
				// ClothBench Play 6.6 ms a tick for cloth that moves every tick.
				// Keys from another store mean nothing here, so a new store
				// reports every row once.
				const auto revisionOf = descriptor.ContentRevision;
				if (revisionOf != nullptr && revisionStore != store.Identity()) signature.Hashes.clear();
				for (const ColumnRun &run : signature.Runs) {
					for (size_t row = 0; row < run.Rows; ++row) {
						// A predicted row is never sent, so it is not encoded either.
						if (ecs::Store::IsPredicted(run.Entities[row])) continue;
						const void *value = run.Values + row * signature.Stride;
						const uint64_t entity = run.Entities[row].Id;
						if (revisionOf != nullptr) {
							signature.Hashed.emplace_back(entity, revisionOf(value));
							continue;
						}
						encoded.Clear();
						WriteValue(encoded, descriptor, value);
						Stats_.SignedBytes += encoded.Bytes().size();
						signature.Hashed.emplace_back(
							entity, HashBytes(encoded.Bytes().data(), encoded.Bytes().size())
						);
					}
				}
				std::sort(signature.Hashed.begin(), signature.Hashed.end());
				CompareSignature(signature);
				// Named by component, as the workers' slots are, so the graph
				// says which escaped type `Resign::gather` spent its time on.
				core::FrameGraph::ReportNamed(
					"Authority::Resign::encode",
					Components[slot].Text(),
					core::ProfileCategory::Network,
					static_cast<float>(
						std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began)
							.count()
					)
				);
			} else
				ResignWork.push_back(slot);
		}
	}

	void Authority::SignSignatures() {
		// --- the signing, spread across whatever workers there are -----------
		//
		// A grain of one because a slot is the unit: they are within a factor of
		// two of each other in cost, and a component nothing carries returns
		// immediately. Inside another batch `Jobs::For` shares the span with
		// whichever workers are idle, and with none idle or serial compute forced
		// it runs inline. A slot writes only its own signature, so the result is
		// the same either way.
		{
			ENGINE_PROFILE_CAT("Authority::Resign::sign", core::ProfileCategory::Network);
			const parallel::Jobs::Itemised itemised;
			parallel::Jobs::For(ResignWork.size(), 1, [this](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					SignSlot(Signatures[ResignWork[at]]);
				}
			});
		}

		ReportSignatures();
	}

	void Authority::ReportSignatures() {
		// Every row whose bytes were hashed to find those that moved. A component that somebody holds
		// a pointer to is hashed whole each time.
		if (core::DeltaProfile::IsEnabled() && !ResignWork.empty()) {
			size_t rows = 0, moved = 0;
			for (const size_t slot : ResignWork) {
				rows += Signatures[slot].Hashes.size();
				moved += Signatures[slot].Changed.size();
			}
			ENGINE_DELTA_ROWS("replication.rows.sign", rows, moved);
		}
		static const core::LogCategory rowTrace("replication-row");
		if (rowTrace.Enabled(core::LogLevel::Trace)) {
			for (const size_t slot : ResignWork) {
				if (Components[slot].Text() != "scene.Humanoid") continue;
				const auto &signature = Signatures[slot];
				for (const auto entity : signature.Changed) {
					const auto hashOf = [entity](const auto &rows) {
						const auto found = std::lower_bound(
							rows.begin(), rows.end(), entity, [](const auto &row, uint64_t id) {
								return row.first < id;
							}
						);
						return found != rows.end() && found->first == entity ? found->second : uint64_t{0};
					};
					ENGINE_LOG(
						core::LogLevel::Trace,
						"replication-row",
						"stage=detect authority={} entity={} before={} after={}",
						static_cast<const void *>(this),
						entity,
						hashOf(signature.Hashed),
						hashOf(signature.Hashes)
					);
				}
			}
		}
		// --- the per-component rows, put back on the graph -------------------
		//
		// A span opened by a worker is dropped, so the breakdown is reported
		// here instead, from the timings the workers took. Same rows, same
		// names, same category as when this was a loop with a span in it.
		for (const size_t slot : ResignWork) {
			core::FrameGraph::ReportNamed(
				"Authority::Resign::slot",
				Components[slot].Text(),
				core::ProfileCategory::Network,
				Signatures[slot].Milliseconds
			);
		}
	}

	size_t Authority::Owed(const Client &client) {
		if (client.SchemaIndex < client.Schemas.size()) {
			size_t bytes = 0;
			for (size_t index = client.SchemaIndex; index < client.Schemas.size(); ++index)
				bytes +=
					client.Schemas[index].Definition.Bytes.size() - client.Schemas[index].Definition.Sent;
			if (bytes > 0) return bytes;
		}
		size_t owed = 0;
		for (const Staged &staged : client.Snapshots) {
			owed += staged.Bytes.size() - staged.Sent;
		}
		return owed;
	}

	struct Authority::Image {
		// What the blob holds. Two requests that agree on these get one image.
		//@{
		std::vector<ecs::Entity> Entities;
		std::optional<std::vector<ecs::Entity>> ResourceOwners;
		bool Overlay = false;
		//@}

		// The rows as a client would decode them, until they are written.
		std::unique_ptr<ecs::Store> Copy;

		// Empty means the world could not be written at all: a `Save` of a store
		// with nothing in it still writes a header.
		std::vector<std::byte> Bytes;

		// What each resource slot of the copy encodes to. A resource may have
		// changed since the offer that queued it.
		std::vector<std::optional<uint64_t>> ResourceHashes;

		// Clients that have yet to take the bytes.
		size_t Uses = 0;

		// Hands one client the bytes, which the last one takes whole.
		std::vector<std::byte> Take() {
			return --Uses == 0 ? std::move(Bytes) : Bytes;
		}
	};

	// One client that owes snapshot bytes in this publish.
	struct Authority::StagedClient {
		uint32_t Index = 0;
		// Images by index, or `NOWHERE` for a client that is part way through a
		// blob taken earlier.
		//@{
		size_t World = NOWHERE;
		size_t Preface = NOWHERE;
		size_t Slice = NOWHERE;
		//@}
		// Whether the slice carries resources too.
		bool Resources = false;
		// What the client may see, for a join and for a slice with resources.
		std::vector<ecs::Entity> Visible;
	};

	struct Authority::ImageSet {
		std::vector<Image> Made;
		std::vector<StagedClient> Clients;
		// The children of a parent that a slice was cut from, and from the second slice on the
		// place of each: a world's ground is one parent with a child for every region of it.
		struct Family {
			std::vector<ecs::Entity> Children;
			std::unordered_map<ecs::Entity, uint32_t> Places;
		};
		std::unordered_map<ecs::Entity, Family> Families;
	};

	size_t Authority::StageImage(
		ImageSet &images,
		ecs::Store &store,
		std::span<const ecs::Entity> entities,
		bool overlay,
		std::optional<std::span<const ecs::Entity>> resourceOwners
	) const {
		// Clients that stand together join and fall behind together, and what they
		// are owed is then the same bytes.
		for (size_t at = 0; at < images.Made.size(); at++) {
			Image &made = images.Made[at];
			if (made.Overlay != overlay || made.ResourceOwners.has_value() != resourceOwners.has_value() ||
				!std::ranges::equal(made.Entities, entities) ||
				(resourceOwners.has_value() && !std::ranges::equal(*made.ResourceOwners, *resourceOwners)))
				continue;
			made.Uses++;
			return at;
		}

		// **Copied on the owner and written on a worker.** Reading the world takes
		// the thread that owns it. Writing and compressing the copy takes most of
		// the time and touches nothing else.
		ENGINE_PROFILE_CAT("Authority::CopyImage", core::ProfileCategory::Network);
		ENGINE_DELTA("replication.images.copy");
		Image image;
		image.Entities.assign(entities.begin(), entities.end());
		if (resourceOwners.has_value())
			image.ResourceOwners.emplace(resourceOwners->begin(), resourceOwners->end());
		image.Overlay = overlay;
		image.Uses = 1;
		image.Copy = std::make_unique<ecs::Store>("replica");
		CopyImage(images, *image.Copy, store, entities, overlay, resourceOwners);
		images.Made.push_back(std::move(image));
		return images.Made.size() - 1;
	}

	void Authority::CopyImage(
		ImageSet &images,
		ecs::Store &into,
		ecs::Store &store,
		std::span<const ecs::Entity> entities,
		bool overlay,
		std::optional<std::span<const ecs::Entity>> resourceOwners
	) const {
		// Or one instance of a high block would stand for every slot below it.
		if (store.HandlesSplit()) (void)into.SplitHandles(0);

		// `Survey` resolved every slot a moment ago and warned about the ones
		// this process does not register, so this takes its answers rather than
		// asking the registry again per component per join.
		const ecs::ComponentId hierarchyId = ecs::Components::Of<ecs::Hierarchy>();
		std::vector<ecs::ComponentId> kept;
		std::vector<const Crossing *> crossingOf;
		for (const Crossing &crossing : Crossings) {
			if (!crossing.Id.IsValid() || (crossing.Description != nullptr && crossing.Definition.empty()))
				continue;
			kept.push_back(crossing.Id);
			if (crossingOf.size() <= crossing.Id.Index) crossingOf.resize(crossing.Id.Index + 1, nullptr);
			crossingOf[crossing.Id.Index] = &crossing;
		}

		core::ByteWriter compact;
		into.CopyRowsFrom(
			store, entities, kept, [&](ecs::ComponentId id, ecs::Entity entity, const void *from, void *to) {
				if (id == hierarchyId) {
					// A slice names the live receiver's parent, which may be absent
					// here. The receiver rebuilds links without replacing child
					// indexes. A whole world is linked below instead.
					if (overlay)
						static_cast<ecs::Hierarchy *>(to)->Parent =
							static_cast<const ecs::Hierarchy *>(from)->Parent;
					return true;
				}
				const Crossing &crossing = *crossingOf[id.Index];
				const ecs::TypeDescriptor &descriptor = *crossing.Descriptor;
				if (!descriptor.Wire.Present() || descriptor.Size == 0) return false;
				compact.Clear();
				WriteValue(compact, descriptor, from, StandsExact(crossing, entity));
				core::ByteReader reader(compact.Bytes());
				// A join takes along what the form leaves out, so its first frame has it.
				if (descriptor.Trivial) std::memcpy(to, from, descriptor.Size);
				descriptor.Wire.Read(reader, to, 1);
				return true;
			}
		);

		// **The tree is built, not copied, for `WriteComponents`' reason.**
		// `ecs.Hierarchy` crosses as a parent handle alone, so a snapshot that
		// copied the component would carry a node with no child list and the far
		// side would load a world whose parents have no children. Every row is
		// here by now, so the parent of anything in this set is too.
		if (!overlay && crossingOf.size() > hierarchyId.Index && crossingOf[hierarchyId.Index] != nullptr) {
			for (const ecs::Entity entity : entities)
				if (const auto *node = store.Get<ecs::Hierarchy>(entity))
					(void)into.SetParent(entity, node->Parent);
		}

		if (overlay) {
			// Preserve selected siblings' authored order, including gaps occupied
			// by omitted rows. Each live parent is walked once per publish.
			std::unordered_map<ecs::Entity, std::vector<ecs::Entity>> selected;
			for (const ecs::Entity entity : entities)
				if (const auto *node = into.Get<ecs::Hierarchy>(entity);
					node != nullptr && node->Parent != ecs::NULL_ENTITY)
					selected[node->Parent].push_back(entity);
			for (auto &[parent, children] : selected) {
				auto [held, fresh] = images.Families.try_emplace(parent);
				ImageSet::Family &family = held->second;
				if (fresh) {
					store.EachChild(parent, [&](ecs::Entity child) { family.Children.push_back(child); });
					children.clear();
					for (const ecs::Entity child : family.Children)
						if (into.Has<ecs::Hierarchy>(child)) children.push_back(child);
				} else {
					if (family.Places.empty())
						for (const ecs::Entity child : family.Children)
							family.Places.emplace(child, uint32_t(family.Places.size()));
					std::erase_if(children, [&](ecs::Entity child) {
						return !family.Places.contains(child);
					});
					std::ranges::sort(children, {}, [&](ecs::Entity child) {
						return family.Places.at(child);
					});
					children.erase(std::ranges::unique(children).begin(), children.end());
				}
				for (size_t at = 1; at < children.size(); ++at) {
					into.GetMutable<ecs::Hierarchy>(children[at])->PreviousSibling = children[at - 1];
					into.GetMutable<ecs::Hierarchy>(children[at - 1])->NextSibling = children[at];
				}
			}
		}

		// Entity slices omit resources: replacing an attribute table selected
		// from one oversized script would erase every other owner's attributes.
		// Resource overlays select the complete current visible owner set.
		for (const Crossing &crossing : Crossings) {
			if (overlay && !resourceOwners.has_value()) continue;
			if (!crossing.Sendable || !crossing.Resource) continue;
			const void *value = store.ResourceById(crossing.Id);
			if (value == nullptr) continue;
			if (crossing.Id == ecs::Components::Assigned<ecs::AttributeTable>()) {
				const auto selected = ecs::SelectAttributes(store, resourceOwners.value_or(entities));
				into.SetResource(selected);
			} else
				into.SetResourceById(crossing.Id, value);
		}
	}

	void Authority::PackImage(Image &image) const {
		core::ByteWriter writer;
		if (image.Copy->Save(writer)) {
			image.ResourceHashes.assign(Crossings.size(), std::nullopt);
			for (size_t slot = 0; slot < Crossings.size(); ++slot) {
				const Crossing &crossing = Crossings[slot];
				if (!crossing.Sendable || !crossing.Resource) continue;
				if (const void *value = image.Copy->ResourceById(crossing.Id)) {
					core::ByteWriter encoded;
					WriteValue(encoded, *crossing.Descriptor, value);
					image.ResourceHashes[slot] = HashBytes(encoded.Bytes().data(), encoded.Bytes().size());
				}
			}
			image.Bytes = PackSnapshot(writer.Bytes());
		}
		image.Copy.reset();
	}

	void Authority::PackImages(ImageSet &images) const {
		if (images.Made.empty()) return;
		ENGINE_PROFILE_CAT("Authority::PackImages", core::ProfileCategory::Network);
		ENGINE_DELTA("replication.images.pack");
		const parallel::Jobs::Itemised itemised;
		parallel::Jobs::For(
			images.Made.size(),
			1,
			[this, &images](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++)
					PackImage(images.Made[at]);
			},
			2
		);
	}

	void Authority::BeginSnapshot(
		Lane &lane, ClientId handle, Client &client, ecs::Store &store, ImageSet &images, StagedClient &into
	) {
		StageSchemas(client, store, lane.Visible);
		client.SchemaRevision = SchemaRevision;
		// **Both blobs are taken at one tick, from one world, in one call.** The
		// alternative - build the world's only once the preface has gone - would
		// give the two halves of a join two different ticks and a window in
		// which the world moved between them, which is a client whose first
		// complete view never existed.
		Preceding.clear();
		if (Preface) {
			for (const ecs::Entity entity : lane.Visible) {
				if (Preface(entity, store)) {
					Preceding.push_back(entity);
				}
			}
		}
		// The nearest visible entities join the preface, nearest first by
		// distance then id. Kept in `Visible` order inside the blob, which is
		// the order the rest of the preface already uses. A world no bigger
		// than the count arrives whole in its one blob, so it gets no preface.
		if (JoinNearness && JoinNearbyCount != 0 && lane.Visible.size() > JoinNearbyCount) {
			std::vector<std::pair<float, uint64_t>> near;
			near.reserve(lane.Visible.size());
			for (const ecs::Entity entity : lane.Visible) {
				const float distance = JoinNearness(handle, entity, store);
				if (std::isfinite(distance)) near.emplace_back(distance, entity.Id);
			}
			const size_t keep = std::min(JoinNearbyCount, near.size());
			std::partial_sort(near.begin(), near.begin() + static_cast<std::ptrdiff_t>(keep), near.end());
			near.resize(keep);
			std::vector<uint64_t> chosen;
			chosen.reserve(keep);
			for (const auto &[distance, id] : near)
				chosen.push_back(id);
			std::sort(chosen.begin(), chosen.end());
			std::vector<uint64_t> already;
			already.reserve(Preceding.size());
			for (const ecs::Entity entity : Preceding)
				already.push_back(entity.Id);
			std::sort(already.begin(), already.end());
			for (const ecs::Entity entity : lane.Visible) {
				if (std::binary_search(chosen.begin(), chosen.end(), entity.Id) &&
					!std::binary_search(already.begin(), already.end(), entity.Id))
					Preceding.push_back(entity);
			}
		}

		into.World = StageImage(images, store, lane.Visible);
		// Preface scripts may execute before the world stage. Their attributes
		// must arrive with their code, without trimming the resource to this slice.
		if (!Preceding.empty()) into.Preface = StageImage(images, store, Preceding, true, lane.Visible);
		into.Visible = lane.Visible;
	}

	void Authority::FinishSnapshot(
		Client &client, const ecs::Store &store, ImageSet &images, const StagedClient &staged, uint64_t tick
	) {
		Staged &preface = client.Snapshots[static_cast<size_t>(SnapshotStage::Preface)];
		Staged &world = client.Snapshots[static_cast<size_t>(SnapshotStage::World)];

		preface = Staged{};
		world = Staged{};

		client.OversizeResourceHashes = images.Made[staged.World].ResourceHashes;
		client.OversizeResourceHashes.resize(Components.size());
		world.Bytes = images.Made[staged.World].Take();
		if (world.Bytes.empty()) {
			ENGINE_ERROR("replication: the world cannot be snapshotted, so no client can join it.");
			return;
		}
		world.Tick = tick;
		world.Revision = ObservationRound;
		world.Origin = OriginOf(store);
		client.AwaitingSnapshotRevision = world.Revision;
		client.SnapshotRetryRound = 0;

		if (staged.Preface != NOWHERE) {
			// A preface that could not be written is dropped rather than
			// retried: it is the same components out of the same store the world
			// blob has just been written from, so a failure here is that
			// failure, and a join that arrives in one blob is better than one
			// that does not arrive.
			preface.Bytes = images.Made[staged.Preface].Take();
			preface.Tick = tick;
			preface.Revision = ObservationRound;
			preface.Origin = world.Origin;
		}

		client.Known.clear();
		for (const ecs::Entity entity : staged.Visible) {
			client.Known.insert(entity.Id);
		}
		client.KnownRevision++;
		client.StructureVisible = staged.Visible;
		client.StructureKnownRevision = client.KnownRevision;
		client.Said = ObservationRound;

		for (OutstandingSet &unconfirmed : client.Unconfirmed) {
			unconfirmed.Clear();
		}
		SettleAttributes(store, client, staged.Visible);
		// Every slot is bound again after a snapshot; a binding replaces
		// whatever the receiver held in that slot.
		ResetPoses(client);

		// Cleared here rather than where it is read: a world blob carries every
		// value at any size, so whatever the oversized list was asking for is
		// already in the bytes above.
		client.Oversize.clear();
	}

	void Authority::SurveyAttributes(ecs::Store &store, Crossing &crossing) {
		crossing.Rows.clear();
		const auto *table = store.Resource<ecs::AttributeTable>();
		if (table == nullptr) {
			if (AttributeJournal != 0) {
				AttributeJournal = 0;
				AttributeEpoch++;
			}
			return;
		}

		// **A table this authority has not read before is read whole, once.**
		// A copy, a load or another store carries revisions no client's
		// `AttributeAcked` was measured against, so the epoch moves and every
		// client is sent its rows again whole.
		AttributeIndices.clear();
		if (table->JournalId() != AttributeJournal || store.Identity() != AttributeStore) {
			for (const ecs::AttributeRow &row : table->Rows())
				AttributeIndices.push_back(row.Entity);
			AttributeJournal = table->JournalId();
			AttributeStore = store.Identity();
			AttributeEpoch++;
		} else {
			table->ChangedSince(AttributeCursor, AttributeIndices);
		}
		AttributeCursor = table->JournalCursor();

		// Filtered here once for every client, by the rule `SelectAttributes`
		// applies to a snapshot's table.
		for (const uint32_t index : AttributeIndices) {
			const ecs::Entity entity = store.LiveAt(index);
			if (entity == ecs::NULL_ENTITY || ecs::Store::IsPredicted(entity) ||
				ecs::IsClientLocalInstance(store, entity))
				continue;
			crossing.Rows.push_back({entity.Id});
		}
		std::sort(
			crossing.Rows.begin(), crossing.Rows.end(), [](const ChangedRow &left, const ChangedRow &right) {
				return left.Entity < right.Entity;
			}
		);
	}

	void Authority::SettleAttributes(
		const ecs::Store &store, Client &client, std::span<const ecs::Entity> carried
	) {
		client.AttributeAcked.clear();
		if (client.AttributeEpoch != AttributeEpoch) {
			// Entries offered against an older table would acknowledge
			// revisions that mean nothing in this one.
			for (size_t slot = 0; slot < Crossings.size() && slot < client.Unconfirmed.size(); ++slot)
				if (Crossings[slot].Attributes) client.Unconfirmed[slot].Clear();
			client.AttributeEpoch = AttributeEpoch;
		}
		const auto *table = store.Resource<ecs::AttributeTable>();
		if (table == nullptr) return;
		// Every revision handed out so far is at most this one.
		const uint64_t through = table->NextRevision - 1;
		for (const ecs::Entity entity : carried) {
			if (client.Known.contains(entity.Id) && table->Find(static_cast<uint32_t>(entity.Id)) != nullptr)
				client.AttributeAcked[entity.Id] = through;
		}
	}

	// Slots are independent: each writes only its own `Unconfirmed` set and
	// reads `Known`, the crossings and the store through const calls, so they
	// run as one parallel batch. Every set is filled in the same order as a
	// serial pass. A joining client of a world that changes every row pays
	// this each tick until its snapshot lands.
	void Authority::RetainStreamingChanges(const ecs::Store &store, Client &client, uint64_t tick) {
		ENGINE_PROFILE_CAT("Authority::RetainStreaming", core::ProfileCategory::Network);
		ENGINE_DELTA("replication.joining.changes.retain");
		client.Unconfirmed.resize(Components.size());

		// `StructureVisible` is `Known` in order, for as long as nothing has
		// edited `Known` since, and two ordered lists need no lookup per row.
		const bool ordered = client.StructureKnownRevision == client.KnownRevision;

		const auto retainSlot = [&](size_t slot) {
			const Crossing &crossing = Crossings[slot];
			if (!crossing.Sendable) return;
			SuppressorCheck suppressed(
				store,
				slot < ResolvedSuppressors.size()
					? std::span<const ecs::ComponentId>(ResolvedSuppressors[slot])
					: std::span<const ecs::ComponentId>()
			);
			OutstandingSet &unconfirmed = client.Unconfirmed[slot];
			const auto owe = [tick, now = ObservationRound](Outstanding &pending, bool removed) {
				// An acknowledgement for the superseded value cannot cover this change.
				pending.Change(now);
				pending.Removal = removed;
				if (pending.WaitingSince == 0) pending.WaitingSince = tick;
			};

			const bool resource = crossing.Attributes ? !crossing.ResourcePresent : crossing.Resource;
			if (resource && crossing.ResourceChanged) owe(unconfirmed[0], true);
			for (const uint64_t removed : crossing.Removed) {
				if (!client.Known.contains(removed)) continue;
				if (suppressed(ecs::Entity{removed})) continue;
				owe(unconfirmed[removed], true);
			}

			static thread_local std::vector<uint64_t> joining;
			static thread_local std::vector<uint32_t> seats;
			joining.clear();
			size_t cursor = 0;
			for (const ChangedRow &row : crossing.Rows) {
				if (row.BearingSlot == NO_SEAT) continue;
				if (ordered) {
					const std::vector<ecs::Entity> &known = client.StructureVisible;
					cursor =
						GallopTo(known, cursor, row.Entity, [](ecs::Entity entity) { return entity.Id; });
					if (cursor == known.size()) break;
					if (known[cursor].Id == row.Entity) joining.push_back(row.Entity);
				} else if (client.Known.contains(row.Entity)) {
					joining.push_back(row.Entity);
				}
			}
			unconfirmed.EmplaceSorted(joining, seats);
			for (const uint32_t seat : seats)
				owe(unconfirmed.At(seat).Value, false);
		};
		parallel::Jobs::For(Components.size(), 1, [&](size_t begin, size_t end) {
			for (size_t slot = begin; slot < end; ++slot)
				retainSlot(slot);
		});
	}

	bool Authority::StageOversize(
		Lane &lane, ClientId handle, Client &client, ecs::Store &store, ImageSet &images, StagedClient &into
	) {
		std::sort(client.Oversize.begin(), client.Oversize.end());
		client.Oversize.erase(
			std::unique(client.Oversize.begin(), client.Oversize.end()), client.Oversize.end()
		);

		const bool resources =
			std::binary_search(client.Oversize.begin(), client.Oversize.end(), uint64_t{0});
		Preceding.clear();
		for (const uint64_t named : client.Oversize) {
			const ecs::Entity entity{named};

			// **Still alive and still this client's to see.** The list is built
			// a tick before it is read, and an entity that left interest in
			// between is one this client is about to be told to forget.
			if (store.Alive(entity) && client.Known.find(named) != client.Known.end()) {
				Preceding.push_back(entity);
			}
		}

		client.Oversize.clear();
		if (Preceding.empty() && !resources) {
			return false;
		}

		// **The ancestors the client knows go in with it.** A row created this
		// tick may have a parent whose own hierarchy row is still waiting in a
		// delta, and no delta goes out while this slice is owed - so a slice
		// naming that parent could never be ordered on arrival, and would be
		// refused and resent for ever.
		const size_t named = Preceding.size();
		for (size_t at = 0; at < named; ++at) {
			for (ecs::Entity parent = store.ParentOf(Preceding[at]);
				 parent != ecs::NULL_ENTITY && client.Known.contains(parent.Id);
				 parent = store.ParentOf(parent))
				Preceding.push_back(parent);
		}
		if (Preceding.size() != named) {
			std::sort(Preceding.begin(), Preceding.end(), [](ecs::Entity left, ecs::Entity right) {
				return left.Id < right.Id;
			});
			Preceding.erase(std::unique(Preceding.begin(), Preceding.end()), Preceding.end());
		}

		into.Resources = resources;
		if (resources) {
			SelectVisible(lane, handle, store);
			into.Visible = lane.Visible;
			into.Slice = StageImage(images, store, Preceding, true, lane.Visible);
		} else {
			into.Slice = StageImage(images, store, Preceding, true);
		}
		return true;
	}

	void Authority::FinishOversize(
		Client &client, const ecs::Store &store, ImageSet &images, const StagedClient &owed, uint64_t tick
	) {
		// **The preface slot, and it cannot collide with a join.** The caller
		// only reaches here with nothing owed, so both staged blobs are empty -
		// and a join beginning later overwrites this one deliberately, because a
		// world blob carries these entities anyway.
		//
		// **Applied as an overlay, which is the whole reason this can be a slice
		// at all.** `Replica` sweeps for a `World` blob and merges a `Preface`
		// one; a handful of entities applied authoritatively would delete every
		// other row the client holds.
		Image &image = images.Made[owed.Slice];
		Staged &staged = client.Snapshots[static_cast<size_t>(SnapshotStage::Preface)];
		staged = Staged{};
		if (owed.Resources) {
			client.OversizeResourceHashes = image.ResourceHashes;
			client.OversizeResourceHashes.resize(Components.size());
			// The overlay replaces the client's attribute table with this one.
			SettleAttributes(store, client, owed.Visible);
		}
		staged.Bytes = image.Take();
		staged.Tick = tick;
		staged.Revision = ObservationRound;
		staged.Origin = OriginOf(store);
		staged.Overlay = true;
		client.AwaitingSnapshotRevision = staged.Revision;
		client.SnapshotRetryRound = 0;

		ENGINE_LOG(
			core::LogLevel::Trace,
			"replication-row",
			"stage=oversize authority={} peer={} generation={} tick={} entities={} bytes={}",
			static_cast<const void *>(this),
			static_cast<const void *>(&client),
			client.Generation,
			tick,
			image.Entities.size(),
			staged.Bytes.size()
		);

		if (staged.Bytes.empty()) {
			ENGINE_ERROR("replication: {} oversized rows could not be captured.", image.Entities.size());
		}
	}

	void Authority::StreamSnapshot(Client &client) {
		// **One blob per tick, and that is what makes the ordering a rule rather
		// than a likelihood.** Chunks go out in the order this list is built,
		// but a refusal is per message - so a preface chunk the link turned away
		// beside a world chunk it took would be resent *behind* bytes it was
		// supposed to precede. Two blobs never share an outgoing list, so no
		// refusal can reorder them, and the whole cost is one tick at the seam
		// of a join that already spans many.
		for (size_t stage = 0; stage < STAGES; stage++) {
			Staged &staged = client.Snapshots[stage];
			if (staged.Sent >= staged.Bytes.size()) {
				continue;
			}

			size_t chunks = Settings_.ChunksPerTick;
			if (client.JoinAllowanceBytes != SIZE_MAX && Settings_.ChunkBytes != 0)
				chunks = std::max(
					chunks,
					std::min(Settings_.JoinBytesPerTick, client.JoinAllowanceBytes) / Settings_.ChunkBytes
				);
			for (size_t chunk = 0; chunk < chunks; chunk++) {
				if (staged.Sent >= staged.Bytes.size()) {
					break;
				}

				const size_t take = std::min(Settings_.ChunkBytes, staged.Bytes.size() - staged.Sent);

				SnapshotChunk piece;
				piece.Stage = staged.Overlay ? SnapshotStage::Overlay : static_cast<SnapshotStage>(stage);
				piece.Tick = staged.Tick;
				piece.Revision = staged.Revision;
				piece.Origin = staged.Origin;
				piece.Structures = client.Structures;
				client.IssuedRevision = std::max(client.IssuedRevision, staged.Revision);
				piece.TotalBytes = static_cast<uint32_t>(staged.Bytes.size());
				piece.Offset = static_cast<uint32_t>(staged.Sent);
				piece.Bytes.assign(
					staged.Bytes.begin() + static_cast<ptrdiff_t>(staged.Sent),
					staged.Bytes.begin() + static_cast<ptrdiff_t>(staged.Sent + take)
				);

				Carried carried;
				carried.SnapshotOffset = staged.Sent;
				carried.Stage = static_cast<SnapshotStage>(stage);

				client.Outgoing.push_back(Encode(piece));
				client.Carried_.push_back(carried);
				staged.Sent += take;
			}
			return;
		}
	}

	void Authority::StreamOwed(ClientId handle, Client &client, uint64_t tick) {
		ENGINE_LOG(
			core::LogLevel::Trace,
			"replication-row",
			"stage=stream authority={} peer={} generation={} tick={} remaining={}",
			static_cast<const void *>(this),
			static_cast<const void *>(&client),
			client.Generation,
			tick,
			Owed(client)
		);
		if (client.SchemaIndex < client.Schemas.size())
			StreamSchemas(client);
		else
			StreamSnapshot(client);

		for (const std::vector<std::byte> &message : client.Outgoing) {
			Stats_.Bytes += message.size();
			Stats_.SnapshotBytes += message.size();
		}
		client.Behind = 0;
		Stats_.Messages += client.Outgoing.size();
		if (Observations != nullptr) {
			uint64_t bytes = 0;
			for (const auto &message : client.Outgoing)
				bytes += message.size();
			Observations->Record({
				ReplicationHook::AuthorityPublished,
				AuthorityPublishedObservation{
					ExchangeIdentity{
						.World = ObservationWorld,
						.Authority = ObservationAuthority,
						.Client = handle,
						.Baseline = client.Applied,
						.Tick = tick,
						.Round = ObservationRound,
						.BaselineAvailable = true,
						.TickAvailable = true,
					},
					static_cast<uint32_t>(client.Outgoing.size()),
					bytes,
					true,
				},
			});
		}
	}

	void Authority::Score(Lane &lane, ClientId client) {
		const Lane::Timed timed(lane, Lane::Phase::Score);

		// **Once per entity rather than once per row.** `SetPriority`'s hook is
		// `(client, entity)` and nothing else, so the four rows an entity with a
		// transform, a motion, a name and a class produces are four questions
		// with one answer. What the repeats cost is whatever the host's lookup
		// costs. A resource has no place in `Bearing` and is asked about
		// directly.
		//
		// A quiet NaN is the "not yet asked" mark, which is exact because every
		// score stored below has been through `std::isfinite`.
		if (lane.Scores.size() < Bearing.size())
			lane.Scores.resize(Bearing.size(), std::numeric_limits<float>::quiet_NaN());

		lane.Ranks.clear();
		lane.Ranks.reserve(lane.Candidates.size());
		for (size_t index = 0; index < lane.Candidates.size(); index++) {
			Candidate &candidate = lane.Candidates[index];
			candidate.Placed = false;

			float hint = 0.0f;
			if (Priority) {
				const bool known = candidate.BearingSlot != NO_SEAT;
				if (known && !std::isnan(lane.Scores[candidate.BearingSlot])) {
					hint = lane.Scores[candidate.BearingSlot];
				} else {
					hint = Priority(client, candidate.Entity);
					if (!std::isfinite(hint)) hint = 0.0f;
					if (known) lane.Scores[candidate.BearingSlot] = hint;
				}
			}

			// A row that a message is held for goes as one just at its deadline does.
			uint64_t waited = lane.Tick - candidate.WaitingSince;
			if (candidate.Awaited && waited < Settings_.StarvationTicks) waited = Settings_.StarvationTicks;
			lane.Ranks.push_back(
				{RankKey(waited, Settings_.StarvationTicks, candidate.Initial, hint),
				 candidate.Entity.Id,
				 candidate.Entry,
				 static_cast<uint32_t>(index)}
			);
		}
		lane.Stats.Ranked += lane.Ranks.size();

		if (!Priority) return;
		for (const Candidate &candidate : lane.Candidates) {
			if (candidate.BearingSlot != NO_SEAT)
				lane.Scores[candidate.BearingSlot] = std::numeric_limits<float>::quiet_NaN();
		}
	}

	void Authority::Prioritise(Lane &lane, ClientId client, size_t spend) {
		Score(lane, client);
		lane.Order.clear();

		std::vector<Rank> &ranks = lane.Ranks;
		const size_t count = ranks.size();
		const auto costOf = [&lane](const Rank &rank) { return lane.Candidates[rank.Candidate].WireBytes(); };

		// **Only the rows that could reach the wire are put in order**, a chunk
		// at a time as they are drawn. The first chunk is what the budget holds
		// of this tick's average row with an eighth to spare, so a second one is
		// the exception. Partitioning leaves exactly the rows a full sort would
		// have put there, because the comparison is a total order.
		size_t sorted = 0;
		const auto sortThrough = [&](size_t wanted) {
			if (wanted <= sorted) return;
			if (sorted == 0) {
				const size_t fits = spend / std::max<size_t>(1, lane.RowBytes / count);
				wanted = std::max(wanted, fits + fits / 8 + 16);
			} else {
				wanted = std::max(wanted, sorted * 2);
			}
			wanted = std::min(wanted, count);
			const auto first = ranks.begin() + static_cast<ptrdiff_t>(sorted);
			const auto last = ranks.begin() + static_cast<ptrdiff_t>(wanted);
			if (wanted < count) std::nth_element(first, last, ranks.end(), GoesBefore);
			std::sort(first, last, GoesBefore);
			sorted = wanted;
		};

		// What the budget reaches by the first hook's scores alone.
		size_t carried = 0;
		{
			const Lane::Timed timed(lane, Lane::Phase::Sort);
			for (size_t spent = 0; carried < count && spent < spend; carried++) {
				sortThrough(carried + 1);
				spent += costOf(ranks[carried]);
			}
		}

		if (!Refinement || Settings_.PriorityRefinementFactor == 0) {
			for (size_t at = 0; at < carried; at++)
				lane.Order.push_back(ranks[at].Candidate);
			return;
		}

		// **The second hook, asked only about a row that has reached the front.**
		// A refinement may only lower a score, so a row whose refined score
		// still beats the next unrefined one beats everything behind it
		// whatever those would answer, and is drawn without asking them. One
		// that does not goes into a heap and is drawn when it is the best left.
		//
		// The questions stop at the rows in contention, a factor wider than what
		// the budget reaches. Past that window nothing is asked and an unrefined
		// score is only an upper bound, so the rows already looked at go first.
		// See `SetPriorityRefinement`.
		const Lane::Timed timed(lane, Lane::Phase::Refine);
		constexpr float UNASKED = std::numeric_limits<float>::quiet_NaN();
		if (lane.Refined.size() < Bearing.size()) lane.Refined.resize(Bearing.size(), UNASKED);

		// Per entity, exactly as the cheap half is memoised.
		const auto refine = [&](const Rank &rank) {
			const Candidate &candidate = lane.Candidates[rank.Candidate];
			const float hint = HintOf(rank.Key);
			const bool known = candidate.BearingSlot != NO_SEAT;
			if (known && !std::isnan(lane.Refined[candidate.BearingSlot])) {
				return lane.Refined[candidate.BearingSlot];
			}

			lane.Stats.Refined++;
			float refined = Refinement(client, candidate.Entity, hint);

			// **Clamped to the score it started from.** A refinement that raised
			// one would outrank rows this pass never looked at, which is the one
			// way this stops being an ordering and starts being a filter. A host
			// that returns a NaN or a larger number gets its own input back
			// rather than a silently reordered stream.
			if (!std::isfinite(refined) || refined > hint) refined = hint;
			if (known) lane.Refined[candidate.BearingSlot] = refined;
			return refined;
		};

		const auto heapOrder = [](const Rank &left, const Rank &right) { return GoesBefore(right, left); };
		const size_t window = std::min(
			count, SaturatingProduct(std::max<size_t>(carried, 1), Settings_.PriorityRefinementFactor)
		);

		lane.Demoted.clear();
		size_t at = 0;
		size_t spent = 0;
		const auto draw = [&](const Rank &rank) {
			lane.Order.push_back(rank.Candidate);
			spent += costOf(rank);
		};
		while (spent < spend && (at < count || !lane.Demoted.empty())) {
			const bool unrefined = at < count && (at < window || lane.Demoted.empty());
			if (unrefined) sortThrough(at + 1);
			if (!lane.Demoted.empty() && (!unrefined || GoesBefore(lane.Demoted.front(), ranks[at]))) {
				draw(lane.Demoted.front());
				std::pop_heap(lane.Demoted.begin(), lane.Demoted.end(), heapOrder);
				lane.Demoted.pop_back();
				continue;
			}

			Rank next = ranks[at];
			// A row past its deadline goes by its wait, so its score is moot.
			if (at++ < window && (next.Key & URGENT) == 0) {
				const float refined = refine(next);
				if (refined < HintOf(next.Key)) {
					next.Key = WithHint(next.Key, refined);
					lane.Demoted.push_back(next);
					std::push_heap(lane.Demoted.begin(), lane.Demoted.end(), heapOrder);
					continue;
				}
			}
			draw(next);
		}

		for (size_t asked = 0; asked < std::min(at, window); asked++) {
			const uint32_t slot = lane.Candidates[ranks[asked].Candidate].BearingSlot;
			if (slot != NO_SEAT) lane.Refined[slot] = UNASKED;
		}
	}

	Authority::Placement
	Authority::Pack(Lane &lane, Client &client, const Delta &delta, size_t messageLimit) {

		const size_t budget = Settings_.ChunkBytes;
		client.FinalAt = NOWHERE;

		// **The lower of what the path will carry and what this module is
		// willing to produce.** `SetAllowance` carries the argument; the shape
		// worth noting here is that it is a `min` and not a replacement - a host
		// that never wires a link keeps `SIZE_MAX` and the configured number
		// alone decides, and a host that does still cannot be talked past its
		// own ceiling by a controller that has read the path optimistically.
		const size_t spend = std::min(Settings_.BytesPerTick, client.AllowanceBytes);

		Placement placed;
		size_t messages = 0;
		size_t bytes = 0;
		size_t used = MESSAGE_OVERHEAD;
		size_t rows = 0;

		Delta &piece = lane.Piece;
		piece.Tick = delta.Tick;
		piece.Revision = delta.Revision;
		piece.BaselineRevision = delta.BaselineRevision;
		piece.Baseline = delta.Baseline;
		piece.ConsumedInput = delta.ConsumedInput;
		piece.Origin = delta.Origin;
		piece.Structures = client.Structures;
		piece.Settled = 0;

		size_t emittedAt = NOWHERE;

		// Starts the next message, keeping the last one's entries for their
		// capacity.
		const auto open = [&] {
			for (ComponentDelta &entry : piece.Components) {
				entry.Entities.clear();
				entry.Values.clear();
				entry.Removed.clear();
				entry.PoseCount = 0;
				entry.Poses.clear();
				lane.SpareEntries.push_back(std::move(entry));
			}
			piece.Components.clear();
			used = MESSAGE_OVERHEAD;
			rows = 0;
			lane.OpenEntry.assign(lane.SourceSlot.size(), NOWHERE);
		};
		open();

		const auto flush = [&]() -> bool {
			if (!piece.Components.empty()) {
				piece.Part = static_cast<uint16_t>(messages);
				piece.Final = false;

				std::vector<std::byte> encoded = Encode(piece, used);
				if (messages >= messageLimit || bytes + encoded.size() > spend) {
					return false;
				}

				bytes += encoded.size();
				messages++;
				const size_t firstValue = placed.Values;
				placed.Values += rows;

				emittedAt = client.Outgoing.size();
				client.IssuedRevision = ObservationRound;
				client.Outgoing.push_back(std::move(encoded));

				Carried carried;
				carried.Values = true;
				carried.ValueFirst = static_cast<uint32_t>(client.ValueEdits.size());
				carried.ValueCount = static_cast<uint32_t>(rows);
				for (size_t position = firstValue; position < placed.Values; ++position) {
					Candidate &candidate = lane.Candidates[lane.Order[position]];
					candidate.Placed = true;
					client.ValueEdits.push_back(
						{lane.SourceSlot[candidate.Entry], candidate.Entity.Id, candidate.WaitingSince}
					);
				}
				client.Carried_.push_back(carried);
			}

			open();
			return true;
		};

		bool room = true;
		for (size_t position = 0; room && position < lane.Order.size(); position++) {
			const Candidate &candidate = lane.Candidates[lane.Order[position]];
			const size_t perEntity = candidate.WireBytes();

			size_t entry = lane.OpenEntry[candidate.Entry];
			size_t needs = perEntity + (entry == NOWHERE ? ENTRY_OVERHEAD : 0);

			// The rows that go in the message of this one, at their dearest.
			size_t behind = 0;
			if (candidate.Paired && !candidate.Follows)
				for (size_t next = position + 1; next < lane.Order.size(); next++) {
					const Candidate &follower = lane.Candidates[lane.Order[next]];
					if (!follower.Follows) break;
					behind += follower.WireBytes() + ENTRY_OVERHEAD;
				}

			if (used + needs + behind > budget) {
				if (!(room = flush())) {
					break;
				}
				entry = NOWHERE;
				needs = perEntity + ENTRY_OVERHEAD;
			}

			if (entry == NOWHERE) {
				entry = piece.Components.size();
				lane.OpenEntry[candidate.Entry] = entry;

				if (lane.SpareEntries.empty()) lane.SpareEntries.emplace_back();
				piece.Components.push_back(std::move(lane.SpareEntries.back()));
				lane.SpareEntries.pop_back();
				piece.Components.back().Component = Components[lane.SourceSlot[candidate.Entry]];
			}

			ComponentDelta &into = piece.Components[entry];
			std::vector<std::byte> &rowBytes = candidate.Pose == NO_POSE ? into.Values : into.Poses;
			if (candidate.Pose != NO_POSE)
				into.PoseCount++;
			else if (candidate.Removed)
				into.Removed.push_back(candidate.Entity);
			else
				into.Entities.push_back(candidate.Entity);
			const auto value = lane.Values.Bytes().subspan(candidate.Offset, candidate.Bytes);
			rowBytes.insert(rowBytes.end(), value.begin(), value.end());

			used += needs;
			rows++;
		}

		if (room) {
			flush();
		}

		if (emittedAt != NOWHERE) {
			MarkFinal(client.Outgoing[emittedAt], SettledBy(lane, client));
			client.FinalAt = emittedAt;
		}

		return placed;
	}

	uint64_t Authority::SettledBy(const Lane &lane, const Client &client) const {
		uint64_t missing = lane.LeftOut;
		for (const Candidate &candidate : lane.Candidates)
			if (!candidate.Placed && candidate.Since != 0) missing = std::min(missing, candidate.Since);
		uint64_t settled = std::min(ObservationRound, missing - 1);
		if (settled >= client.UnsaidFrom && settled <= client.UnsaidTo && client.UnsaidFrom != 0)
			settled = client.UnsaidFrom - 1;
		return std::max(client.SettledHeld, settled);
	}

	bool Authority::StillOwed(const Lane &lane, const Client &client) const {
		return lane.LeftOut != UINT64_MAX || client.StructureRevision > client.SettledHeld ||
			   std::ranges::any_of(lane.Candidates, [](const Candidate &candidate) {
				   return candidate.Since != 0;
			   });
	}

	std::optional<uint64_t> Authority::MessageStamp(ClientId client, size_t bytes) const {
		const Client *found = Reach(client);
		if (found == nullptr) return std::nullopt;
		// Behind one that is held even when nothing is owed any more, or it would
		// overtake it.
		if (!found->Owes && found->Stamps.empty()) return 0;
		if (found->StampedMessages >= MAXIMUM_STAMPED_MESSAGES ||
			(found->StampedMessages != 0 && found->StampedBytes + bytes > MAXIMUM_STAMPED_BYTES))
			return std::nullopt;
		return std::max<uint64_t>(ObservationRound, 1);
	}

	void Authority::NoteMessage(ClientId client, uint64_t stamp, size_t bytes) {
		Client *found = Reach(client);
		if (found == nullptr || stamp == 0) return;
		if (found->Stamps.empty() || found->Stamps.back().Revision != stamp)
			found->Stamps.push_back({.Revision = stamp});
		found->Stamps.back().Messages++;
		found->Stamps.back().Bytes += bytes;
		found->StampedMessages++;
		found->StampedBytes += bytes;
	}

	void Authority::CountOwed(const ecs::Store &store, Structure &structure) const {
		structure.Owed.assign(structure.Created.size(), std::byte{0});
		const auto owe = [&structure](size_t at) {
			std::byte &owed = structure.Owed[at];
			if (owed != std::byte{255}) owed = std::byte(std::to_integer<uint8_t>(owed) + 1);
		};
		for (const Crossing &crossing : Crossings) {
			if (!crossing.Sendable) continue;
			if (crossing.Attributes) {
				const auto *table = store.Resource<ecs::AttributeTable>();
				for (size_t at = 0; table != nullptr && at < structure.Created.size(); at++)
					if (table->Find(static_cast<uint32_t>(structure.Created[at].Id)) != nullptr) owe(at);
				continue;
			}
			if (crossing.Resource) continue;
			size_t cursor = 0;
			for (size_t at = 0; at < structure.Created.size(); at++) {
				const uint64_t entity = structure.Created[at].Id;
				cursor = GallopTo(crossing.Carriers, cursor, entity, std::identity{});
				if (cursor == crossing.Carriers.size()) break;
				if (crossing.Carriers[cursor] == entity) owe(at);
			}
		}
	}

	void Authority::EmitStructure(Client &client, const Structure &structure) {
		const size_t room =
			Settings_.ChunkBytes > MESSAGE_OVERHEAD ? Settings_.ChunkBytes - MESSAGE_OVERHEAD : 0;
		const size_t perMessage = std::max<size_t>(1, room / (sizeof(uint64_t) + sizeof(std::byte)));

		const std::array<const std::vector<ecs::Entity> *, 3> lists{
			&structure.Created, &structure.Destroyed, &structure.Forgotten
		};

		const std::array<bool, 3> restores{false, true, true};

		for (size_t list = 0; list < lists.size(); list++) {
			const std::vector<ecs::Entity> &from = *lists[list];

			for (size_t offset = 0; offset < from.size(); offset += perMessage) {
				const size_t take = std::min(perMessage, from.size() - offset);
				const auto first = from.begin() + static_cast<ptrdiff_t>(offset);
				const auto last = from.begin() + static_cast<ptrdiff_t>(offset + take);

				Structure piece;
				piece.Tick = structure.Tick;
				piece.Revision = ObservationRound;
				if (list == 0) {
					piece.Created.assign(first, last);
					const auto owed = structure.Owed.begin() + static_cast<ptrdiff_t>(offset);
					piece.Owed.assign(owed, owed + static_cast<ptrdiff_t>(take));
				} else if (list == 1) {
					piece.Destroyed.assign(first, last);
				} else {
					piece.Forgotten.assign(first, last);
				}

				client.Structures++;
				client.StructureRevision = ObservationRound;

				Carried carried;
				carried.Structure = true;
				carried.First = static_cast<uint32_t>(client.Edits.size());
				carried.Count = static_cast<uint32_t>(take);
				for (auto entity = first; entity != last; ++entity) {
					client.Edits.push_back(Edit{entity->Id, restores[list]});
				}

				client.Outgoing.push_back(Encode(piece));
				client.Carried_.push_back(carried);
			}
		}
	}

	void Authority::EmitAudit(
		Lane &lane, const ecs::Store &store, ClientId handle, Client &client, uint64_t tick
	) {
		if (!Settings_.Audit.Enabled || Resolved.empty() || client.Known.empty()) {
			return;
		}
		if (client.AuditedAt != 0 && tick < client.AuditedAt + Settings_.Audit.EveryTicks) {
			return;
		}

		client.AuditedAt = tick;

		// **Only what this client has already acknowledged, and that exclusion
		// is the whole reason the audit can be exact.** An entity with an
		// unconfirmed entry is one the delta path is still correcting, so
		// comparing it would report a disagreement about a value that is on its
		// way. What is left is state both ends should hold identically, which
		// is what makes a mismatch mean something rather than mean "late".
		//
		// An entity this client *owns* is excluded for the mirror-image reason:
		// under v0.13 ownership the client's copy is the newer one between
		// submissions, so the server is the side that is behind.
		//
		// The walk below goes up through the handles and so does every set, so
		// each is read once however much of it is unconfirmed. While a client is
		// behind, one set mostly holds a whole stretch of the walk, so the one that
		// answered last is asked first.
		lane.Unsettled.clear();
		for (const OutstandingSet &unconfirmed : client.Unconfirmed)
			if (unconfirmed.Size() != 0) lane.Unsettled.push_back({&unconfirmed, 0});
		const auto settled = [&lane](ecs::Entity entity) {
			for (size_t at = 0; at < lane.Unsettled.size(); at++) {
				if (!lane.Unsettled[at].Rows->ContainsFrom(entity.Id, lane.Unsettled[at].Cursor)) continue;
				std::swap(lane.Unsettled[0], lane.Unsettled[at]);
				return false;
			}
			return true;
		};

		// **An entity whose rows the receiver derives is left out whole, and
		// that is why nothing about suppression crosses.** `SuppressWhenTagged`
		// stops a component's deltas for a tagged row precisely because the far
		// side recomputes it, so the two ends are *meant* to disagree about it
		// - and a receiver told to skip it would need the tag replicated to it
		// and would report every character in the world as a mismatch on the
		// day somebody forgot. Membership is on the wire, so the cheap answer
		// is simply not to name the entity.
		SuppressorCheck derives(store, DerivingTags);

		const size_t wanted =
			static_cast<size_t>(Settings_.Audit.GroupsPerAudit) * Settings_.Audit.EntitiesPerGroup;

		std::vector<ecs::Entity> batch;
		batch.reserve(wanted);

		const auto from = std::lower_bound(
			lane.Visible.begin(),
			lane.Visible.end(),
			client.AuditCursor,
			[](ecs::Entity left, uint64_t right) { return left.Id < right; }
		);

		auto cursor = from;
		for (; cursor != lane.Visible.end() && batch.size() < wanted; ++cursor) {
			if (!store.Alive(*cursor) || derives(*cursor) || !settled(*cursor)) {
				continue;
			}
			if (Ownership && Ownership(handle, *cursor, store)) {
				continue;
			}
			batch.push_back(*cursor);
		}

		// Wraps rather than stalls at the end of the set, so a sweep that ran
		// out of world starts the next one immediately instead of waiting a
		// rotation for the cursor to be reset by something else.
		client.AuditCursor = cursor == lane.Visible.end() ? 0 : cursor->Id;

		if (batch.empty()) {
			return;
		}

		GroupSignatures signatures;
		signatures.Tick = tick;
		lane.Auditable.clear();

		// **Only the components this batch actually touches.** A host
		// replicating thirty of them would otherwise spend most of the datagram
		// naming the twenty that contributed nothing, and the ordinal in a leaf
		// is a position in this list rather than in the host's table.
		//
		// Asked of one entity of each table, because the others of it carry the
		// same.
		std::vector<std::span<const ecs::ComponentId>> tables;
		for (const ecs::Entity entity : batch) {
			const std::span<const ecs::ComponentId> carried = store.ComponentsOf(entity);
			if (std::ranges::find(tables, carried.data(), &std::span<const ecs::ComponentId>::data) ==
				tables.end())
				tables.push_back(carried);
		}
		for (size_t slot = 0; slot < Resolved.size(); slot++) {
			const auto present = [&](std::span<const ecs::ComponentId> carried) {
				return std::binary_search(carried.begin(), carried.end(), Resolved[slot]);
			};
			if (std::any_of(tables.begin(), tables.end(), present)) {
				signatures.Components.push_back(ResolvedNames[slot]);
				lane.Auditable.push_back(Resolved[slot]);
			}
		}

		if (signatures.Components.empty()) {
			return;
		}

		// The one slot whose values may cross in two forms, if there is one.
		const auto resting = std::ranges::find_if(Crossings, &Crossing::Rests);
		const auto exact = [this, resting](ecs::ComponentId component, ecs::Entity entity) {
			return resting != Crossings.end() && resting->Id == component && StandsExact(*resting, entity);
		};

		for (uint32_t group = 0; group < Settings_.Audit.GroupsPerAudit; group++) {
			const size_t first = static_cast<size_t>(group) * Settings_.Audit.EntitiesPerGroup;
			if (first >= batch.size()) {
				break;
			}
			const size_t take = std::min<size_t>(Settings_.Audit.EntitiesPerGroup, batch.size() - first);

			AuditGroup entry;
			entry.Group = group;
			entry.Entities.assign(
				batch.begin() + static_cast<ptrdiff_t>(first),
				batch.begin() + static_cast<ptrdiff_t>(first + take)
			);
			entry.Digest =
				AuditDigest(store, lane.Auditable, entry.Entities, AuditSide::Authority, exact, &lane.Leaves);
			signatures.Groups.push_back(std::move(entry));
		}

		// Trimmed against the encoding rather than an estimate of it. An audit
		// is built once every `EveryTicks` and a message that cannot fit is
		// refused by the link for ever, which is the failure `ChunkBytes` is
		// capped for one level up.
		std::vector<std::byte> encoded = Encode(signatures);
		while (!signatures.Groups.empty() && encoded.size() > Settings_.ChunkBytes) {
			// What is cut is where the next slice starts. Stepped over, it would
			// be cut from every sweep of a world that does not change.
			client.AuditCursor = signatures.Groups.back().Entities.front().Id;
			signatures.Groups.pop_back();
			encoded = Encode(signatures);
		}

		if (signatures.Groups.empty()) {
			// Switched off rather than retried, because the next attempt would
			// be the same arithmetic against the same settings - a warning every
			// `EveryTicks` for the life of the process, saying the same thing.
			//
			// **Recorded on the lane and applied by the owner**, because this
			// runs on a worker and `Settings_` is read by every other lane at
			// the same moment. See `Lane::AuditTooLarge`.
			lane.AuditTooLarge = true;
			ENGINE_WARN(
				"replication: an audit of one group does not fit {} bytes, so the audit is off. "
				"Lower AuditSettings::EntitiesPerGroup or raise ChunkBytes.",
				Settings_.ChunkBytes
			);
			return;
		}

		client.Audit = AuditRecord{};
		client.Audit.Tick = tick;
		client.Audit.Groups = signatures.Groups;

		Carried carried;
		carried.Audit = true;

		lane.Stats.AuditBytes += encoded.size();
		client.Outgoing.push_back(std::move(encoded));
		client.Carried_.push_back(carried);
		lane.Stats.Audits++;
	}

	bool Authority::Dispute(ClientId client, Client &into, const replication::Disputed &disputed) {
		// **The limit is enforced here and nothing about it is taken from the
		// client**, which is what `docs/retired/DEFERRED.md` D00015 calls part of the
		// security argument rather than a tuning knob. An answer is only ever
		// an answer: to the one audit this server issued, once, naming groups
		// out of the slice this server chose. A client claiming everything
		// mismatches can therefore ask for exactly the repair the slice it was
		// asked about would have cost - which the server was already prepared
		// to pay, and which the cadence bounds to once every `EveryTicks`.
		if (!Settings_.Audit.Enabled || into.Audit.Tick == 0 || disputed.Tick != into.Audit.Tick) {
			Stats_.DisputesRefused++;
			return false;
		}

		if (into.Audit.Answered) {
			Stats_.DisputesRefused++;
			return false;
		}

		if (disputed.Groups.empty()) {
			Stats_.DisputesRefused++;
			return false;
		}

		// **In the slice, and strictly ascending.** Those two together are what
		// bound the answer to the question: every label names a group this
		// server hashed, and no label can be named twice - so the most an
		// answer can ask for is the repair of exactly the slice the server had
		// already chosen to look at. A list naming one group a hundred times is
		// the cheapest way to ask for a hundred repairs, and it is refused
		// rather than deduplicated, because this module's `AGENTS.md` says a
		// malformed message is never partly applied. No separate length check:
		// these two imply one.
		for (size_t index = 0; index < disputed.Groups.size(); index++) {
			if (disputed.Groups[index] >= into.Audit.Groups.size()) {
				Stats_.DisputesRefused++;
				return false;
			}
			if (index > 0 && disputed.Groups[index] <= disputed.Groups[index - 1]) {
				Stats_.DisputesRefused++;
				return false;
			}
		}

		into.Audit.Answered = true;
		Stats_.Disputed += disputed.Groups.size();

		uint32_t entities = 0;
		for (const uint32_t group : disputed.Groups) {
			for (const ecs::Entity entity : into.Audit.Groups[group].Entities) {
				into.Repairing.push_back(entity.Id);
				Stats_.Repaired++;
				entities++;
			}
		}
		if (Observations != nullptr) {
			Observations->Record({
				ReplicationHook::AuthorityRepaired,
				AuthorityRepairedObservation{
					ExchangeIdentity{
						.World = ObservationWorld,
						.Authority = ObservationAuthority,
						.Client = client,
						.Baseline = into.Applied,
						.Tick = disputed.Tick,
						.Round = ObservationRound,
						.BaselineAvailable = true,
						.TickAvailable = true,
					},
					static_cast<uint32_t>(disputed.Groups.size()),
					entities,
				},
			});
		}
		return true;
	}

	template <class Offer>
	bool Authority::OfferAttributes(
		Lane &lane,
		const ecs::Store &store,
		const Crossing &crossing,
		Client &client,
		OutstandingSet &unconfirmed,
		Offer &&offer
	) {
		// The server's table was replaced since this client's revisions were
		// taken, so they say nothing: every row it is shown goes again whole.
		bool everything = false;
		if (client.AttributeEpoch != AttributeEpoch) {
			client.AttributeAcked.clear();
			unconfirmed.Clear();
			client.AttributeEpoch = AttributeEpoch;
			everything = true;
		}

		const auto *table = store.Resource<ecs::AttributeTable>();
		if (table == nullptr) {
			// Gone whole, which the resource removal says.
			if (crossing.ResourceChanged || unconfirmed.Contains(0)) {
				const uint64_t whole = 0;
				unconfirmed.EmplaceSorted({&whole, 1}, lane.Seats);
				offer(lane.Seats.front(), NO_SEAT, nullptr, true, crossing.ResourceChanged, nullptr);
			}
			return false;
		}

		// Offers the row at `seat` when the client lacks part of it, and drops
		// it from the set otherwise.
		size_t cursor = 0;
		const auto offerRow = [&](uint32_t seat) {
			const uint64_t entity = unconfirmed.At(seat).Entity;
			const ecs::AttributeRow *row = table->Find(static_cast<uint32_t>(entity));
			const uint32_t bearing = BearingSlotOf(entity, cursor);
			bool owed = row != nullptr && bearing != NO_SEAT && lane.Accepted[bearing] != 0;
			uint64_t after = 0;
			if (owed) {
				const auto acked = client.AttributeAcked.find(entity);
				after = acked == client.AttributeAcked.end() ? 0 : acked->second;
				owed = after == 0 || std::any_of(row->Slots.begin(), row->Slots.end(), [&](const auto &held) {
						   return held.Revision > after;
					   });
			}
			if (!owed) {
				lane.Dropping.push_back(entity);
				return;
			}
			const AttributeOffer pending{row, after};
			offer(seat, bearing, &pending, false, false, nullptr);
		};

		// **Changed rows are owed, not offered.** Each goes into the
		// unconfirmed set marked as changed, since an acknowledgement of an
		// earlier send cannot cover this change, and the bounded walk below
		// offers them. A world rewriting thousands of rows
		// a tick then costs each client the walk's bound, not every row: the
		// message fits a few hundred anyway, and the walk's rotation is fair.
		lane.Joining.clear();
		if (everything) {
			for (const ecs::Entity known : lane.Visible)
				if (table->Find(static_cast<uint32_t>(known.Id)) != nullptr) lane.Joining.push_back(known.Id);
		} else {
			for (const ChangedRow &row : crossing.Rows)
				if (row.BearingSlot != NO_SEAT && lane.Accepted[row.BearingSlot] != 0)
					lane.Joining.push_back(row.Entity);
		}
		unconfirmed.EmplaceSorted(lane.Joining, lane.Seats);
		for (const uint32_t seat : lane.Seats) {
			Outstanding &pending = unconfirmed.At(seat).Value;
			pending.Change(ObservationRound);
			if (pending.WaitingSince == 0) pending.WaitingSince = lane.Tick;
		}

		// **Rows this client has just been told about go whole**, and an entry
		// left from before the instance left its view is reset, so an old
		// acknowledgement cannot move its revision.
		lane.Joining.clear();
		for (const uint64_t appearing : lane.Appearing) {
			client.AttributeAcked.erase(appearing);
			if (table->Find(static_cast<uint32_t>(appearing)) != nullptr) lane.Joining.push_back(appearing);
		}
		unconfirmed.EmplaceSorted(lane.Joining, lane.Seats);
		for (const uint32_t seat : lane.Seats) {
			unconfirmed.At(seat).Value = Outstanding{.Initial = true};
			unconfirmed.At(seat).Value.Restart(ObservationRound);
		}
		for (const uint32_t seat : lane.Seats)
			offerRow(seat);

		// The bounded walk, which carries changes and lost entries alike.
		const bool limited =
			unconfirmed.SelectRecovering(ObservationRound, Settings_.RecoveryRowsPerTick, lane.Seats);
		for (const uint32_t seat : lane.Seats)
			offerRow(seat);
		return limited;
	}

	void Authority::BuildComponents(Lane &lane, ecs::Store &store, Client &client) {
		client.Unconfirmed.resize(Components.size());
		client.OversizeResourceHashes.resize(Components.size());

		lane.Candidates.clear();
		lane.Values.Clear();
		lane.RowBytes = 0;
		lane.Poses.clear();
		lane.SourceSlot.clear();
		lane.Companions.clear();
		lane.PoseSlot = SIZE_MAX;
		lane.FirstPose = lane.EndPose = 0;
		lane.LeftOut = UINT64_MAX;
		lane.Awaited = client.Stamps.empty() ? 0 : client.Stamps.front().Revision;

		for (size_t slot = 0; slot < Components.size(); slot++) {
			OutstandingSet &unconfirmed = client.Unconfirmed[slot];
			const Crossing &crossing = Crossings[slot];

			// A row slot with nothing appearing, repaired, removed, changed or
			// unconfirmed offers nothing, and on a quiet world that is nearly
			// every slot of every client.
			if (!crossing.Resource && lane.Appearing.empty() && client.Repairing.empty() &&
				crossing.Removed.empty() && crossing.Rows.empty() && unconfirmed.Size() == 0) {
				continue;
			}

			// In bulk, because a joining client's `Appearing` is the whole world
			// and inserting that into a sorted list one entity at a time moves
			// the tail once per entity. Only current carriers need initial values;
			// absent component slots have no delivery obligation.
			// Resource recovery uses NULL_ENTITY. Seeding newly visible entities
			// here would leave unsendable entries excluding those rows from audits.
			if (!crossing.Resource) {
				const Lane::Timed timed(lane, Lane::Phase::PrepareOutstanding);
				lane.Joining.clear();
				if (!lane.Appearing.empty()) {
					std::set_intersection(
						lane.Appearing.begin(),
						lane.Appearing.end(),
						crossing.Carriers.begin(),
						crossing.Carriers.end(),
						std::back_inserter(lane.Joining)
					);
				}
				unconfirmed.EmplaceSorted(lane.Joining, lane.Seats);
				for (const uint32_t seat : lane.Seats) {
					// A row here already is from before the entity left this
					// client's view, or from a creation the transport refused.
					Outstanding &pending = unconfirmed.At(seat).Value;
					pending.Initial = true;
					pending.Restart(ObservationRound);
				}

				// **The repair is the recovery walk, not a second way to resend.**
				// An audit that disagreed says nothing about *which* value is
				// wrong, only that something in the group is - so what it does is
				// put every value of that group back into the unconfirmed set the
				// walk below already reads. `Emplace` leaves an entry that is
				// already there alone, so a repair cannot restart the clock on
				// something genuinely in flight.
				for (const uint64_t repairing : client.Repairing) {
					if (client.Known.find(repairing) != client.Known.end()) {
						unconfirmed.Emplace(repairing);
					}
				}
			}

			// **Resolved by `Survey`, not asked for here.** Whether a component
			// is registered, what its descriptor says and whether its widest
			// stored row could ever fit a message are three facts about the
			// type - none of them depends on the client - and asking the
			// registry for the first two takes its process-wide mutex. See
			// `Crossing`.
			if (!crossing.Sendable) {
				continue;
			}

			const ecs::ComponentId id = crossing.Id;
			const ecs::TypeDescriptor &descriptor = *crossing.Descriptor;
			const uint32_t entry = static_cast<uint32_t>(lane.SourceSlot.size());
			const size_t before = lane.Candidates.size();
			const bool poses = crossing.Pose && client.PosesAccepted;
			core::ByteWriter &values = lane.Values;
			core::ByteWriter bounded(0, RowRoom(Settings_.ChunkBytes));
			lane.Dropping.clear();
			// Rows this slot has offered so far, which the recovery walk need not
			// look for.
			size_t offered = 0;
			// Whether the recovery walk stopped at its bound.
			bool limited = false;
			const auto sinceOf = [&crossing, now = ObservationRound](const Outstanding &pending) -> uint64_t {
				if (crossing.Streamed && !pending.Initial) return 0;
				return pending.Since == 0 ? now : Outstanding::Full(pending.Since, now);
			};

			// Builds the row at `seat`. `bearing` is the entity's position in
			// `Bearing`, `changed` whether the value moved since it was last
			// offered, `code` its pose code when the survey encoded one, and
			// `ready` its value when the survey wrote that.
			const auto offer = [&](uint32_t seat,
								   uint32_t bearing,
								   const void *value,
								   bool removed,
								   bool changed,
								   const PoseCode *code,
								   const EncodedRow *ready = nullptr,
								   const std::byte *written = nullptr) {
				OutstandingSet::Row &held = unconfirmed.At(seat);
				const ecs::Entity entity{held.Entity};
				Outstanding &pending = held.Value;
				if (pending.WaitingSince == 0) {
					pending.WaitingSince = lane.Tick;
				}
				const uint32_t round = Outstanding::Low(ObservationRound);
				if (pending.ConsideredAt != round) offered++;
				pending.ConsideredAt = round;
				if (changed || pending.Removal != removed) pending.Change(ObservationRound);
				pending.Removal = removed;
				const uint64_t since = sinceOf(pending);

				const size_t at = values.Size();
				bool fits = true;
				uint32_t pose = NO_POSE;
				PoseCode encoded{};
				if (poses && !removed) {
					if (code == nullptr) {
						EncodePose(descriptor, value, StandsExact(crossing, entity), encoded);
						code = &encoded;
					}
					if (HasPoseCode(*code)) pose = OfferPose(lane, client, entity, *code, values);
				}
				if (pose == NO_POSE && !removed && descriptor.Size > 0) {
					if (crossing.Attributes) {
						const auto &row = *static_cast<const AttributeOffer *>(value);
						pending.Through = ecs::WriteAttributeChanges(values, *row.Row, row.After);
					} else if (crossing.Resource)
						values.WriteRaw(crossing.ResourceBytes.data(), crossing.ResourceBytes.size());
					else if (ready != nullptr) {
						fits = ready->Fits;
						if (fits) values.WriteRaw(written, ready->Bytes);
					} else if (VariesInLength(descriptor)) {
						fits = WriteBounded(bounded, descriptor, value);
						if (fits) values.WriteRaw(bounded.Bytes().data(), bounded.Bytes().size());
					} else
						WriteValue(values, descriptor, value, StandsExact(crossing, entity));
				}

				// **A row that cannot fit a message is sent by the other path,
				// and the point is that it is *not* sent by this one.** `Pack`
				// has no smaller unit than a row: too big for a piece, it goes
				// into one anyway, the encoded message is over
				// `net::Packet::MAXIMUM_MESSAGE_BYTES`, `Link::Reserve` refuses
				// it - and a refusal is what ordinary backpressure looks like,
				// so `Unsent` puts it back and the same row is rebuilt and
				// refused every tick for the life of the connection. Four
				// kilobytes of Luau in a `script.Program` reaches that on the
				// tick a game clones a script.
				//
				// A snapshot blob is the bulk path this module already has - it
				// is chunked, it is offset-addressed and it is reassembled - so
				// the entity goes into one through `StageOversize`, which builds
				// the same slice-shaped blob a preface does.
				//
				// **The unconfirmed entry is dropped and not left.** The recovery
				// walk exists to keep offering a value until the client
				// acknowledges a tick it was in, so an entry for a row no message
				// can hold is one it re-offers on every tick for the life of the
				// connection. The staged blob is what carries it, and nothing is
				// left to chase.
				//
				// Bytes already in `values` stay there because `core::ByteWriter`
				// does not rewind. Nothing reads them: a row is only ever sliced out
				// through a `Candidate`, and this one produces none.
				const size_t wrote = values.Size() - at;
				if (pose == NO_POSE && (!fits || ROW_OVERHEAD + wrote > Settings_.ChunkBytes)) {
					lane.Dropping.push_back(entity.Id);
					if (crossing.Attributes) {
						// No message holds this row, so the table goes whole in an
						// overlay, which `StageOversize` stages for the resource
						// marker and `SettleAttributes` accounts for.
						lane.LeftOut = std::min(lane.LeftOut, since);
						client.Oversize.push_back(0);
						lane.Stats.Oversized++;
						return;
					}
					if (crossing.Resource) {
						const auto hash = HashBytes(values.Bytes().data() + at, wrote);
						if (client.OversizeResourceHashes[slot] == hash) return;
						client.OversizeResourceHashes[slot] = hash;
					}
					if (since != 0) lane.LeftOut = std::min(lane.LeftOut, since);
					client.Oversize.push_back(entity.Id);
					lane.Stats.Oversized++;
					return;
				}
				if (crossing.Resource) client.OversizeResourceHashes[slot].reset();

				lane.Candidates.push_back(
					{.Entry = entry,
					 .Offset = static_cast<uint32_t>(at),
					 .Bytes = static_cast<uint32_t>(wrote),
					 .BearingSlot = bearing,
					 .Entity = entity,
					 .WaitingSince = pending.WaitingSince,
					 .Seat = seat,
					 .Pose = pose,
					 .Since = since,
					 .Initial = pending.Initial,
					 .Removed = removed,
					 .Awaited = since != 0 && since <= lane.Awaited &&
								(pending.SentRevision == 0 ||
								 ObservationRound - pending.SentRevision > client.AnswerRounds)}
				);
				lane.RowBytes += lane.Candidates.back().WireBytes();
			};

			if (crossing.Attributes) {
				const Lane::Timed timed(lane, Lane::Phase::Attributes);
				limited = OfferAttributes(lane, store, crossing, client, unconfirmed, offer);
			} else if (crossing.Resource) {
				if (crossing.ResourceChanged || unconfirmed.Size() != 0) {
					const uint64_t whole = 0;
					unconfirmed.EmplaceSorted({&whole, 1}, lane.Seats);
					const void *value = store.ResourceById(id);
					offer(
						lane.Seats.front(),
						NO_SEAT,
						value,
						value == nullptr,
						crossing.ResourceChanged,
						nullptr
					);
				}
			} else {
				// The tag that takes this component's rows off the wire per
				// entity, or invalid when this slot has none. The survey has
				// already left such rows out of `Rows`. See `SuppressWhenTagged`.
				SuppressorCheck derivedThere(
					store,
					slot < ResolvedSuppressors.size()
						? std::span<const ecs::ComponentId>(ResolvedSuppressors[slot])
						: std::span<const ecs::ComponentId>()
				);

				if (!crossing.Removed.empty()) {
					lane.Joining.clear();
					for (const uint64_t removed : crossing.Removed) {
						if (client.Known.contains(removed) && !derivedThere(ecs::Entity{removed}))
							lane.Joining.push_back(removed);
					}
					unconfirmed.EmplaceSorted(lane.Joining, lane.Seats);
					size_t cursor = 0;
					for (size_t row = 0; row < lane.Joining.size(); row++)
						offer(
							lane.Seats[row],
							BearingSlotOf(lane.Joining[row], cursor),
							nullptr,
							true,
							true,
							nullptr
						);
				}

				if (!crossing.Rows.empty()) {
					// What moved is the survey's, located once for every client.
					// What is left is the filter, and placing the rows this
					// client is shown into its unconfirmed set in one merge.
					const Lane::Timed timed(lane, Lane::Phase::DetectRows);
					lane.Joining.clear();
					for (const ChangedRow &row : crossing.Rows)
						if (row.BearingSlot != NO_SEAT && lane.Accepted[row.BearingSlot] != 0)
							lane.Joining.push_back(row.Entity);
					unconfirmed.EmplaceSorted(lane.Joining, lane.Seats);
					size_t next = 0;
					for (size_t at = 0; at < crossing.Rows.size(); at++) {
						const ChangedRow &row = crossing.Rows[at];
						if (row.BearingSlot == NO_SEAT || lane.Accepted[row.BearingSlot] == 0) continue;
						const PoseCode *code = crossing.Codes.empty() ? nullptr : &crossing.Codes[at];
						if (crossing.Encoded.empty()) {
							offer(lane.Seats[next++], row.BearingSlot, row.Value, false, true, code);
							continue;
						}
						const EncodedRow &ready = crossing.Encoded[at];
						offer(
							lane.Seats[next++],
							row.BearingSlot,
							row.Value,
							false,
							true,
							code,
							&ready,
							crossing.EncodedBlocks[at / ENCODE_GRAIN].Bytes().data() + ready.Offset
						);
					}
				}

				// **Already in order and bounded, resuming where it stopped.**
				// `OutstandingSet` holds its rows ascending precisely so this
				// walk does not sort, and `AuthoritySettings::RecoveryRowsPerTick`
				// keeps it from serialising every unconfirmed row so the priority
				// pass could pick the forty a link would take.
				if (unconfirmed.Size() != 0) {
					const std::string_view recoverRowsName = "Authority::RecoverRows";
					ENGINE_PROFILE_PRODUCER_DYNAMIC_STABLE("Authority::RecoverRows", recoverRowsName);
					const Lane::Timed timed(lane, Lane::Phase::RecoverRows);
					// Every companion, or a pose could go without one that is owed.
					limited = unconfirmed.SelectRecovering(
						ObservationRound,
						crossing.Companion ? 0 : Settings_.RecoveryRowsPerTick,
						lane.Seats,
						offered
					);

					size_t cursor = 0;
					for (const uint32_t seat : lane.Seats) {
						const OutstandingSet::Row &held = unconfirmed.At(seat);
						const ecs::Entity entity{held.Entity};
						const uint32_t bearing = BearingSlotOf(entity.Id, cursor);

						// Derived rows still need their first value when spawned after the baseline.
						if (bearing == NO_SEAT || lane.Accepted[bearing] == 0 ||
							(!held.Value.Initial && derivedThere(entity))) {
							lane.Dropping.push_back(entity.Id);
							continue;
						}

						const void *value = store.GetComponent(entity, id);
						if (value == nullptr && !held.Value.Removal) {
							lane.Dropping.push_back(entity.Id);
							continue;
						}
						offer(seat, bearing, value, value == nullptr, false, nullptr);
					}
				}
			}

			const Lane::Timed timed(lane, Lane::Phase::CommitRows);

			// Dropped in one pass at the end, because erasing moves every seat
			// behind it. Not in order: the recovery walk wraps.
			std::sort(lane.Dropping.begin(), lane.Dropping.end());
			lane.Dropping.erase(std::unique(lane.Dropping.begin(), lane.Dropping.end()), lane.Dropping.end());
			unconfirmed.EraseSorted(lane.Dropping);

			// What the walk did not get to is looked for only while a message is
			// held for it. Otherwise the client is told nothing new, which is right
			// whatever was left.
			if (limited && lane.Awaited == 0) lane.LeftOut = std::min(lane.LeftOut, client.SettledHeld + 1);
			if (limited && lane.Awaited != 0) {
				const uint32_t considered = Outstanding::Low(ObservationRound);
				for (const OutstandingSet::Row &row : unconfirmed) {
					if (row.Value.ConsideredAt == considered) continue;
					if (const uint64_t since = sinceOf(row.Value); since != 0)
						lane.LeftOut = std::min(lane.LeftOut, since);
				}
			}

			if (lane.Candidates.size() != before) lane.SourceSlot.push_back(slot);
			if (crossing.Leads) {
				lane.PoseSlot = slot;
				lane.FirstPose = static_cast<uint32_t>(before);
				lane.EndPose = static_cast<uint32_t>(lane.Candidates.size());
			} else if (crossing.Companion) {
				for (size_t at = before; at < lane.Candidates.size(); at++)
					lane.Companions.push_back(
						{.Entity = lane.Candidates[at].Entity.Id, .Candidate = static_cast<uint32_t>(at)}
					);
			}
		}
		lane.Stats.Offered += lane.Candidates.size();
		if (!lane.Companions.empty()) FindPosesOfCompanions(lane, client);
	}

	void Authority::FindPosesOfCompanions(Lane &lane, const Client &client) const {
		std::ranges::sort(lane.Companions, {}, [](const Lane::Companion &row) {
			return std::pair{row.Entity, row.Candidate};
		});
		for (uint32_t at = lane.FirstPose; at < lane.EndPose; at++) {
			Candidate &pose = lane.Candidates[at];
			for (Lane::Companion &row :
				 std::ranges::equal_range(lane.Companions, pose.Entity.Id, {}, &Lane::Companion::Entity)) {
				row.Pose = at;
				pose.Paired = true;
			}
		}
		for (Lane::Companion &row : lane.Companions) {
			lane.Candidates[row.Candidate].Paired = true;
			row.Waits = row.Pose == UINT32_MAX && lane.PoseSlot != SIZE_MAX &&
						client.Unconfirmed[lane.PoseSlot].Contains(row.Entity);
		}
	}

	void Authority::KeepCompanions(Lane &lane) {
		if (lane.Companions.empty()) return;
		for (const Lane::Companion &row : lane.Companions)
			lane.Candidates[row.Candidate].Follows = false;
		lane.PairedOrder.clear();
		for (const uint32_t at : lane.Order) {
			Candidate &candidate = lane.Candidates[at];
			if (!candidate.Paired) {
				lane.PairedOrder.push_back(at);
				continue;
			}
			// The first of a body's rows brings all of them.
			auto rows =
				std::ranges::equal_range(lane.Companions, candidate.Entity.Id, {}, &Lane::Companion::Entity);
			if (rows.empty() || rows.front().Waits || rows.front().Taken) continue;
			rows.front().Taken = true;
			if (rows.front().Pose != UINT32_MAX) lane.PairedOrder.push_back(rows.front().Pose);
			for (const Lane::Companion &row : rows) {
				lane.Candidates[row.Candidate].Follows =
					row.Pose != UINT32_MAX || row.Candidate != rows.front().Candidate;
				lane.PairedOrder.push_back(row.Candidate);
			}
		}
		for (Lane::Companion &row : lane.Companions)
			row.Taken = false;
		lane.Order.swap(lane.PairedOrder);
	}

	void Authority::EncodePose(
		const ecs::TypeDescriptor &descriptor, const void *value, bool exact, PoseCode &code
	) {
		static thread_local core::ByteWriter encoded;
		encoded.Clear();
		WriteValue(encoded, descriptor, value, exact);
		if (encoded.Bytes().size() == POSE_CODE_BYTES)
			std::memcpy(code.data(), encoded.Bytes().data(), POSE_CODE_BYTES);
		else
			code = NO_POSE_CODE;
	}

	namespace {
		constexpr uint32_t POSE_PAGE = 1024;

		// Where `PoseSlotOf` has an entity's index.
		struct PoseSeat {
			uint32_t Block = 0;
			uint32_t Page = 0;
			uint32_t Index = 0;
		};

		PoseSeat PoseSeatOf(ecs::Entity entity) {
			const uint32_t index = static_cast<uint32_t>(entity.Id);
			const uint32_t within = index % ecs::SparseSet::BLOCK_INDICES;
			return {index >> ecs::SparseSet::BLOCK_BITS, within / POSE_PAGE, within % POSE_PAGE};
		}
	}

	void Authority::ReserveRests(std::span<const ChangedRow> rows) {
		const std::vector<PoseRest> *last = nullptr;
		uint32_t block = 0;
		uint32_t page = 0;
		for (const ChangedRow &row : rows) {
			const PoseSeat seat = PoseSeatOf(ecs::Entity{row.Entity});
			// Rows come in id order, so nearly every one is on the last one's page.
			if (last != nullptr && seat.Block == block && seat.Page == page) continue;
			if (Rests.size() <= seat.Block) Rests.resize(seat.Block + size_t{1});
			auto &pages = Rests[seat.Block];
			if (pages.size() <= seat.Page) pages.resize(seat.Page + size_t{1});
			if (pages[seat.Page].empty()) pages[seat.Page].resize(POSE_PAGE);
			last = &pages[seat.Page];
			block = seat.Block;
			page = seat.Page;
		}
	}

	Authority::PoseRest &Authority::RestAt(uint64_t entity) {
		const PoseSeat seat = PoseSeatOf(ecs::Entity{entity});
		return Rests[seat.Block][seat.Page][seat.Index];
	}

	bool Authority::StandsExact(const Crossing &crossing, ecs::Entity entity) const {
		if (!crossing.Rests) return false;
		const PoseSeat seat = PoseSeatOf(entity);
		if (seat.Block >= Rests.size() || seat.Page >= Rests[seat.Block].size()) return true;
		const std::vector<PoseRest> &page = Rests[seat.Block][seat.Page];
		// One that has not changed since this authority began stands still.
		return page.empty() || page[seat.Index].Entity != entity.Id || page[seat.Index].Exact;
	}

	void Authority::AddRested(
		ecs::Store &store, Crossing &crossing, std::span<const ecs::ComponentId> suppressors
	) {
		SuppressorCheck suppressed(store, suppressors);
		core::ByteWriter compact;
		core::ByteWriter exact;
		const ecs::TypeDescriptor &descriptor = *crossing.Descriptor;
		// A part of the pages each round, all of them in `REST_ROUNDS`.
		for (std::vector<std::vector<PoseRest>> &pages : Rests) {
			for (size_t page = ObservationRound % REST_ROUNDS; page < pages.size(); page += REST_ROUNDS) {
				for (PoseRest &rest : pages[page]) {
					if (rest.Exact || ObservationRound - rest.ChangedAt <= REST_ROUNDS) continue;
					const ecs::Entity entity{rest.Entity};
					const void *value =
						store.Alive(entity) ? store.GetComponent(entity, crossing.Id) : nullptr;
					if (value == nullptr) {
						rest = {};
						continue;
					}
					if (suppressed(entity)) continue;
					compact.Clear();
					exact.Clear();
					descriptor.Wire.Write(compact, value, 1);
					descriptor.Wire.WriteExact(exact, value, 1);
					rest.Exact = true;
					// What a client holds is already right.
					if (std::ranges::equal(compact.Bytes(), exact.Bytes())) continue;
					rest.ChangedAt = ObservationRound;
					crossing.Rows.push_back({rest.Entity, static_cast<const std::byte *>(value)});
				}
			}
		}
	}

	uint32_t Authority::OfferPose(
		Lane &lane, Client &client, ecs::Entity entity, const PoseCode &code, core::ByteWriter &into
	) const {
		Client::PoseSent sent;
		sent.Code = code;

		const PoseSeat seat = PoseSeatOf(entity);
		if (client.PoseSlotOf.size() <= seat.Block) client.PoseSlotOf.resize(seat.Block + size_t{1});
		auto &pages = client.PoseSlotOf[seat.Block];
		if (pages.size() <= seat.Page) pages.resize(seat.Page + size_t{1});
		std::vector<uint32_t> &page = pages[seat.Page];
		if (page.empty()) page.assign(POSE_PAGE, NO_POSE);
		uint32_t &held = page[seat.Index];
		if (held == NO_POSE) {
			if (!client.FreePoseSlots.empty()) {
				held = client.FreePoseSlots.back();
				client.FreePoseSlots.pop_back();
			} else if (client.PoseSlots.size() < MAXIMUM_POSE_SLOTS) {
				held = static_cast<uint32_t>(client.PoseSlots.size());
				client.PoseSlots.emplace_back();
			} else {
				return NO_POSE;
			}
			client.PoseSlots[held] = Client::PoseSlot{.Entity = entity.Id};
		}
		sent.Slot = held;

		const Client::PoseSlot &slot = client.PoseSlots[sent.Slot];
		const uint64_t age = slot.HasBase ? ObservationRound - slot.BaseRevision : UINT64_MAX;
		sent.Revision = ObservationRound;
		sent.Entity = entity.Id;
		sent.Bind = !slot.Bound;
		WritePose(
			into,
			sent.Slot,
			sent.Code,
			slot.HasBase ? &slot.Base : nullptr,
			age,
			sent.Bind ? entity : ecs::Entity{}
		);
		lane.Poses.push_back(sent);
		return static_cast<uint32_t>(lane.Poses.size() - 1);
	}

	void Authority::ReleasePoses(Client &client, std::span<const ecs::Entity> entities) {
		for (const ecs::Entity entity : entities) {
			const PoseSeat seat = PoseSeatOf(entity);
			if (seat.Block >= client.PoseSlotOf.size()) continue;
			auto &pages = client.PoseSlotOf[seat.Block];
			if (seat.Page >= pages.size() || pages[seat.Page].empty()) continue;
			const uint32_t slot = std::exchange(pages[seat.Page][seat.Index], NO_POSE);
			if (slot == NO_POSE) continue;
			client.PoseSlots[slot] = Client::PoseSlot{};
			client.FreePoseSlots.push_back(slot);
		}
	}

	void Authority::AcknowledgePoses(Client &client, uint64_t revision) {
		// Publications older than the acknowledged one were either lost or
		// superseded, and the receiver acknowledges only forwards.
		while (!client.PosesSent.empty() && client.PosesSent.front().Revision <= revision) {
			const Client::PoseSent &sent = client.PosesSent.front();
			if (sent.Revision == revision && sent.Slot < client.PoseSlots.size() &&
				client.PoseSlots[sent.Slot].Entity == sent.Entity) {
				Client::PoseSlot &slot = client.PoseSlots[sent.Slot];
				slot.Bound = slot.Bound || sent.Bind;
				slot.HasBase = true;
				slot.BaseRevision = revision;
				slot.Base = sent.Code;
			}
			client.PosesSent.pop_front();
		}
	}

	void Authority::ResetPoses(Client &client) {
		client.PoseSlots.clear();
		client.PoseSlotOf.clear();
		client.FreePoseSlots.clear();
		client.PosesSent.clear();
	}

	size_t Authority::FitTick(Client &client, uint64_t tick) const {
		// Behind an unanswered tick, every value in it is offered again with the
		// new ones. On a lossy link that makes the next tick bigger, less likely
		// to arrive whole and so less likely to be answered, until the client is
		// sent the world again for nothing. A smaller tick gets through, and what
		// it leaves out has waited longest next time.
		const bool waiting = client.Streamed > client.Applied;
		if (waiting && ObservationRound - client.WaitingRound > client.AnswerRounds + SILENT_ROUNDS) {
			const size_t held = std::min(client.MessageRoom, client.LastMessages);
			client.MessageRoom = std::max<size_t>(held / 4, 1);
			// Smaller ticks get their own chance before the world is sent again.
			if (client.MessageRoom < held) client.BehindSince = tick;
			client.RoomRound = ObservationRound;
			client.WaitingRound = ObservationRound;
		}
		return std::min(client.MessageRoom, Settings_.MessagesPerTick);
	}

	void Authority::Record(Lane &lane, Client &client, const Placement &placed) {
		if (placed.Values > 0) {
			if (client.Streamed <= client.Applied) {
				client.BehindSince = lane.Tick;
				client.WaitingRound = ObservationRound;
			}
			client.StreamedBefore = client.Streamed;
			client.Streamed = lane.Tick;
		}

		for (size_t position = 0; position < placed.Values; position++) {
			const Candidate &candidate = lane.Candidates[lane.Order[position]];
			Outstanding &pending = client.Unconfirmed[lane.SourceSlot[candidate.Entry]].Reseat(
				candidate.Seat, candidate.Entity.Id
			);
			pending.Carry(ObservationRound);
			pending.WaitingSince = 0;
			lane.SlotBytes[lane.SourceSlot[candidate.Entry]] += candidate.WireBytes();
			if (candidate.Pose != NO_POSE) {
				client.PosesSent.push_back(lane.Poses[candidate.Pose]);
				// A receiver that never acknowledges cannot grow this for ever.
				if (client.PosesSent.size() > MAXIMUM_POSES_SENT) client.PosesSent.pop_front();
			}
		}

		const size_t deferred = lane.Candidates.size() - placed.Values;
		lane.Stats.Deferred += deferred;
		client.Behind = deferred;
		if (deferred > 0) {
			for (const Candidate &candidate : lane.Candidates)
				if (!candidate.Placed)
					lane.Stats.Stalest = std::max(lane.Stats.Stalest, lane.Tick - candidate.WaitingSince);
		}

		static const core::LogCategory rowTrace("replication-row");
		if (!rowTrace.Enabled(core::LogLevel::Trace)) return;
		for (const Candidate &candidate : lane.Candidates) {
			if (Components[lane.SourceSlot[candidate.Entry]].Text() != "scene.Humanoid") continue;
			ENGINE_LOG(
				core::LogLevel::Trace,
				"replication-row",
				"stage=pack authority={} peer={} generation={} entity={} tick={} placed={} waiting_since={}",
				static_cast<const void *>(this),
				static_cast<const void *>(&client),
				client.Generation,
				candidate.Entity.Id,
				lane.Tick,
				candidate.Placed,
				candidate.WaitingSince
			);
		}
	}

	Authority::Lane::Timed::Timed(Lane &lane, Phase phase)
		: Into(lane.Spent[static_cast<size_t>(phase)]), Began(core::Clock::Nanoseconds()) {}

	Authority::Lane::Timed::~Timed() {
		Into += static_cast<double>(core::Clock::Nanoseconds() - Began);
	}

	void Authority::SelectVisible(Lane &lane, ClientId handle, const ecs::Store &store) {
		// **`Bearing` rather than the whole store, which is the same set by a
		// shorter road.** `Survey` has just built the sorted ids of everything
		// carrying a replicated component, so walking the store and asking
		// whether each entity is in that list is an archetype walk plus a binary
		// search per entity to arrive at a list already in hand - once per
		// client, so on a full server it is that walk two hundred times.
		//
		// It also leaves `Visible` ascending by handle, which the structural
		// pass takes rather than re-deriving.
		lane.Visible.clear();
		lane.Visible.reserve(Bearing.size());
		if (InterestBatch) {
			lane.Accepted.assign(BearingEntities.size(), 0);
			InterestBatch(handle, store, BearingEntities, lane.Accepted);
			for (size_t index = 0; index < BearingEntities.size(); index++) {
				if (lane.Accepted[index] != 0) {
					lane.Visible.push_back(BearingEntities[index]);
				}
			}
			return;
		}

		lane.Accepted.assign(Bearing.size(), 1);
		for (size_t index = 0; index < Bearing.size(); index++) {
			const ecs::Entity entity{Bearing[index]};
			if (!Interest || Interest(handle, entity, store))
				lane.Visible.push_back(entity);
			else
				lane.Accepted[index] = 0;
		}
	}

	void
	Authority::PublishOne(Lane &lane, ClientId handle, Client &client, ecs::Store &store, uint64_t tick) {
		{
			const Lane::Timed timed(lane, Lane::Phase::Interest);
			SelectVisible(lane, handle, store);
		}
		lane.Stats.Visible += lane.Visible.size();
		lane.Tick = tick;

		Structure structure;
		structure.Tick = tick;

		if (client.Said + 1 < ObservationRound) {
			if (client.UnsaidTo <= client.SettledHeld) client.UnsaidFrom = client.Said + 1;
			client.UnsaidTo = ObservationRound - 1;
		}
		client.Said = ObservationRound;

		{
			const Lane::Timed timed(lane, Lane::Phase::Structure);
			// After a pass `Known` equals the visible list, so the same list with
			// no change to `Known` since owes no create, destroy or forget.
			const bool repeated = client.StructureKnownRevision == client.KnownRevision &&
								  lane.Visible == client.StructureVisible;
			if (!repeated) {
				const auto gone = [&store, &structure](ecs::Entity known) {
					(store.Alive(known) ? structure.Forgotten : structure.Destroyed).push_back(known);
				};
				if (client.StructureKnownRevision == client.KnownRevision) {
					// `StructureVisible` is `Known` in order while nothing has
					// edited `Known` since, and two ordered lists are compared in
					// one walk. What comes out is in order too.
					const std::vector<ecs::Entity> &held = client.StructureVisible;
					size_t before = 0;
					for (const ecs::Entity entity : lane.Visible) {
						while (before < held.size() && held[before].Id < entity.Id)
							gone(held[before++]);
						if (before < held.size() && held[before].Id == entity.Id)
							before++;
						else
							structure.Created.push_back(entity);
					}
					while (before < held.size())
						gone(held[before++]);
				} else {
					for (const ecs::Entity entity : lane.Visible)
						if (!client.Known.contains(entity.Id)) structure.Created.push_back(entity);

					// `Visible` is already ascending by handle, because the walk
					// above takes `Bearing` in order.
					for (const uint64_t known : client.Known)
						if (!std::ranges::binary_search(lane.Visible, known, {}, &ecs::Entity::Id))
							gone(ecs::Entity{known});

					std::ranges::sort(structure.Destroyed, {}, &ecs::Entity::Id);
					std::ranges::sort(structure.Forgotten, {}, &ecs::Entity::Id);
				}

				for (const ecs::Entity entity : structure.Created) {
					client.Known.insert(entity.Id);
				}
				for (const ecs::Entity entity : structure.Destroyed) {
					client.Known.erase(entity.Id);
					client.AttributeAcked.erase(entity.Id);
				}
				for (const ecs::Entity entity : structure.Forgotten) {
					client.Known.erase(entity.Id);
					client.AttributeAcked.erase(entity.Id);
				}
				ReleasePoses(client, structure.Destroyed);
				ReleasePoses(client, structure.Forgotten);

				if (!structure.Created.empty() || !structure.Destroyed.empty() ||
					!structure.Forgotten.empty())
					client.KnownRevision++;
				client.StructureVisible = lane.Visible;
				client.StructureKnownRevision = client.KnownRevision;
			}
			if (!structure.Created.empty() || !structure.Destroyed.empty() || !structure.Forgotten.empty()) {
				CountOwed(store, structure);
				EmitStructure(client, structure);
			}
		}

		lane.Appearing.clear();
		for (const ecs::Entity entity : structure.Created) {
			lane.Appearing.push_back(entity.Id);
		}

		const size_t structureMessages = client.Outgoing.size();
		const size_t structureEdits = client.Edits.size();
		for (const std::vector<std::byte> &message : client.Outgoing)
			lane.Stats.StructureBytes += message.size();
		lane.Stats.Entered += structure.Created.size();
		lane.Stats.Forgotten += structure.Forgotten.size();
		client.Behind = 0;

		Delta delta;
		delta.Tick = tick;
		delta.Revision = ObservationRound;
		delta.Origin = OriginOf(store);
		delta.BaselineRevision = client.AppliedRevision;
		delta.Baseline = client.Applied;
		delta.ConsumedInput = client.ConsumedInput;

		client.FinalAt = NOWHERE;
		BuildComponents(lane, store, client);
		client.Repairing.clear();
		client.Owes = StillOwed(lane, client);

		if (!lane.Candidates.empty()) {
			const size_t messages = FitTick(client, lane.Tick);
			// The lower of what the path will carry, what this module is willing
			// to produce, and what the message count leaves for rows once every
			// message has paid its own overhead and one entry's.
			const size_t allowance = std::min(Settings_.BytesPerTick, client.AllowanceBytes);
			const size_t rowRoom = Settings_.ChunkBytes - std::min(Settings_.ChunkBytes, MESSAGE_OVERHEAD);
			const size_t spend = std::min(allowance, SaturatingProduct(messages, Settings_.ChunkBytes));

			// **Nothing is ranked on a tick that fits.** One that cannot is known
			// before it is packed, because a message is at least the rows in it.
			//
			// A transport can admit fewer messages than the authority budget.
			// Preserved refusal ages must order that next pass even if Pack fits it all.
			const bool ranked = client.TransportRefusedValues ||
								lane.RowBytes > std::min(allowance, SaturatingProduct(messages, rowRoom));
			client.TransportRefusedValues = false;
			if (ranked) {
				Prioritise(lane, handle, spend);
			} else {
				lane.Order.resize(lane.Candidates.size());
				std::iota(lane.Order.begin(), lane.Order.end(), uint32_t{0});
			}

			const auto pack = [&] {
				const Lane::Timed timed(lane, Lane::Phase::Pack);
				KeepCompanions(lane);
				return Pack(lane, client, delta, messages);
			};
			Placement placed = pack();
			if (!ranked && placed.Values < lane.Candidates.size()) {
				client.Outgoing.resize(structureMessages);
				client.Carried_.resize(structureMessages);
				client.Edits.resize(structureEdits);
				client.ValueEdits.clear();
				Prioritise(lane, handle, spend);
				placed = pack();
			}

			const Lane::Timed recorded(lane, Lane::Phase::Record);
			Record(lane, client, placed);
			if (placed.Values > 0) client.LastMessages = client.Outgoing.size() - structureMessages;
		} else if (client.ConsumedInput > client.AcknowledgedInput || !client.Stamps.empty()) {
			delta.Structures = client.Structures;
			delta.Settled = SettledBy(lane, client);
			const auto encoded = Encode(delta);
			size_t spent = 0;
			for (const auto &message : client.Outgoing)
				spent += message.size();
			const size_t allowance = std::min(Settings_.BytesPerTick, client.AllowanceBytes);
			if (client.Outgoing.size() < Settings_.MessagesPerTick && spent <= allowance &&
				encoded.size() <= allowance - spent) {
				client.IssuedRevision = ObservationRound;
				client.FinalAt = client.Outgoing.size();
				client.Outgoing.push_back(encoded);
				client.Carried_.push_back({});
			}
		}

		// Last, so that the byte budget turns this away before it turns away
		// anything that matters. A lost audit costs one rotation and a lost
		// delta costs a client its agreement with the world.
		{
			const Lane::Timed timed(lane, Lane::Phase::Audit);
			EmitAudit(lane, store, handle, client, tick);
		}

		for (const std::vector<std::byte> &message : client.Outgoing) {
			lane.Stats.Bytes += message.size();
		}
		lane.Stats.Messages += client.Outgoing.size();
		if (Observations != nullptr) {
			uint64_t bytes = 0;
			for (const auto &message : client.Outgoing)
				bytes += message.size();
			Observations->Record({
				ReplicationHook::AuthorityPublished,
				AuthorityPublishedObservation{
					ExchangeIdentity{
						.World = ObservationWorld,
						.Authority = ObservationAuthority,
						.Client = handle,
						.Baseline = client.Applied,
						.Tick = tick,
						.Round = ObservationRound,
						.BaselineAvailable = true,
						.TickAvailable = true,
					},
					static_cast<uint32_t>(client.Outgoing.size()),
					bytes,
					false,
				},
			});
		}
	}

	size_t Authority::LanesFor(size_t clients) const {
		// **Below the threshold the loop stays exactly the loop it was**, which
		// is the whole of the measurement: dispatching costs a batch, a lane's
		// scratch is cold, and a client's publish is not big enough to pay for
		// either until there are enough of them. See
		// `AuthoritySettings::ParallelClientThreshold` for the number and where
		// it came from.
		if (clients < Settings_.ParallelClientThreshold) {
			return 1;
		}

		// The caller drains ranges alongside the pool, so it is a lane too. A
		// lane per client past that point would be lanes that never run.
		const size_t available = static_cast<size_t>(parallel::Jobs::WorkerCount()) + 1;
		return std::min(clients, available);
	}

	void Authority::ResetPublishStatistics() {
		Stats_.BearingScans = 0;
		Stats_.BearingRows = 0;
		Stats_.SignedRows = 0;
		Stats_.SignedBytes = 0;
		Stats_.ReusedSignatures = 0;
		Stats_.Messages = 0;
		Stats_.Bytes = 0;
		Stats_.SnapshotBytes = 0;
		Stats_.StructureBytes = 0;
		Stats_.Entered = 0;
		Stats_.Forgotten = 0;
		Stats_.Visible = 0;
		Stats_.Resnapshots = 0;
		Stats_.Deferred = 0;
		Stats_.Offered = 0;
		Stats_.Ranked = 0;
		Stats_.Refined = 0;
		Stats_.Stalest = 0;
		Stats_.Audits = 0;
		Stats_.AuditBytes = 0;
	}

	void Authority::Publish(ecs::Store &store, uint64_t tick) {
		// **Instrumented per phase and not per client**, which is the shape a
		// two-hundred-client host forces: `FrameGraph::MAXIMUM_SPANS` is 4096 and
		// a span per client per phase would spend the frame's whole budget on
		// the instrumentation. Every client's visibility walk shares one stack in
		// the folded output, which is the number a reader wants anyway - what one
		// client costs is this over the client count.
		//
		// **Recovery has a producer scope for Tracy and heap attribution; the other
		// per-client phases have no `ENGINE_PROFILE` scope**, because they run on a
		// worker and `core::FrameGraph` drops a span it did not open on the recording
		// thread. Each lane retains its nanoseconds in `Lane::Spent`, and
		// `ReportPhases` reports those totals on the owner thread to the graph and
		// `core::Metrics` as histograms for a headless server to drain.
		ENGINE_PROFILE_CAT("Authority::Publish", core::ProfileCategory::Network);
		ResetPublishStatistics();
		if (Count() == 0) {
			return;
		}

		Survey(store);
		PublishAfterSurvey(store, tick);
	}

	size_t Authority::PublishMany(std::span<const PublishRequest> requests) {
		if (requests.empty()) {
			return 0;
		}
		if (requests.size() == 1) {
			PublishRequest request = requests.front();
			const bool active = request.Source.Count() > 0;
			request.Source.Publish(request.World, request.Tick);
			return active ? 1 : 0;
		}

		ENGINE_PROFILE_CAT("Authority::PublishMany", core::ProfileCategory::Network);

		struct SignWork {
			Authority *Source = nullptr;
			size_t Slot = 0;
		};
		static thread_local std::vector<size_t> active;
		static thread_local std::vector<SignWork> signing;
		active.clear();
		signing.clear();

		{
			ENGINE_PROFILE_CAT("Authority::PrepareMany", core::ProfileCategory::Network);
			for (size_t index = 0; index < requests.size(); index++) {
				Authority &source = requests[index].Source;
				source.ResetPublishStatistics();
				if (source.Count() == 0) {
					continue;
				}

				source.ResolveSurvey(requests[index].World);
				active.push_back(index);
			}
		}

		struct WorldRound {
			ecs::Store *World = nullptr;
			Authority *Source = nullptr;
			WorldSurvey *Survey = nullptr;
		};
		std::vector<WorldRound> worlds;
		worlds.reserve(active.size());
		for (const size_t index : active) {
			const PublishRequest &request = requests[index];
			auto found = std::find_if(worlds.begin(), worlds.end(), [&](const WorldRound &round) {
				return round.World == &request.World;
			});
			if (found == worlds.end()) {
				request.Source.BearingScratch.UnionIds.clear();
				worlds.push_back({&request.World, &request.Source, &request.Source.BearingScratch});
				found = std::prev(worlds.end());
			}
			found->Survey->UnionIds.insert(
				found->Survey->UnionIds.end(), request.Source.Resolved.begin(), request.Source.Resolved.end()
			);
		}
		for (WorldRound &round : worlds) {
			GatherBearing(*round.World, *round.Survey);
			++round.Source->Stats_.BearingScans;
			round.Source->Stats_.BearingRows += round.Survey->WalkedRows;
		}

		std::vector<Authority *> shared;
		for (size_t at = 0; at < active.size(); ++at) {
			const PublishRequest &request = requests[active[at]];
			shared.clear();
			for (size_t prior = 0; prior < at; ++prior) {
				const PublishRequest &candidate = requests[active[prior]];
				if (&candidate.World == &request.World) shared.push_back(&candidate.Source);
			}
			const auto round = std::find_if(worlds.begin(), worlds.end(), [&](const WorldRound &value) {
				return value.World == &request.World;
			});
			request.Source.PrepareSurvey(request.World, *round->Survey, shared);
			for (const size_t slot : request.Source.ResignWork)
				signing.push_back({&request.Source, slot});
		}

		{
			ENGINE_PROFILE_CAT("Authority::Resign::sign many", core::ProfileCategory::Network);
			const parallel::Jobs::Itemised itemised;
			std::vector<SignWork> *workList = &signing;
			parallel::Jobs::For(signing.size(), 1, [workList](size_t begin, size_t end) {
				for (size_t index = begin; index < end; index++) {
					const SignWork &work = (*workList)[index];
					SignSlot(work.Source->Signatures[work.Slot]);
				}
			});
		}

		{
			ENGINE_PROFILE_CAT("Authority::FinishMany", core::ProfileCategory::Network);
			for (size_t at = 0; at < active.size(); ++at) {
				const PublishRequest &request = requests[active[at]];
				for (Signature &signature : request.Source.Signatures) {
					if (!signature.SharedSource) continue;
					signature.Hashed = signature.SharedSource->Hashes;
					signature.SharedSource = nullptr;
					CompareSignature(signature);
				}
				request.Source.ReportSignatures();
				shared.clear();
				for (size_t prior = 0; prior < at; ++prior) {
					const PublishRequest &candidate = requests[active[prior]];
					if (&candidate.World == &request.World) shared.push_back(&candidate.Source);
				}
				request.Source.FinishSurvey(request.World, shared);
			}
			for (const size_t index : active) {
				const PublishRequest &request = requests[index];
				request.Source.PublishAfterSurvey(request.World, request.Tick);
			}
		}

		return active.size();
	}

	void Authority::PublishAfterSurvey(ecs::Store &store, uint64_t tick) {
		ObservationRound++;
		// --- what has to happen on the thread that owns the store ------------
		//
		// **A join is the one part of a publish that builds a world**: a scratch
		// `ecs::Store`, an entity per row and a component per row. Every one of
		// those calls `Store::RequireOwningThread`, which aborts rather than
		// races, so the copying stays here. Writing the copy out does not, and
		// goes to the workers as the steady-state half does. That is the same
		// split `Resign` already makes one function up, for the same reason.
		//
		// It is also bounded in a way the steady state is not: a client joins
		// once, and the listener staggers arrivals.
		Steady.clear();
		if (Lanes.empty()) {
			Lanes.resize(1);
		}
		Lane &owner = Lanes.front();

		{
			ENGINE_PROFILE_CAT("Authority::Streaming", core::ProfileCategory::Network);

			// In three passes: what each client is owed and a copy of it, then the
			// writing of every copy at once, then the messages in client order.
			ImageSet images;
			size_t blobs = 0;
			for (size_t index = 0; index < Clients.size(); index++) {
				Client &client = Clients[index];
				if (!client.Live) {
					continue;
				}

				const ClientId handle{static_cast<uint32_t>(index), client.Generation};
				client.Outgoing.clear();
				client.Carried_.clear();
				client.Edits.clear();
				client.ValueEdits.clear();
				// Until `PublishOne` says otherwise, which a client that waits for a
				// copy of the world does not get to.
				client.Owes = true;

				// Keep the baseline bytes until acknowledged so a lost final
				// chunk or acknowledgement can be retried without taking a new image.
				for (Staged &staged : client.Snapshots) {
					if (!staged.Bytes.empty() && staged.Revision <= client.AppliedRevision) {
						staged.Bytes.clear();
						staged.Bytes.shrink_to_fit();
						staged.Sent = 0;
					}
				}
				for (auto &schema : client.Schemas) {
					auto &definition = schema.Definition;
					if (!definition.Bytes.empty() && definition.Sent == definition.Bytes.size()) {
						definition.Bytes.clear();
						definition.Bytes.shrink_to_fit();
						definition.Sent = 0;
					}
				}

				if (Owed(client) == 0 && client.AwaitingSnapshotRevision > client.AppliedRevision) {
					RetainStreamingChanges(store, client, tick);
					if (client.SnapshotRetryRound == 0) client.SnapshotRetryRound = ObservationRound;
					// Publication attempts keep recovery alive while simulation is paused.
					if (ObservationRound - client.SnapshotRetryRound < Settings_.ResnapshotAfterTicks)
						continue;
					for (Staged &staged : client.Snapshots)
						staged.Sent = 0;
					client.SnapshotRetryRound = 0;
				}

				// Every row confirmed is a client in agreement, though the last tick
				// that repeated some of them never got there whole.
				if (client.Streamed > client.Applied &&
					std::ranges::all_of(client.Unconfirmed, [](const auto &rows) {
						return rows.Size() == 0;
					}))
					client.Streamed = client.Applied;
				const bool adrift =
					Owed(client) == 0 && client.Applied > 0 && client.Streamed > client.Applied &&
					tick > std::max(client.Applied, client.BehindSince) + Settings_.ResnapshotAfterTicks;
				const bool joining = Owed(client) == 0 && client.Known.empty() && client.AppliedRevision == 0;
				if (joining && JoinReady && !JoinReady(handle, store)) continue;
				bool schemasChanged = false;
				if (Owed(client) == 0 && client.SchemaRevision != SchemaRevision) {
					client.SchemaRevision = SchemaRevision;
					for (size_t slot = 0; slot < Components.size(); ++slot) {
						if (Automatic[slot] && !Enabled[slot] &&
							client.ActiveSchemas.contains(Components[slot]))
							schemasChanged = true;
					}
				}
				if (Owed(client) == 0 && !schemasChanged) {
					const bool unknown =
						std::any_of(Crossings.begin(), Crossings.end(), [&](const Crossing &crossing) {
							return crossing.Sendable && crossing.Description != nullptr &&
								   !client.ActiveSchemas.contains(crossing.Descriptor->Name);
						});
					if (unknown) {
						SelectVisible(owner, handle, store);
						for (const Crossing &crossing : Crossings) {
							if (!crossing.Sendable || crossing.Description == nullptr ||
								client.ActiveSchemas.contains(crossing.Descriptor->Name))
								continue;
							if ((crossing.Resource && store.ResourceById(crossing.Id) != nullptr) ||
								std::any_of(
									owner.Visible.begin(), owner.Visible.end(), [&](ecs::Entity entity) {
										return store.HasComponent(entity, crossing.Id);
									}
								))
								schemasChanged = true;
						}
					}
				}

				// A fresh world snapshot includes current changes. An older blob or a
				// new oversized slice needs recovery for changes outside its captured rows.
				if (Owed(client) > 0 || (!joining && !adrift && !client.Oversize.empty()))
					RetainStreamingChanges(store, client, tick);

				StagedClient staged;
				staged.Index = static_cast<uint32_t>(index);
				if (joining || adrift || schemasChanged) {
					// **Bounded, and the bound is why a server can be joined at
					// all.** See `AuthoritySettings::JoinsPerTick`: a client
					// turned away here is sent nothing this tick and is still
					// joining on the next, which is one tick of waiting against
					// a tick that used to build every arriving client's world
					// before it answered anybody.
					if (Settings_.JoinsPerTick > 0 && blobs >= Settings_.JoinsPerTick) {
						continue;
					}
					blobs++;

					if (adrift) {
						Stats_.Resnapshots++;
					}

					// **The interest walk is here rather than above it**,
					// because a client part way through a join is being sent a
					// blob taken when it started and asking again would be a
					// walk of the world whose answer is thrown away. That walk
					// used to run for every client on every tick of every join.
					SelectVisible(owner, handle, store);
					Stats_.Visible += owner.Visible.size();
					BeginSnapshot(owner, handle, client, store, images, staged);
				} else if (Owed(client) == 0 && !client.Oversize.empty()) {
					// **After the two above and never beside them.** A join or a
					// re-snapshot carries these entities in the world blob, so
					// staging a slice as well would send the same bytes twice -
					// and the list is cleared by `BeginSnapshot` for exactly
					// that reason. Owed nothing, because a blob part way out
					// must not be replaced by one taken later.
					(void)StageOversize(owner, handle, client, store, images, staged);
				}

				if (staged.World != NOWHERE || staged.Slice != NOWHERE || Owed(client) > 0)
					images.Clients.push_back(std::move(staged));
				else
					Steady.push_back(static_cast<uint32_t>(index));
			}

			PackImages(images);

			ENGINE_PROFILE_CAT("Authority::StreamOwed", core::ProfileCategory::Network);
			const size_t settled = Steady.size();
			for (const StagedClient &staged : images.Clients) {
				Client &client = Clients[staged.Index];
				if (staged.World != NOWHERE)
					FinishSnapshot(client, store, images, staged, tick);
				else if (staged.Slice != NOWHERE)
					FinishOversize(client, store, images, staged, tick);

				// A blob that could not be written leaves nothing to stream.
				if (Owed(client) > 0)
					StreamOwed(ClientId{staged.Index, client.Generation}, client, tick);
				else
					Steady.push_back(staged.Index);
			}
			if (Steady.size() != settled) std::ranges::sort(Steady);
		}

		if (Steady.empty()) {
			ReportBytes(0);
			return;
		}

		// --- the steady state, one lane per thread ---------------------------
		//
		// **Rule 5, and the two halves of it are separate claims.** The batch
		// blocks, so the tick is still one thing that starts and finishes and
		// nothing lands a tick later on a slower machine. And the bytes a client
		// receives do not depend on which lane published it: every client writes
		// only into its own `Client` and its lane's scratch, everything shared -
		// `Bearing`, `Crossings`, `Signatures`, the store - is read and never
		// written, and the counters merge by sum and maximum. So a run with
		// twenty-three workers and a run with none produce the same recording,
		// which is what `just determinism` and `just replay-check` check.
		//
		// **Striped rather than blocked**, because a lane's cost is the sum of
		// its clients' and those are near enough identical: the same world, the
		// same slot list, and an interest walk over the same `Bearing`. Blocks
		// would leave the last lane short whenever the client count is not a
		// multiple of the lane count.
		const size_t lanes = LanesFor(Steady.size());
		if (Lanes.size() < lanes) {
			Lanes.resize(lanes);
		}
		for (size_t at = 0; at < lanes; at++) {
			Lanes[at].Stats = Lane::Tally{};
			Lanes[at].Spent = {};
			Lanes[at].SlotBytes.assign(Components.size(), 0);
			Lanes[at].AuditTooLarge = false;
		}

		const auto publishLane = [this, &store, tick, lanes](size_t begin, size_t end) {
			for (size_t at = begin; at < end; at++) {
				Lane &lane = Lanes[at];
				for (size_t position = at; position < Steady.size(); position += lanes) {
					Client &client = Clients[Steady[position]];
					const ClientId handle{Steady[position], client.Generation};
					PublishOne(lane, handle, client, store, tick);
				}
			}
		};

		{
			ENGINE_PROFILE_CAT("Authority::Steady", core::ProfileCategory::Network);

			if (lanes <= 1) {
				publishLane(0, 1);
			} else {
				// A minimum of two, because a lane is an expensive unit of work by
				// construction - `LanesFor` has already decided there is enough of
				// it - and the default derives one from the grain on the
				// assumption that an index is cheap.
				const parallel::Jobs::Itemised itemised;
				parallel::Jobs::For(lanes, 1, publishLane, 2);
			}
		}

		for (size_t at = 0; at < lanes; at++) {
			const Lane &lane = Lanes[at];
			Stats_.Messages += lane.Stats.Messages;
			Stats_.Bytes += lane.Stats.Bytes;
			Stats_.StructureBytes += lane.Stats.StructureBytes;
			Stats_.Entered += lane.Stats.Entered;
			Stats_.Forgotten += lane.Stats.Forgotten;
			Stats_.Visible += lane.Stats.Visible;
			Stats_.Deferred += lane.Stats.Deferred;
			Stats_.Offered += lane.Stats.Offered;
			Stats_.Ranked += lane.Stats.Ranked;
			Stats_.Refined += lane.Stats.Refined;
			Stats_.Audits += lane.Stats.Audits;
			Stats_.AuditBytes += lane.Stats.AuditBytes;
			Stats_.Oversized += lane.Stats.Oversized;
			Stats_.Stalest = std::max(Stats_.Stalest, lane.Stats.Stalest);

			// Applied here rather than where it was found, because a worker
			// writing a setting every other lane is reading is a data race. See
			// `Lane::AuditTooLarge`.
			if (lane.AuditTooLarge) {
				Settings_.Audit.Enabled = false;
			}
		}

		ReportPhases(lanes);
		ReportBytes(ReportRowBytes(lanes));
	}

	// Every byte a publish built, snapshot chunks included, so a headless
	// server's `--metrics-every` shows what each tick put on the wire and why.
	void Authority::ReportBytes(size_t rows) const {
		const size_t steady = Stats_.Bytes - Stats_.SnapshotBytes - Stats_.StructureBytes;
		core::Metrics::Observe("replication.publish.bytes", static_cast<double>(Stats_.Bytes));
		core::Metrics::Count("replication.bytes.join", Stats_.SnapshotBytes);
		core::Metrics::Count("replication.bytes.structure", Stats_.StructureBytes);
		core::Metrics::Count("replication.bytes.steady", steady);
		// The steady bytes in full: the rows below by component, the audits, and what
		// the messages say around their rows, ticks and component names above all.
		core::Metrics::Count("replication.bytes.audit", Stats_.AuditBytes);
		core::Metrics::Count(
			"replication.bytes.envelope", steady - std::min(steady, Stats_.AuditBytes + rows)
		);
	}

	// What each component's rows came to over every client, which is where to
	// look when a world sends more than it should.
	size_t Authority::ReportRowBytes(size_t lanes) {
		size_t all = 0;
		for (size_t slot = RowByteCounters.size(); slot < Components.size(); slot++)
			RowByteCounters.push_back("replication.bytes.row." + std::string(Components[slot].Text()));
		for (size_t slot = 0; slot < Components.size(); slot++) {
			uint64_t bytes = 0;
			for (size_t at = 0; at < lanes; at++)
				bytes += Lanes[at].SlotBytes[slot];
			if (bytes != 0) core::Metrics::Count(RowByteCounters[slot], static_cast<double>(bytes));
			all += bytes;
		}
		return all;
	}

	// Folds every lane's phase timings into the frame graph and the metrics
	// sink, on the thread that owns both.
	void Authority::ReportPhases(size_t lanes) {
		// The bar names the spans used, and the metric names beside them. One
		// table rather than two lists, because a phase whose bar and counter
		// were named in two places is a phase that ends up with two meanings.
		static constexpr std::
			array<std::pair<std::string_view, std::string_view>, static_cast<size_t>(Lane::Phase::Count)>
				PHASES = {{
					{"Authority::Interest", "replication.publish.interest"},
					{"Authority::Structure", "replication.publish.structure"},
					{"Authority::PrepareOutstanding", "replication.publish.outstanding"},
					{"Authority::DetectRows", "replication.publish.detect"},
					{"Authority::RecoverRows", "replication.publish.recover"},
					{"Authority::CommitRows", "replication.publish.commit"},
					{"Authority::Score", "replication.publish.score"},
					{"Authority::Sort", "replication.publish.sort"},
					{"Authority::Refine", "replication.publish.refine"},
					{"Authority::Pack", "replication.publish.pack"},
					{"Authority::Record", "replication.publish.record"},
					{"Authority::EmitAudit", "replication.publish.audit"},
					{"Authority::Attributes", "replication.publish.attributes"},
				}};

		for (size_t phase = 0; phase < PHASES.size(); phase++) {
			// **The sum across lanes, not the wall time**, which is the
			// distinction `Universe::Tick` already draws for its own worker
			// bars: this says how much work the publish contained and the
			// `Authority::Steady` scope around it says how long that took. More
			// than one lane makes the first larger than the second, which is the
			// whole point of having them.
			double nanoseconds = 0.0;
			for (size_t at = 0; at < lanes; at++) {
				nanoseconds += Lanes[at].Spent[phase];
			}

			const auto &[bar, counter] = PHASES[phase];
			core::FrameGraph::Report(
				bar, core::ProfileCategory::Network, static_cast<float>(nanoseconds / 1e6)
			);

			// **And the same figure into `core::Metrics`, which is where a
			// headless server can reach it.** The frame graph is a ring the F5
			// overlay reads and a `.folded` capture drains; `Metrics` keeps
			// percentiles and `--metrics-every` prints them, which is the
			// difference between knowing the mean tick and knowing how often one
			// missed.
			core::Metrics::ObserveTime(counter, static_cast<uint64_t>(nanoseconds));
		}

		// **A histogram and not a gauge, which the first version got wrong.** A
		// gauge keeps the value last written, so on a run whose final tick
		// happened to hold two clients it reported one lane for the whole run -
		// a number that is true about one tick and says nothing about any other.
		// How wide a publish spread is a per-tick quantity, so it has a
		// distribution.
		core::Metrics::Observe("replication.publish.lanes", static_cast<double>(lanes));
	}

	void Authority::SetAllowance(ClientId client, size_t bytes, size_t joinBytes) {
		if (Client *found = Reach(client); found != nullptr) {
			found->AllowanceBytes = bytes;
			found->JoinAllowanceBytes = joinBytes;
		}
	}

	void Authority::SetObservations(
		core::Name world, core::Name authority, ReplicationObservations *observations
	) {
		ObservationWorld = world;
		ObservationAuthority = authority;
		Observations = observations;
	}

	std::span<const std::vector<std::byte>> Authority::Outgoing(ClientId client) const {
		const Client *found = Reach(client);
		return found == nullptr ? std::span<const std::vector<std::byte>>{} : found->Outgoing;
	}

	void Authority::Unsent(ClientId client, size_t index) {
		Client *found = Reach(client);
		if (found == nullptr || index >= found->Carried_.size()) {
			return;
		}

		const Carried &carried = found->Carried_[index];
		if (Observations != nullptr) {
			const auto kind = PeekMessageKind(found->Outgoing[index]);
			Observations->Record({
				ReplicationHook::AuthorityDropped,
				AuthorityDroppedObservation{
					ExchangeIdentity{
						.World = ObservationWorld,
						.Authority = ObservationAuthority,
						.Client = client,
						.Baseline = found->Applied,
						.Round = ObservationRound,
						.BaselineAvailable = true,
					},
					kind.value_or(MessageKind::Applied),
					static_cast<uint64_t>(found->Outgoing[index].size()),
					kind.has_value(),
				},
			});
		}

		if (carried.SchemaIndex != NOWHERE && carried.SchemaIndex < found->Schemas.size()) {
			found->SchemaIndex = std::min(found->SchemaIndex, carried.SchemaIndex);
			auto &definition = found->Schemas[carried.SchemaIndex].Definition;
			definition.Sent = std::min(definition.Sent, carried.SchemaOffset);
		}

		if (carried.Values) {
			found->TransportRefusedValues = true;
			found->Behind += carried.ValueCount;
			found->Streamed = found->StreamedBefore;
			// Packing is not transport admission. A refused row keeps its age
			// so repeated backpressure cannot permanently favour the same prefix.
			for (uint32_t at = carried.ValueFirst; at < carried.ValueFirst + carried.ValueCount; ++at) {
				const ValueEdit &edit = found->ValueEdits[at];
				Outstanding &pending = found->Unconfirmed[edit.Slot][edit.Entity];
				if (pending.SentRevision == ObservationRound) pending.Uncarry();
				pending.WaitingSince = edit.WaitingSince;
			}
		}

		// What the refused message said goes again in the next tick, so this one
		// does not leave the client with everything.
		if (carried.Structure) {
			found->Structures--;
			found->Said = std::min(found->Said, ObservationRound - 1);
			if (found->FinalAt != NOWHERE && found->FinalAt < found->Outgoing.size())
				MarkFinal(found->Outgoing[found->FinalAt], found->SettledHeld);
		}

		// A question that was never asked may not be answered. Without this a
		// client could name the tick of an audit the link turned away and be
		// believed, which is the one place its answer would not be bounded by
		// what the server had actually chosen to look at.
		if (carried.Audit) {
			found->Audit = AuditRecord{};
		}

		if (carried.SnapshotOffset != NOWHERE) {
			Staged &staged = found->Snapshots[static_cast<size_t>(carried.Stage)];
			staged.Sent = std::min(staged.Sent, carried.SnapshotOffset);
		}

		for (uint32_t at = carried.First; at < carried.First + carried.Count; at++) {
			const Edit &edit = found->Edits[at];
			if (edit.Restore) {
				found->Known.insert(edit.Entity);
			} else {
				found->Known.erase(edit.Entity);
				found->AttributeAcked.erase(edit.Entity);
			}
		}
		if (carried.Count > 0) found->KnownRevision++;
	}

	bool Authority::Receive(ClientId client, std::span<const std::byte> message) {
		Client *found = Reach(client);
		if (found == nullptr) {
			Stats_.Refused++;
			if (Observations != nullptr)
				Observations->Record({
					ReplicationHook::AuthorityRejected,
					AuthorityRejectedObservation{
						ExchangeIdentity{
							.World = ObservationWorld,
							.Authority = ObservationAuthority,
							.Client = client,
							.Round = ObservationRound
						},
						MessageKind::Applied,
						ApplyStatus::Malformed,
						static_cast<uint64_t>(message.size()),
						false,
					},
				});
			return false;
		}

		core::ByteReader reader(message);
		Message read;
		// **What only an authority says is refused on its kind, unread.** Parsing
		// it first would spend this machine's time on a message that is refused
		// whatever it holds.
		const std::optional<MessageKind> kind = PeekMessageKind(message);
		const bool authorityOnly = kind == MessageKind::Schemas || kind == MessageKind::SnapshotChunk ||
								   kind == MessageKind::Structure || kind == MessageKind::GroupSignatures;
		if (authorityOnly) read.Kind = *kind;
		if (!authorityOnly && !ReadMessage(reader, read, MessageNames::Known)) {
			Stats_.Refused++;
			if (Observations != nullptr)
				Observations->Record({
					ReplicationHook::AuthorityRejected,
					AuthorityRejectedObservation{
						ExchangeIdentity{
							.World = ObservationWorld,
							.Authority = ObservationAuthority,
							.Client = client,
							.Round = ObservationRound
						},
						MessageKind::Applied,
						ApplyStatus::Malformed,
						static_cast<uint64_t>(message.size()),
						false,
					},
				});
			return false;
		}
		auto finish = [&](bool accepted) {
			uint64_t tick = 0;
			uint64_t baseline = found->Applied;
			bool tickAvailable = false;
			bool baselineAvailable = true;
			if (read.Kind == MessageKind::Applied) {
				tick = read.Applied.Tick;
				tickAvailable = true;
			} else if (read.Kind == MessageKind::Delta) {
				tick = read.Delta.Tick;
				baseline = read.Delta.Baseline;
				tickAvailable = true;
			}
			if (Observations != nullptr) {
				const ExchangeIdentity identity{
					.World = ObservationWorld,
					.Authority = ObservationAuthority,
					.Client = client,
					.Baseline = baseline,
					.Tick = tick,
					.Round = ObservationRound,
					.BaselineAvailable = baselineAvailable,
					.TickAvailable = tickAvailable
				};
				if (accepted)
					Observations->Record({
						ReplicationHook::AuthorityReceived,
						AuthorityReceivedObservation{
							identity, read.Kind, static_cast<uint64_t>(message.size())
						},
					});
				else
					Observations->Record({
						ReplicationHook::AuthorityRejected,
						AuthorityRejectedObservation{
							identity,
							read.Kind,
							ApplyStatus::Malformed,
							static_cast<uint64_t>(message.size()),
							true
						},
					});
			}
			return accepted;
		};

		switch (read.Kind) {
		case MessageKind::Input:
			// Before the sequence moves on, so what is refused here can still come
			// again in an `InputsAgain`.
			if (found->Pending.size() >= MAXIMUM_WAITING) {
				Stats_.Refused++;
				return finish(false);
			}
			if (const uint64_t sequence = read.Input.Sequence; sequence != 0) {
				// Taken already, from an `InputsAgain` that overtook it.
				if (sequence <= found->InputSequence) return finish(true);
				// This channel loses nothing, so what a gap skips never comes.
				found->InputSequence = sequence;
			}
			found->Pending.push_back(std::move(read.Input));
			return finish(true);

		case MessageKind::InputsAgain:
			// One that starts past the next input is left alone. To take it would
			// put its inputs before those that `Input` still brings.
			if (read.InputsAgain.First > found->InputSequence + 1) return finish(true);
			for (Input &input : read.InputsAgain.Inputs) {
				if (input.Sequence <= found->InputSequence) continue;
				if (found->Pending.size() >= MAXIMUM_WAITING) {
					Stats_.Refused++;
					return finish(false);
				}
				found->InputSequence = input.Sequence;
				found->InputsFilled++;
				found->Pending.push_back(std::move(input));
			}
			return finish(true);

		case MessageKind::Applied:
			if (read.Applied.Tick == 0 && read.Applied.Revision == 0 && read.Applied.ConsumedInput == 0)
				return finish(true);
			if (read.Applied.ConsumedInput > found->ConsumedInput || read.Applied.Revision == 0 ||
				read.Applied.Revision > found->IssuedRevision || read.Applied.Settled > read.Applied.Revision)
				return finish(false);
			found->SettledHeld = std::max(found->SettledHeld, read.Applied.Settled);
			while (!found->Stamps.empty() && found->Stamps.front().Revision <= found->SettledHeld) {
				found->StampedMessages -= found->Stamps.front().Messages;
				found->StampedBytes -= found->Stamps.front().Bytes;
				found->Stamps.pop_front();
			}
			found->AcknowledgedInput = std::max(found->AcknowledgedInput, read.Applied.ConsumedInput);
			if (const bool poses = (read.Applied.Lanes & LANE_POSES) != 0; poses != found->PosesAccepted) {
				found->PosesAccepted = poses;
				ResetPoses(*found);
			}
			if (read.Applied.Revision > found->AppliedRevision) {
				if (read.Applied.Tick < found->Applied) return finish(false);
				found->AppliedRevision = read.Applied.Revision;
				found->Applied = read.Applied.Tick;
				const uint64_t took = ObservationRound - std::min(read.Applied.Revision, ObservationRound);
				// A world snapshot is many round trips, and says nothing about a tick.
				if (read.Applied.Revision != found->AwaitingSnapshotRevision)
					found->AnswerRounds = (found->AnswerRounds * 7 + took + 4) / 8;
				found->WaitingRound = ObservationRound;
				// One more for each answer to a tick of the present size.
				if (found->MessageRoom < Settings_.MessagesPerTick &&
					read.Applied.Revision > found->RoomRound) {
					found->MessageRoom++;
					found->RoomRound = ObservationRound;
				}
				AcknowledgePoses(*found, found->AppliedRevision);

				// A later publication may omit rows under the recovery budget.
				// Only retire rows carried by the publication actually acknowledged.
				static const core::LogCategory rowTrace("replication-row");
				const bool traceRows = rowTrace.Enabled(core::LogLevel::Trace);
				for (OutstandingSet &unconfirmed : found->Unconfirmed) {
					const auto slot = size_t(&unconfirmed - found->Unconfirmed.data());
					const bool traceSlot = traceRows && Components[slot].Text() == "scene.Humanoid";
					const bool attributes = slot < Crossings.size() && Crossings[slot].Attributes;
					const uint64_t applied = found->AppliedRevision;
					unconfirmed.EraseIf([&, applied](OutstandingSet::Row &row) {
						// An acknowledged attribute entry brings the client's row up
						// to the revision it carried. Only for an instance still
						// known: one that left gets its whole row when it returns.
						const bool carried = row.Value.Confirmed(applied, ObservationRound);
						// One that changed since still says that the client has what
						// it was then.
						if (!carried && row.Value.CarriedBy(applied)) {
							row.Value.Initial = false;
							row.Value.Since = Outstanding::Low(applied + 1);
						}
						if (attributes && carried && row.Value.Through != 0 &&
							found->Known.contains(row.Entity)) {
							uint64_t &acked = found->AttributeAcked[row.Entity];
							acked = std::max(acked, row.Value.Through);
						}
						if (traceSlot && carried)
							ENGINE_LOG(
								core::LogLevel::Trace,
								"replication-row",
								"stage=retire authority={} peer={} generation={} entity={} ack={} "
								"waiting_since={}",
								static_cast<const void *>(this),
								static_cast<const void *>(found),
								found->Generation,
								row.Entity,
								applied,
								row.Value.WaitingSince
							);
						return carried;
					});
				}
			}
			return finish(true);

		case MessageKind::Identify:
			return finish(!IdentityCheck || IdentityCheck(client, read.Identify));

		case MessageKind::Delta:
			return finish(Submit(*found, std::move(read.Delta)));

		case MessageKind::Disputed:
			return finish(Dispute(client, *found, read.Disputed));

		case MessageKind::GroupSignatures:
			// A client does not audit a server. The digests say what the
			// authority believes this client holds, and a client sending them
			// back up would be a client telling the authority what its own
			// world is - the same line a snapshot is refused on.
			Stats_.Refused++;
			return finish(false);

		case MessageKind::Schemas:
		case MessageKind::SnapshotChunk:
		case MessageKind::Structure:
			// **Still refused, and the asymmetry is the point.** A delta is a
			// client saying "this is where the thing I own is"; a snapshot or a
			// structure message is a client saying what exists, which is the
			// one thing an authority may never be told.
			Stats_.Refused++;
			return finish(false);

		case MessageKind::User:
			// Opaque to this module by design, so whoever owns the link peels
			// one off before here - `Replica::Receive` refuses it for the same
			// reason. Reaching this is a routing mistake, and counting it is how
			// it becomes visible.
			Stats_.Refused++;
			return finish(false);
		}

		Stats_.Refused++;
		return finish(false);
	}

	bool Authority::Submit(Client &into, Delta &&delta) {
		// **Nothing may be written until somebody has said who owns what.** The
		// alternative default - accept, and restrict later - makes the insecure
		// state the one a host gets by forgetting, which is the shape of most of
		// the bugs this module's `AGENTS.md` is about.
		//
		// The gate is here and the *filter* is in `ApplySubmitted`, which is not
		// an arrangement of convenience: a delta's values are one packed stream
		// in entity order, so dropping an entity means reading its value off the
		// stream and discarding it. Only the component's descriptor knows how
		// long that value is, and that is at the point of the write.
		if (!Ownership) {
			Stats_.Refused++;
			return false;
		}

		// Pose slots are the server's numbering for one client, so a client
		// has none to name.
		for (const ComponentDelta &component : delta.Components) {
			if (component.PoseCount != 0 || !component.Poses.empty()) {
				Stats_.Refused++;
				return false;
			}
		}

		// **Older than what this client has already said is refused.** A
		// submission is the client's whole answer for the entities it owns, so
		// an out-of-order one is not a partial update to merge - it is last
		// tick's position arriving after this tick's, and applying it drags the
		// entity backwards on every machine that is watching.
		//
		// Equal is refused too. Two deltas for one tick is either a duplicate,
		// which says nothing new, or a client contradicting itself.
		if (delta.Tick <= into.SubmittedTick) {
			Stats_.Refused++;
			return false;
		}

		// A delta with no components in it says nothing. Counted as refused
		// rather than accepted as a no-op, because a client sending them is a
		// client doing something worth seeing in the numbers.
		if (delta.Components.empty()) {
			Stats_.Refused++;
			return false;
		}

		into.SubmittedTick = delta.Tick;
		// A host whose world is stopped applies nothing, and a client may keep sending.
		if (into.Submitted.size() == MAXIMUM_SUBMISSIONS) into.Submitted.erase(into.Submitted.begin());
		into.Submitted.push_back(std::move(delta));
		return true;
	}

	ApplyStatus Authority::ApplySubmitted(ClientId client, ecs::Store &store) {
		Client *found = Reach(client);
		if (found == nullptr || found->Submitted.empty()) {
			return ApplyStatus::Ok;
		}

		// Refuses everything when nothing has been told who owns what. `Submit`
		// gates on this too; this is the half that holds if a host clears the
		// predicate between receiving and applying.
		const auto allow = [this, client, &store](core::Name, ecs::Entity entity) {
			return Ownership && Ownership(client, entity, store);
		};
		// **The component check is not the ownership check.** A client may only
		// write something the server was already sending it: a component this
		// authority does not replicate is one the client has no business knowing
		// about, let alone setting, and owning an entity does not grant a name.
		//
		// Refused before its reader runs, which is the client's choice of reader
		// over the client's bytes. Each component has a stream of its own, so
		// leaving one unread shifts no other.
		const auto refuseComponent = [this](const ComponentDelta &component) {
			// An attribute row is an authority's to send, whoever owns the instance.
			static const core::Name ATTRIBUTES("ecs.AttributeTable");
			const core::Name name = component.Component;
			const bool writable =
				name != ATTRIBUTES && Replicated(name) &&
				(!Submittable ||
				 std::find(Submittable->begin(), Submittable->end(), name) != Submittable->end());
			return !writable;
		};

		ApplyStatus worst = ApplyStatus::Ok;
		for (Delta &delta : found->Submitted) {
			uint32_t values = 0;
			size_t refused = 0;
			for (ComponentDelta &component : delta.Components) {
				values += static_cast<uint32_t>(component.Entities.size());
				if (refuseComponent(component)) refused += component.Entities.size();
				// An owner says how its body is and never that it has no place.
				// `BuildSubmission` names nothing here.
				refused += component.Removed.size();
				component.Removed.clear();
			}
			std::erase_if(delta.Components, refuseComponent);
			// A claim made before the client heard of a move is relative to
			// where the origin was.
			world::WorldOrigin claimed;
			claimed.Steps = delta.Origin.Steps;
			claimed.Step = delta.Origin.Step;
			const auto moved = world::MoveBetween(claimed, world::WorldOriginOf(store));
			if (!moved) {
				Stats_.Refused++;
				continue;
			}
			const WriteOutcome outcome = WriteComponents(store, delta, allow, {}, *moved);
			refused += outcome.Refused;
			Stats_.Unowned += refused;
			if (Observations != nullptr) {
				const ExchangeIdentity identity{
					.World = ObservationWorld,
					.Authority = ObservationAuthority,
					.Client = client,
					.Baseline = delta.Baseline,
					.Tick = delta.Tick,
					.Round = ObservationRound,
					.BaselineAvailable = true,
					.TickAvailable = true,
				};
				if (outcome.Status == ApplyStatus::Ok)
					Observations->Record({
						ReplicationHook::AuthorityApplied,
						AuthorityAppliedObservation{
							identity,
							MessageKind::Delta,
							outcome.Status,
							0,
							values,
							static_cast<uint32_t>(refused),
						},
					});
				else
					Observations->Record({
						ReplicationHook::AuthorityRejected,
						AuthorityRejectedObservation{identity, MessageKind::Delta, outcome.Status, 0, true},
					});
			}
			if (outcome.Status != ApplyStatus::Ok) {
				worst = outcome.Status;
			}
		}

		found->Submitted.clear();
		return worst;
	}

	std::span<const Input> Authority::Inputs(ClientId client) const {
		const Client *found = Reach(client);
		return found == nullptr ? std::span<const Input>{} : found->Pending;
	}

	void Authority::ClearInputs(ClientId client) {
		if (Client *found = Reach(client); found != nullptr) {
			for (const auto &input : found->Pending)
				found->ConsumedInput = std::max(
					found->ConsumedInput,
					found->ConsumedHold ? std::min(input.Tick, *found->ConsumedHold) : input.Tick
				);
			found->Pending.clear();
			found->ConsumedHold.reset();
		}
	}

	void Authority::HoldConsumedInput(ClientId client, uint64_t through) {
		if (Client *found = Reach(client); found != nullptr) found->ConsumedHold = through;
	}

	bool Authority::Delivered(
		ClientId client, std::span<const ecs::Entity> entities, std::span<const core::Name> components
	) const {
		const Client *found = Reach(client);
		if (found == nullptr || Owed(*found) != 0 || found->AwaitingSnapshotRevision > found->AppliedRevision)
			return false;
		for (const ecs::Entity entity : entities)
			if (!found->Known.contains(entity.Id)) return false;
		for (size_t slot = 0; slot < Components.size() && slot < found->Unconfirmed.size(); slot++) {
			if (std::find(components.begin(), components.end(), Components[slot]) == components.end())
				continue;
			const OutstandingSet &unconfirmed = found->Unconfirmed[slot];
			for (const ecs::Entity entity : entities)
				if (unconfirmed.AwaitsFirst(entity.Id)) return false;
		}
		return true;
	}

	Authority::ClientStatus Authority::StatusOf(ClientId client) const {
		const Client *found = Reach(client);
		if (found == nullptr) {
			return {};
		}

		ClientStatus status;
		status.SnapshotRemaining = Owed(*found);
		status.Streaming = status.SnapshotRemaining > 0;
		status.Applied = found->Applied;
		status.ConsumedInput = found->ConsumedInput;
		status.Known = found->Known.size();
		status.Behind = found->Behind;
		status.MessageRoom = std::min(found->MessageRoom, Settings_.MessagesPerTick);
		status.Settled = found->SettledHeld;
		status.HeldMessages = found->StampedMessages;
		status.InputsFilled = found->InputsFilled;
		return status;
	}
}

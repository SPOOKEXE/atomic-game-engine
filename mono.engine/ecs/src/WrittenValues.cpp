#include "StoreState.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/parallel/Jobs.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace engine::ecs {

	namespace {
		// The last value seen of each entity, by its hash.
		//
		// Every entity has one place, so a table that is full forgets and never searches. The
		// entity that comes back then counts as new, as one does that was never seen.
		class LastSeen {
		  public:
			// Makes room for this many entities more.
			void Reserve(size_t more) {
				if (Held + more <= Places.size() || Places.size() >= MOST) return;
				std::vector<Place> old(std::min(MOST, std::bit_ceil(std::max(LEAST, (Held + more) * 2))));
				old.swap(Places);
				Held = 0;
				for (const Place &place : old)
					if (place.Entity != 0) (void)Differs(Entity(place.Entity), place.Hash);
			}

			// Whether this is another value than the last one seen, and remembers it.
			bool Differs(Entity entity, uint64_t hash) {
				// Predicted entities start in the middle of the range. They are put in from the other
				// end, out of the way of the authority's.
				const uint32_t index = EntityId::Of(entity).Index;
				Place &place = Places[((index >> 31) != 0 ? ~index : index) & (Places.size() - 1)];
				Held += place.Entity == 0 ? 1 : 0;
				const bool differs = place.Entity != entity.Id || place.Hash != hash;
				place = {entity.Id, hash};
				return differs;
			}

		  private:
			static constexpr size_t LEAST = 256;
			static constexpr size_t MOST = 1u << 20;

			struct Place {
				uint64_t Entity = 0;
				uint64_t Hash = 0;
			};
			std::vector<Place> Places;
			size_t Held = 0;
		};
	}

	// A hash of each observed value as it was when the changes were cleared last.
	// It exists only while the delta profiler counts.
	struct WrittenValues {
		std::vector<LastSeen> ByComponent;
		uint64_t Layout = 0;
		std::vector<std::optional<uint64_t>> Hashes;
	};

	void WrittenValuesDeleter::operator()(WrittenValues *values) const {
		delete values;
	}

	namespace {
		uint64_t HashValue(const void *value, size_t size) {
			const auto *bytes = static_cast<const std::byte *>(value);
			uint64_t hash = 0x9E3779B97F4A7C15ull ^ size;
			for (size_t at = 0; at < size; at += sizeof(uint64_t)) {
				uint64_t word = 0;
				std::memcpy(&word, bytes + at, std::min(sizeof(word), size - at));
				hash = (hash ^ word) * 0xFF51AFD7ED558CCDull;
				hash ^= hash >> 32;
			}
			return hash;
		}

		// The hash of a value, or nothing for one that always counts as new: a row that is gone
		// since it was written, which is news as well, and a type whose value cannot be read as
		// bytes. Bytes between the members of a plain type may make an equal value look new, and
		// never the other way round.
		std::optional<uint64_t> HashOf(const TypeDescriptor &type, const void *value) {
			if (value == nullptr || type.Size == 0) return std::nullopt;
			if (type.Trivial) return HashValue(value, type.Size);
			if (!type.Serialisable || type.Write == nullptr) return std::nullopt;
			static thread_local core::ByteWriter scratch;
			scratch.Clear();
			type.Write(scratch, value, 1);
			return HashValue(scratch.Bytes().data(), scratch.Bytes().size());
		}
	}

	void ReportWritten(StoreState &state) {
		if (!core::DeltaProfile::IsEnabled()) {
			state.Written.reset();
			return;
		}
		// A scope of its own, so that nobody takes the profiler for the opening of a tick.
		ENGINE_PROFILE_CAT("compare written values", core::ProfileCategory::Engine);
		if (state.Written == nullptr) {
			state.Written.reset(new WrittenValues);
			state.Written->Layout = state.LayoutRevision;
		}
		WrittenValues &values = *state.Written;
		// Rows that were made, went or changed table. A cache that compares
		// `Store::LayoutRevision` starts over for any one of them.
		if (const uint64_t moved = state.LayoutRevision - std::exchange(values.Layout, state.LayoutRevision);
			moved != 0)
			core::DeltaProfile::Record("ecs", "rows.moved", moved, moved);
		values.ByComponent.resize(state.ChangedEntities.size());

		for (const ComponentId watched : state.Watched) {
			const uint64_t cleared = std::max<uint64_t>(state.ComponentClearedChanges[watched.Index], 1);
			const uint64_t writes = state.ComponentChanges[watched.Index] - cleared;
			if (writes == 0) continue;
			const TypeDescriptor &type = Components::Describe(watched);
			const std::vector<Entity> &entities = state.ChangedEntities[watched.Index];
			// A large value is worth a worker by itself, a mesh for one. Small ones go by the thousand.
			const size_t grain = type.Trivial ? 2048 : 4;
			values.Hashes.resize(entities.size());
			parallel::Jobs::For(
				entities.size(),
				grain,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++)
						values.Hashes[at] = HashOf(type, GetComponent(state, entities[at], watched));
				},
				grain * 2
			);
			LastSeen &seen = values.ByComponent[watched.Index];
			seen.Reserve(entities.size());
			uint64_t changed = 0;
			for (size_t at = 0; at < entities.size(); at++)
				if (!values.Hashes[at] || seen.Differs(entities[at], *values.Hashes[at])) changed++;
			core::DeltaProfile::Record("ecs.written", type.Name.Text(), writes, changed);
		}
	}
}

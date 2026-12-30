#include "StoreState.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/ecs/Components.hpp>

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace engine::ecs {

	// A hash of each observed value as it was when the changes were cleared last.
	// It exists only while the delta profiler counts.
	struct WrittenValues {
		std::vector<std::unordered_map<uint64_t, uint64_t>> ByComponent;
		uint64_t Layout = 0;
		core::ByteWriter Scratch;
	};

	void WrittenValuesDeleter::operator()(WrittenValues *values) const {
		delete values;
	}

	namespace {
		// Entities remembered for each component. Past it the memory starts over, and a
		// value seen for the first time counts as new.
		constexpr size_t REMEMBERED_VALUES = 1u << 20;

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

		// Whether the value differs from the last one seen. Bytes between the members of a
		// plain type may make an equal value look new, and never the other way round. A type
		// whose value cannot be read as bytes always counts as new.
		bool Differs(
			WrittenValues &values,
			ComponentId id,
			const TypeDescriptor &type,
			Entity entity,
			const void *value
		) {
			if (type.Size == 0) return true;
			uint64_t hash = 0;
			if (type.Trivial) {
				hash = HashValue(value, type.Size);
			} else if (type.Serialisable && type.Write != nullptr) {
				values.Scratch.Clear();
				type.Write(values.Scratch, value, 1);
				hash = HashValue(values.Scratch.Bytes().data(), values.Scratch.Bytes().size());
			} else {
				return true;
			}
			auto &seen = values.ByComponent[id.Index];
			if (seen.size() >= REMEMBERED_VALUES) seen.clear();
			const auto [at, first] = seen.try_emplace(entity.Id, hash);
			return first || std::exchange(at->second, hash) != hash;
		}
	}

	void ReportWritten(StoreState &state) {
		if (!core::DeltaProfile::IsEnabled()) {
			state.Written.reset();
			return;
		}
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
			uint64_t changed = 0;
			for (const Entity entity : state.ChangedEntities[watched.Index]) {
				const void *value = GetComponent(state, entity, watched);
				// Gone since it was written, which is news as well.
				if (value == nullptr || Differs(values, watched, type, entity, value)) changed++;
			}
			core::DeltaProfile::Record("ecs.written", type.Name.Text(), writes, changed);
		}
	}
}

#include <engine/ecs/ComponentSet.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <atomic>
#include <utility>

namespace engine::ecs {

	void MembershipJournal::Reader::Add(Entity entity) {
		if (Lost) return;
		if (Unread.size() >= CAPACITY) {
			Lost = true;
			Unread = {};
			return;
		}
		Unread.push_back(entity);
	}

	void MembershipJournal::Note(const ComponentSet &from, const ComponentSet &to, Entity entity) {
		for (Reader &reader : Readers) {
			const bool moved =
				!reader.Lost &&
				std::any_of(reader.Subjects.begin(), reader.Subjects.end(), [&](ComponentId id) {
					return from.Contains(id) != to.Contains(id);
				});
			if (moved) reader.Add(entity);
		}
	}

	void MembershipJournal::Note(Entity entity) {
		Renames++;
		for (Reader &reader : Readers)
			reader.Add(entity);
	}

	void MembershipJournal::Count(ComponentId id, uint64_t rows) {
		if (Serial == 0) return;
		if (Moves.size() <= id.Index) Moves.resize(static_cast<size_t>(id.Index) + 1);
		Moves[id.Index] += rows;
	}

	bool TakeMembership(
		Store &store,
		core::Name reader,
		std::span<const ComponentId> subjects,
		std::vector<Entity> &changed,
		std::span<const ComponentId> written,
		ComponentId without
	) {
		changed.clear();
		if (!store.HasResource<MembershipJournal>()) store.SetResource(MembershipJournal{});
		std::vector<MembershipJournal::Reader> &readers = store.ResourceMutable<MembershipJournal>()->Readers;
		auto found = std::find_if(readers.begin(), readers.end(), [&](const MembershipJournal::Reader &at) {
			return at.Name == reader;
		});
		if (found == readers.end()) {
			readers.push_back({.Name = reader});
			found = std::prev(readers.end());
		}
		if (!std::ranges::equal(found->Subjects, subjects) || !std::ranges::equal(found->Written, written) ||
			found->Without != without) {
			found->Subjects.assign(subjects.begin(), subjects.end());
			found->Written.assign(written.begin(), written.end());
			found->Without = without;
			found->Lost = true;
		}
		const bool complete = !found->Lost;
		if (complete) std::swap(changed, found->Unread);
		found->Unread.clear();
		found->Lost = false;
		return complete;
	}

	void DropMembership(Store &store, core::Name reader) {
		if (auto *journal = store.ResourceMutable<MembershipJournal>(); journal != nullptr)
			std::erase_if(journal->Readers, [&](const MembershipJournal::Reader &at) {
				return at.Name == reader;
			});
	}

	RowStamp MembershipStamp(Store &store, std::span<const ComponentId> subjects) {
		const auto *journal = store.Resource<MembershipJournal>();
		if (journal == nullptr || journal->Serial == 0) {
			static std::atomic<uint64_t> serials{0};
			if (journal == nullptr) store.SetResource(MembershipJournal{});
			store.ResourceMutable<MembershipJournal>()->Serial = ++serials;
			journal = store.Resource<MembershipJournal>();
		}
		// Every count only grows, so the sum repeats only while each one does.
		RowStamp stamp{journal->Serial, journal->Renames};
		for (const ComponentId id : subjects)
			if (id.IsValid() && id.Index < journal->Moves.size()) stamp.Moves += journal->Moves[id.Index];
		return stamp;
	}

	void RegisterMembershipJournal() {
		Components::Register<MembershipJournal>(
			"ecs.MembershipJournal",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *values, size_t count) {
				for (size_t at = 0; at < count; at++)
					static_cast<MembershipJournal *>(values)[at] = {};
			}
		);
	}
}

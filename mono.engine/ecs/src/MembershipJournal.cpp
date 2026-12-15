#include <engine/ecs/ComponentSet.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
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
		for (Reader &reader : Readers)
			reader.Add(entity);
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

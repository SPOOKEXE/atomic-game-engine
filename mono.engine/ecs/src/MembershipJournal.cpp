#include <engine/ecs/ComponentSet.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <utility>

namespace engine::ecs {

	namespace {
		void Append(MembershipJournal::Reader &reader, Entity entity) {
			if (reader.Lost) return;
			if (reader.Unread.size() >= MembershipJournal::CAPACITY) {
				reader.Lost = true;
				reader.Unread = {};
				return;
			}
			reader.Unread.push_back(entity);
		}
	}

	void MembershipJournal::Note(const ComponentSet &from, const ComponentSet &to, Entity entity) {
		for (Reader &reader : Readers) {
			const bool moved =
				!reader.Lost &&
				std::any_of(reader.Subjects.begin(), reader.Subjects.end(), [&](ComponentId id) {
					return from.Contains(id) != to.Contains(id);
				});
			if (moved) Append(reader, entity);
		}
	}

	void MembershipJournal::Note(Entity entity) {
		for (Reader &reader : Readers)
			Append(reader, entity);
	}

	bool TakeMembership(
		Store &store, core::Name reader, std::span<const ComponentId> subjects, std::vector<Entity> &changed
	) {
		changed.clear();
		if (!store.HasResource<MembershipJournal>()) store.SetResource(MembershipJournal{});
		std::vector<MembershipJournal::Reader> &readers = store.ResourceMutable<MembershipJournal>()->Readers;
		auto found = std::find_if(readers.begin(), readers.end(), [&](const MembershipJournal::Reader &at) {
			return at.Name == reader;
		});
		if (found == readers.end()) {
			readers.push_back({reader, {}, {}, true});
			found = std::prev(readers.end());
		}
		if (!std::equal(found->Subjects.begin(), found->Subjects.end(), subjects.begin(), subjects.end())) {
			found->Subjects.assign(subjects.begin(), subjects.end());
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

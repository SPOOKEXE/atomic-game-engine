#pragma once

// Which entities gained or lost a component, for a cache built from a set of
// rows.
//
// **It also keeps writes nobody came for.** A host clears the change marks
// between ticks, and a script or a listener that wrote after the cache last
// looked would have its write cleared unseen. A reader that names components
// under `written` is told of those rows too, as they are cleared.
//
// `Store::EachChanged` names the rows that were written and cannot name one
// that has gone: a destroyed entity, or one that dropped the component, is in no
// list. A cache over a million rows would have to look at all of them to learn
// that one left. A reader of this journal is told which entities to look at,
// and asks the store what each of them is now.
//
// **A resource, and nothing about it is saved.** A world that has no reader
// carries no journal and pays one lookup per moved row. A loaded world reads
// back a journal nobody has registered with, so a reader's next take says that
// it has to look at everything.
//
// @tier L3 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ComponentId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace engine::ecs {

	class ComponentSet;
	class Store;

	// Every reader's unread entities. The store writes it; `TakeMembership`
	// reads it.
	class MembershipJournal {
	  public:
		// How many entities one reader may fall behind by. Past it the list is
		// dropped and the reader is told to look at everything, which by then is
		// the cheaper of the two.
		static constexpr size_t CAPACITY = 1 << 18;

		// One cache and what it has not heard about yet.
		struct Reader {
			core::Name Name;
			std::vector<ComponentId> Subjects{};
			// Components whose cleared writes are kept, and the one whose rows are
			// left out of that, invalid for none.
			std::vector<ComponentId> Written{};
			ComponentId Without{};
			std::vector<Entity> Unread{};
			bool Lost = true;

			// Lists an entity, or gives the list up when it is full.
			void Add(Entity entity);
		};

		// Records a row that left `from` for `to`. An empty set is no row.
		void Note(const ComponentSet &from, const ComponentSet &to, Entity entity);

		// Records an entity for every reader, whatever its components are: a row
		// whose handle was changed under it.
		void Note(Entity entity);

		std::vector<Reader> Readers;
	};

	// Takes what one reader has not seen: every entity that gained or lost one of
	// `subjects` since its last call, in the order it happened. An entity may be
	// listed more than once, and may be dead or back where it was by now.
	//
	// The first call registers the reader.
	//
	// @param store    The world.
	// @param reader   The cache asking, a name no other cache uses.
	// @param subjects The components whose rows it is built from.
	// @param changed  Receives the entities, replacing what it held.
	// @param written  Observed components whose writes are listed as well, when
	//                 `Store::ClearChanges` clears them. Writes not cleared yet are
	//                 in `Store::EachChanged` and not here.
	// @param without  Leaves out the writes to rows with this component, for a
	//                 cache of the rows that lack it.
	// @return `false` when the list is not complete, on a first call, after a
	//         load, or past `CAPACITY`. `changed` is then empty and the reader has
	//         to look at every row.
	bool TakeMembership(
		Store &store,
		core::Name reader,
		std::span<const ComponentId> subjects,
		std::vector<Entity> &changed,
		std::span<const ComponentId> written = {},
		ComponentId without = {}
	);

	// Registers the journal under an explicit name. Idempotent.
	void RegisterMembershipJournal();
}

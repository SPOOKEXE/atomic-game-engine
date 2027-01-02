#include "Snapshot.hpp"

#include "Instances.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/Time.hpp>

#include <algorithm>
#include <limits>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::ecs {

	namespace {
		// Recognises a snapshot before anything else is read.
		//
		// Eight bytes rather than a version alone, so a reader handed a stream
		// that is not a snapshot at all fails on the first field instead of
		// interpreting arbitrary bytes as a table count.
		constexpr uint64_t SNAPSHOT_MAGIC = 0x504E'534F'4E4F'4D55ull;

		struct LocalBranch {
			Entity Root;
			Entity Parent;
		};

		const Hierarchy *HierarchyOf(const StoreState &state, Entity entity, ComponentId hierarchy) {
			return static_cast<const Hierarchy *>(GetComponent(state, entity, hierarchy));
		}

		Hierarchy *MutableHierarchy(StoreState &state, Entity entity, ComponentId hierarchy) {
			return static_cast<Hierarchy *>(GetComponentMutable(state, entity, hierarchy));
		}

		// Resolve desired ancestors and earlier siblings before moving a node.
		// Validate cycles before any live rows or local branches are touched.
		bool OverlayHierarchyOrder(
			const StoreState &receiving,
			const StoreState &incoming,
			std::span<const Entity> entities,
			ComponentId hierarchy,
			std::vector<Entity> &ordered
		) {
			if (!hierarchy.IsValid()) return true;
			enum class Visit : uint8_t { Visiting, Visited };
			struct Pending {
				Entity Instance;
				bool Expanded;
			};
			const auto mentioned = [&](Entity entity) {
				const EntityId key = EntityId::Of(entity);
				return incoming.Directory.Alive(key.Index, key.Generation);
			};
			const auto desiredHierarchy = [&](Entity entity) {
				return HierarchyOf(mentioned(entity) ? incoming : receiving, entity, hierarchy);
			};
			std::unordered_map<Entity, Visit> visits;
			std::vector<Pending> pending;
			for (const Entity root : entities) {
				pending.push_back({root, false});
				while (!pending.empty()) {
					const Pending step = pending.back();
					pending.pop_back();
					const Hierarchy *node = desiredHierarchy(step.Instance);
					if (node == nullptr) continue;
					if (step.Expanded) {
						visits.at(step.Instance) = Visit::Visited;
						if (mentioned(step.Instance)) ordered.push_back(step.Instance);
						continue;
					}
					if (const auto found = visits.find(step.Instance); found != visits.end()) {
						if (found->second == Visit::Visiting) return false;
						continue;
					}
					visits.emplace(step.Instance, Visit::Visiting);
					pending.push_back({step.Instance, true});
					if (mentioned(step.Instance)) {
						const Hierarchy *previous = HierarchyOf(incoming, node->PreviousSibling, hierarchy);
						if (previous != nullptr && previous->Parent == node->Parent)
							pending.push_back({node->PreviousSibling, false});
					}
					if (node->Parent == NULL_ENTITY) continue;
					if (desiredHierarchy(node->Parent) != nullptr) {
						pending.push_back({node->Parent, false});
						continue;
					}
					const EntityId parent = EntityId::Of(node->Parent);
					if (mentioned(node->Parent) || receiving.Directory.Alive(parent.Index, parent.Generation))
						return false;
				}
			}
			return true;
		}

		// Whether every walk of a restored tree ends.
		//
		// Parents and siblings are walked everywhere on the promise that this
		// process linked them. Links out of a stream made no such promise: a
		// parent that is its own ancestor, or a sibling list that rejoins itself,
		// hangs the first system that walks it.
		//
		// A link to something that is not here is allowed, because a slice of a
		// world and a world that destroyed a child both hold some, and every walk
		// stops at one.
		bool TreeIsSound(const StoreState &state) {
			const ComponentId hierarchy = Components::Assigned<Hierarchy>();
			if (!hierarchy.IsValid()) return true;

			// One flat index per row that has a node, by its table's first.
			std::vector<size_t> first(state.Tables.size(), 0);
			std::vector<const Column *> columns(state.Tables.size(), nullptr);
			size_t count = 0;
			for (size_t table = 0; table < state.Tables.size(); table++) {
				first[table] = count;
				columns[table] = state.Tables[table].Find(hierarchy);
				if (columns[table] != nullptr) count += state.Tables[table].Rows();
			}
			struct Place {
				// Not a named constant of this function: MSVC refuses `{}` in the
				// lambda below when a default names one.
				size_t Flat = std::numeric_limits<size_t>::max();
				const Hierarchy *Node = nullptr;
			};
			const auto find = [&](Entity entity) -> Place {
				const EntityId key = EntityId::Of(entity);
				const EntityLocation *at =
					entity == NULL_ENTITY ? nullptr : state.Directory.Locate(key.Index, key.Generation);
				if (at == nullptr || at->Archetype == EntityLocation::NO_ARCHETYPE ||
					columns[at->Archetype] == nullptr)
					return {};
				return {
					first[at->Archetype] + at->Row,
					static_cast<const Hierarchy *>(columns[at->Archetype]->At(at->Row))
				};
			};

			// 0 not seen, 1 on the walk being made, 2 known to reach a root.
			std::vector<uint8_t> climbed(count, 0);
			std::vector<bool> listed(count, false);
			std::vector<size_t> walk;
			for (size_t table = 0; table < state.Tables.size(); table++) {
				if (columns[table] == nullptr) continue;
				for (size_t row = 0; row < state.Tables[table].Rows(); row++) {
					const Entity self = state.Tables[table].EntityAt(row);
					const Place start = find(self);
					const Hierarchy &node = *start.Node;

					const Place next = find(node.NextSibling);
					if (next.Node != nullptr &&
						(next.Node->PreviousSibling != self || next.Node->Parent != node.Parent))
						return false;
					const Place head = find(node.FirstChild);
					if (head.Node != nullptr &&
						(head.Node->Parent != self || find(head.Node->PreviousSibling).Node != nullptr))
						return false;
					const Place tail = find(node.LastChild);
					if (tail.Node != nullptr &&
						(tail.Node->Parent != self || find(tail.Node->NextSibling).Node != nullptr))
						return false;

					walk.clear();
					Place at = start;
					while (at.Node != nullptr && climbed[at.Flat] == 0) {
						climbed[at.Flat] = 1;
						walk.push_back(at.Flat);
						at = find(at.Node->Parent);
					}
					if (at.Node != nullptr && climbed[at.Flat] == 1) return false;
					for (const size_t flat : walk)
						climbed[flat] = 2;
				}
			}

			// Each next names one previous, so a list can only fail to end by
			// closing on itself, and a ring is the one shape with no first row.
			for (size_t table = 0; table < state.Tables.size(); table++) {
				if (columns[table] == nullptr) continue;
				for (size_t row = 0; row < state.Tables[table].Rows(); row++) {
					Place at = find(state.Tables[table].EntityAt(row));
					if (find(at.Node->PreviousSibling).Node != nullptr) continue;
					while (at.Node != nullptr) {
						listed[at.Flat] = true;
						at = find(at.Node->NextSibling);
					}
				}
			}
			return std::find(listed.begin(), listed.end(), false) == listed.end();
		}

		// Keep the receiver's local branches separate from the incoming sibling
		// chains. Their rows and internal links remain in the receiving store.
		std::vector<LocalBranch>
		LocalBranches(const StoreState &state, const StoreState &incoming, ApplyMode mode) {
			const ComponentId hierarchy = Components::Assigned<Hierarchy>();
			if (!hierarchy.IsValid()) return {};
			const auto mentioned = [&](Entity entity) {
				const EntityId key = EntityId::Of(entity);
				return incoming.Directory.Alive(key.Index, key.Generation);
			};
			std::vector<LocalBranch> candidates;
			std::vector<Entity> parents;
			std::unordered_set<Entity> roots;
			std::unordered_set<Entity> seenParents;
			for (const Archetype &table : state.Tables) {
				for (const Entity entity : table.Entities()) {
					if (!SparseSet::IsPredicted(EntityId::Of(entity).Index) || mentioned(entity)) continue;
					const Hierarchy *node = HierarchyOf(state, entity, hierarchy);
					if (node == nullptr || node->Parent == NULL_ENTITY) continue;
					const Entity parent = node->Parent;
					const bool parentMentioned = mentioned(parent);
					if (!parentMentioned &&
						(mode == ApplyMode::Overlay || SparseSet::IsPredicted(EntityId::Of(parent).Index)))
						continue;
					candidates.push_back({entity, parent});
					roots.insert(entity);
					if (seenParents.insert(parent).second) parents.push_back(parent);
				}
			}
			std::vector<LocalBranch> branches;
			branches.reserve(candidates.size());
			for (const Entity parent : parents) {
				EachChild(state, parent, [&](Entity child) {
					if (roots.erase(child) != 0) branches.push_back({child, parent});
				});
			}
			// Also recover a live local branch whose parent already lost its link
			// in an earlier correction. Its retained parent still identifies it.
			for (const LocalBranch branch : candidates) {
				if (roots.erase(branch.Root) != 0) branches.push_back(branch);
			}
			return branches;
		}

		// This is a merge detail, not a reparent: removal callbacks must never
		// observe a temporary detach of an otherwise unchanged local instance.
		void IsolateLocalBranch(StoreState &state, LocalBranch branch, ComponentId hierarchy) {
			const Hierarchy links = *HierarchyOf(state, branch.Root, hierarchy);
			if (Hierarchy *previous = MutableHierarchy(state, links.PreviousSibling, hierarchy);
				previous != nullptr && previous->NextSibling == branch.Root)
				previous->NextSibling = links.NextSibling;
			if (Hierarchy *next = MutableHierarchy(state, links.NextSibling, hierarchy);
				next != nullptr && next->PreviousSibling == branch.Root)
				next->PreviousSibling = links.PreviousSibling;
			if (Hierarchy *parent = MutableHierarchy(state, branch.Parent, hierarchy); parent != nullptr) {
				if (parent->FirstChild == branch.Root) parent->FirstChild = links.NextSibling;
				if (parent->LastChild == branch.Root) parent->LastChild = links.PreviousSibling;
			}
			Hierarchy *root = MutableHierarchy(state, branch.Root, hierarchy);
			root->Parent = NULL_ENTITY;
			root->PreviousSibling = NULL_ENTITY;
			root->NextSibling = NULL_ENTITY;
		}

		void RestoreLocalBranch(StoreState &state, LocalBranch branch, ComponentId hierarchy) {
			if (HierarchyOf(state, branch.Root, hierarchy) == nullptr) return;
			const Hierarchy *parent = HierarchyOf(state, branch.Parent, hierarchy);
			if (parent == nullptr) {
				// A destroyed authority parent leaves the intact local subtree as
				// a root. A reused index at another generation is a different parent.
				state.EachTreeList([&](std::vector<TreeChange> &list) {
					list.push_back({branch.Root, branch.Parent, NULL_ENTITY});
				});
				return;
			}
			Entity last = parent->LastChild;
			if (last != NULL_ENTITY && HierarchyOf(state, last, hierarchy) == nullptr) {
				last = NULL_ENTITY;
				EachChild(state, branch.Parent, [&](Entity child) { last = child; });
			}
			if (last != NULL_ENTITY) MutableHierarchy(state, last, hierarchy)->NextSibling = branch.Root;
			Hierarchy *host = MutableHierarchy(state, branch.Parent, hierarchy);
			if (last == NULL_ENTITY) host->FirstChild = branch.Root;
			host->LastChild = branch.Root;
			Hierarchy *root = MutableHierarchy(state, branch.Root, hierarchy);
			root->Parent = branch.Parent;
			root->PreviousSibling = last;
		}

		// Attributes live in a shared resource, but receiver-created rows still
		// belong to their local instances when authority rows are replaced.
		void PreserveLocalAttributes(const StoreState &state, StoreState &incoming) {
			const ComponentId attributes = Components::Assigned<AttributeTable>();
			if (!attributes.IsValid()) return;
			const Column *held = state.Resources.Find(attributes.Index);
			Column *imported = incoming.Resources.Find(attributes.Index);
			if (held == nullptr || imported == nullptr) return;
			const auto &local = *static_cast<const AttributeTable *>(held->At(0));
			auto &merged = *static_cast<AttributeTable *>(imported->At(0));
			const auto receiverOwns = [&](uint32_t index) {
				return SparseSet::IsPredicted(index) && state.Directory.Live(index) &&
					   !incoming.Directory.Live(index);
			};
			for (const AttributeRow &row : local.Rows()) {
				if (receiverOwns(row.Entity)) merged.ReplaceRow(row);
			}
			merged.NextRevision = std::max(merged.NextRevision, local.NextRevision);
			// An import renumbers revisions from one, so a changed value could
			// repeat its old revision and a listener would never hear it.
			CarryAttributeRevisions(local, merged);
		}
	}

	namespace {
		// Set on a directory's slot count when runs of equal slots follow
		// instead of one entry a slot.
		constexpr uint64_t SLOT_RUNS = uint64_t{1} << 63;

		// The most slots runs may stand for. A run is nine bytes however long it
		// is, so without this a few bytes from a hostile sender could ask for a
		// directory of any size. A larger world writes every slot.
		constexpr uint64_t MAXIMUM_RUN_SLOTS = uint64_t{1} << 22;

		// What a store that is not split is written as.
		constexpr uint32_t UNSPLIT_VERSION = 11;

		constexpr uint64_t SLOT_BYTES = 5;
		constexpr uint64_t RUN_BYTES = 9;

		// Writes the generation and liveness of `count` slots from `base`.
		//
		// Whichever is smaller of one entry a slot and one entry a run. A world
		// sent to a client near one corner of it is mostly free slots, and
		// those are a few runs.
		//
		// @param runSlots What runs may still stand for. Several lists can share one
		//                 budget, and the reader has to be given the same.
		void WriteSlots(
			const SparseSet &directory,
			uint32_t base,
			size_t count,
			core::ByteWriter &writer,
			uint64_t &runSlots
		) {
			const auto eachRun = [&](const auto &visit) {
				for (size_t at = 0; at < count;) {
					const auto index = static_cast<uint32_t>(base + at);
					const uint32_t generation = directory.Generation(index);
					const bool live = directory.Live(index);
					size_t length = 1;
					while (at + length < count &&
						   directory.Live(static_cast<uint32_t>(index + length)) == live &&
						   directory.Generation(static_cast<uint32_t>(index + length)) == generation)
						length++;
					visit(static_cast<uint32_t>(length), generation, live);
					at += length;
				}
			};
			uint64_t runs = 0;
			if (count <= runSlots) eachRun([&](uint32_t, uint32_t, bool) { runs++; });
			if (runs != 0 && runs * RUN_BYTES < count * SLOT_BYTES) {
				runSlots -= count;
				writer.WriteUInt64(count | SLOT_RUNS);
				eachRun([&](uint32_t length, uint32_t generation, bool live) {
					writer.WriteUInt32(length);
					writer.WriteUInt32(generation);
					writer.WriteBool(live);
				});
				return;
			}
			writer.WriteUInt64(count);
			for (size_t at = 0; at < count; at++) {
				writer.WriteUInt32(directory.Generation(static_cast<uint32_t>(base + at)));
				writer.WriteBool(directory.Live(static_cast<uint32_t>(base + at)));
			}
		}

		// Restores what `WriteSlots` wrote.
		//
		// The count is checked against what the region can hold and what the
		// stream still has before a slot is made, so a hostile one cannot have
		// this walk to four billion one failed read at a time.
		//
		// @return How many slots there were, or nothing for a malformed list.
		std::optional<size_t> ReadSlots(
			SparseSet &directory,
			uint32_t base,
			uint64_t limit,
			uint32_t version,
			core::ByteReader &reader,
			uint64_t &runSlots
		) {
			const uint64_t header = reader.ReadUInt64();
			const bool runs = version >= 11 && (header & SLOT_RUNS) != 0;
			const uint64_t count = runs ? header & ~SLOT_RUNS : header;
			if (reader.Failed() || count > limit) return std::nullopt;
			if (runs ? count > runSlots : count > reader.Remaining() / SLOT_BYTES) return std::nullopt;
			if (runs) runSlots -= count;
			for (uint64_t at = 0; at < count;) {
				const uint64_t length = runs ? reader.ReadUInt32() : 1;
				const uint32_t generation = reader.ReadUInt32();
				const bool live = reader.ReadBool();
				if (reader.Failed() || length == 0 || length > count - at) return std::nullopt;
				for (const uint64_t end = at + length; at < end; at++)
					directory.Restore(static_cast<uint32_t>(base + at), generation, live);
			}
			return static_cast<size_t>(count);
		}
	}

	bool SaveSnapshot(
		const StoreState &state,
		std::string_view name,
		core::ByteWriter &writer,
		std::vector<core::Name> *leftOut
	) {
		// Whether a component can be written, or may be passed over by name.
		const auto accept = [&](const TypeDescriptor &descriptor, std::string_view kind) {
			if (descriptor.Size == 0 || descriptor.Serialisable) return true;
			if (leftOut == nullptr) {
				ENGINE_ERROR(
					"store '{}': cannot snapshot, {} '{}' has no serialisation.",
					name,
					kind,
					descriptor.Name.Text()
				);
				return false;
			}
			if (std::find(leftOut->begin(), leftOut->end(), descriptor.Name) == leftOut->end()) {
				leftOut->push_back(descriptor.Name);
			}
			return true;
		};

		// The component names this snapshot mentions, in the order it mentions
		// them. Tables refer to components by their ordinal here rather than by
		// name repeated per table, and the reader resolves ordinals once.
		std::vector<ComponentId> mentioned;
		const auto ordinalOf = [&mentioned](ComponentId id) {
			const auto at = std::find(mentioned.begin(), mentioned.end(), id);
			if (at != mentioned.end()) {
				return static_cast<uint32_t>(at - mentioned.begin());
			}
			mentioned.push_back(id);
			return static_cast<uint32_t>(mentioned.size() - 1);
		};

		// Built into a scratch buffer first, because the component table has to
		// be written before the things that refer to it and is only complete
		// once they have been walked.
		// The component table needs a second pass, but it must share the outer
		// checkpoint budget so a hostile world cannot allocate an unbounded body
		// before the outer writer gets a chance to refuse it.
		core::ByteWriter body(0, writer.Remaining());

		body.WriteUInt32(static_cast<uint32_t>(state.Tables.size()));
		for (const Archetype &table : state.Tables) {
			body.WriteUInt32(static_cast<uint32_t>(table.Set().Size()));
			for (const ComponentId id : table.Set().Ids()) {
				if (!accept(Components::Describe(id), "component")) return false;
				body.WriteUInt32(ordinalOf(id));
			}

			body.WriteUInt64(table.Rows());
			if (!table.Write(body, leftOut != nullptr)) {
				return false;
			}
		}

		// Sorted by the component's *name text* before writing.
		//
		// An unordered map iterates in whatever order its buckets happen to be
		// in, so two saves of the same world produced different bytes - and a
		// re-save after a load produced different bytes again, because the load
		// inserted in a different order. A snapshot that is not byte-stable
		// cannot be compared, which is what a recording and a CI determinism
		// job both do. Sorted by text rather than by id, because ids are
		// assigned in interning order and that differs after a restore.
		std::vector<uint32_t> resourceKeys;
		resourceKeys.reserve(state.Resources.Size());
		for (const auto &entry : state.Resources.Entries()) {
			// Who reads the journal is not part of the world. A world a client
			// watches saves the bytes of one that nobody does.
			if (entry.Index == Components::Assigned<MembershipJournal>().Index) continue;
			resourceKeys.push_back(entry.Index);
		}
		std::sort(resourceKeys.begin(), resourceKeys.end(), [](uint32_t left, uint32_t right) {
			return Components::Describe(ComponentId{left}).Name.Text() <
				   Components::Describe(ComponentId{right}).Name.Text();
		});

		body.WriteUInt32(static_cast<uint32_t>(resourceKeys.size()));
		for (const uint32_t index : resourceKeys) {
			const Column &column = *state.Resources.Find(index);
			const ComponentId id{index};
			const TypeDescriptor &descriptor = Components::Describe(id);
			if (!accept(descriptor, "resource")) return false;
			body.WriteUInt32(ordinalOf(id));
			if (descriptor.Size > 0 && !descriptor.Serialisable) continue;
			if (!column.Write(body)) {
				return false;
			}
		}

		// Sorted by entity index, which is stable across a restore because the
		// directory is reproduced exactly rather than re-allocated.
		std::vector<uint32_t> namedIndices;
		namedIndices.reserve(state.NamesByIndex.size());
		for (const auto &entry : state.NamesByIndex) {
			namedIndices.push_back(entry.first);
		}
		std::sort(namedIndices.begin(), namedIndices.end());

		body.WriteUInt32(static_cast<uint32_t>(namedIndices.size()));
		for (const uint32_t index : namedIndices) {
			body.WriteUInt32(index);
			body.WriteString(state.NamesByIndex.at(index));
		}

		body.WriteUInt32(static_cast<uint32_t>(state.Watched.size()));
		for (const ComponentId id : state.Watched) {
			body.WriteUInt32(ordinalOf(id));
		}

		// Row queues retain write order, including entries whose entities were
		// subsequently removed. Tree changes have their own drain boundary.
		body.WriteUInt64(state.Changes);
		for (const ComponentId id : state.Watched) {
			body.WriteUInt64(state.ComponentChanges[id.Index]);
			body.WriteUInt64(state.ComponentClearedChanges[id.Index]);
			body.WriteUInt64(state.ComponentMembershipChanges[id.Index]);
			const auto &entities = state.ChangedEntities[id.Index];
			body.WriteUInt64(entities.size());
			for (const Entity entity : entities)
				body.WriteUInt64(entity.Id);
		}
		body.WriteBool(state.WatchTree);
		// Every reader's list is a tail of one history, so the longest holds
		// what any of them has yet to hear.
		const std::vector<TreeChange> *unheard = &state.TreeChanges;
		for (const StoreState::TreeReader &reader : state.TreeReaders)
			if (reader.Pending.size() > unheard->size()) unheard = &reader.Pending;
		body.WriteUInt64(unheard->size());
		for (const TreeChange &change : *unheard) {
			body.WriteUInt64(change.Instance.Id);
			body.WriteUInt64(change.From.Id);
			body.WriteUInt64(change.To.Id);
		}

		// --- the header, now that the component table is complete ---

		writer.WriteUInt64(SNAPSHOT_MAGIC);
		const bool split = state.Directory.IsSplit();
		writer.WriteUInt32(split ? Store::SNAPSHOT_VERSION : UNSPLIT_VERSION);
		writer.WriteString(name);

		writer.WriteUInt32(static_cast<uint32_t>(mentioned.size()));
		for (const ComponentId id : mentioned) {
			writer.WriteName(Components::Describe(id).Name);
		}

		// Every described (script or plugin) component the world holds carries
		// its definition and tags, so a process that never declared it can load
		// the file or join snapshot, and one that declared it differently
		// refuses it rather than reading rows through the wrong layout.
		std::vector<uint32_t> definitions;
		for (uint32_t ordinal = 0; ordinal < mentioned.size(); ++ordinal) {
			if (Schemas::Of(mentioned[ordinal]) != nullptr) definitions.push_back(ordinal);
		}
		writer.WriteUInt32(static_cast<uint32_t>(definitions.size()));
		for (const uint32_t ordinal : definitions) {
			core::ByteWriter definition(0, Schemas::MAXIMUM_DEFINITION_BYTES);
			if (!Schemas::WriteDefinition(mentioned[ordinal], definition)) {
				ENGINE_ERROR(
					"store '{}': cannot snapshot, component '{}' has no writable definition.",
					name,
					Components::Describe(mentioned[ordinal]).Name.Text()
				);
				return false;
			}
			writer.WriteUInt32(ordinal);
			writer.WriteUInt32(static_cast<uint32_t>(definition.Size()));
			writer.WriteRaw(definition.Bytes().data(), definition.Size());
			const std::vector<std::string> tags = Schemas::Tags(mentioned[ordinal]);
			writer.WriteUInt32(static_cast<uint32_t>(tags.size()));
			for (const std::string &tag : tags)
				writer.WriteString(tag);
		}

		// The directory, exactly as it stands. Generations included, because a
		// handle stored inside a component is only valid if its generation
		// comes back too.
		//
		// **Two lists, one per index region.** The regions are 2³¹ indices apart
		// and each starts from its own base, so one list over the whole space
		// would be two billion entries of nothing. See `WriteSlots`.
		uint64_t sharedRuns = MAXIMUM_RUN_SLOTS;
		uint64_t predictedRuns = MAXIMUM_RUN_SLOTS;
		WriteSlots(state.Directory, 0, state.Directory.Capacity(), writer, sharedRuns);
		WriteSlots(
			state.Directory,
			SparseSet::PREDICTED_BASE,
			state.Directory.PredictedCapacity(),
			writer,
			predictedRuns
		);
		if (split) {
			const std::vector<SparseSet::BlockMark> marks = state.Directory.BlockMarks();
			uint64_t blockRuns = MAXIMUM_RUN_SLOTS;
			writer.WriteUInt32(state.Directory.MintBlock());
			writer.WriteUInt32(static_cast<uint32_t>(marks.size()));
			for (const SparseSet::BlockMark &mark : marks) {
				writer.WriteUInt32(mark.Block);
				WriteSlots(
					state.Directory, mark.Block * SparseSet::BLOCK_INDICES, mark.Issued, writer, blockRuns
				);
			}
		}

		state.Directory.WriteAllocationState(writer);
		writer.WriteRaw(body.Bytes().data(), body.Size());
		return true;
	}

	bool LoadSnapshot(StoreState &state, std::string &name, core::ByteReader &reader) {
		// Prepare the empty world's clock before touching the live store. If a
		// reader later runs out of memory, refusal must not allocate again.
		ResourceTable emptyResources;
		const WorldTime emptyClock{};
		emptyResources.Reach(Components::Of<WorldTime>()).PushCopy(&emptyClock);
		bool replacing = !state.Tables.empty() || !state.Watched.empty();
		state.EachTreeList([&](const std::vector<TreeChange> &list) { replacing |= !list.empty(); });
		std::vector<ComponentId> previousWatched = std::move(state.Watched);
		std::vector<uint64_t> previousChanges = std::move(state.ComponentChanges);
		std::vector<uint64_t> previousMembership = std::move(state.ComponentMembershipChanges);
		std::vector<uint64_t> previousCleared = std::move(state.ComponentClearedChanges);
		auto previousQueues = std::move(state.ChangedEntities);
		state.ListedWithoutBit.clear();
		ClearWorldWithoutClock(state);
		if (replacing && state.Changes != std::numeric_limits<uint64_t>::max()) state.Changes++;

		// A refused snapshot leaves an empty world, but its subscribers still belong to this store.
		const auto refuse = [&]() {
			ClearWorldWithoutClock(state);
			state.Resources = std::move(emptyResources);
			state.Watched = std::move(previousWatched);
			state.ComponentChanges = std::move(previousChanges);
			state.ComponentMembershipChanges = std::move(previousMembership);
			state.ComponentClearedChanges = std::move(previousCleared);
			state.ChangedEntities = std::move(previousQueues);
			for (auto &queue : state.ChangedEntities)
				queue.clear();
			for (const ComponentId id : state.Watched) {
				if (id.Index < state.ComponentChanges.size()) {
					uint64_t &version = state.ComponentChanges[id.Index];
					if (version != std::numeric_limits<uint64_t>::max()) version++;
					if (id.Index < state.ComponentClearedChanges.size())
						state.ComponentClearedChanges[id.Index] = version;
				}
				if (id.Index < state.ComponentMembershipChanges.size()) {
					uint64_t &version = state.ComponentMembershipChanges[id.Index];
					if (version != std::numeric_limits<uint64_t>::max()) version++;
				}
			}
			return false;
		};

		try {
			if (reader.ReadUInt64() != SNAPSHOT_MAGIC) {
				ENGINE_ERROR("store '{}': not a snapshot.", name);
				return refuse();
			}

			const uint32_t version = reader.ReadUInt32();
			if (version < 8 || version > Store::SNAPSHOT_VERSION) {
				ENGINE_ERROR(
					"store '{}': snapshot version {}, this build reads 8 to {}.",
					name,
					version,
					Store::SNAPSHOT_VERSION
				);
				return refuse();
			}

			name = std::string(reader.ReadString());

			// Names to this process's ids. A component the snapshot names and this
			// build does not have is a refusal rather than a gap: the rows carrying
			// it would be silently narrower than they were written.
			const uint32_t componentCount = reader.ReadUInt32();
			std::vector<core::Name> componentNames;
			for (uint32_t index = 0; index < componentCount && !reader.Failed(); index++)
				componentNames.push_back(reader.ReadName());

			// Saved definitions register before names resolve. One that disagrees
			// with a declaration this process already has refuses the load.
			const uint32_t definitionCount = version >= 10 ? reader.ReadUInt32() : 0;
			for (uint32_t index = 0; index < definitionCount && !reader.Failed(); index++) {
				const uint32_t ordinal = reader.ReadUInt32();
				const uint32_t bytes = reader.ReadUInt32();
				if (reader.Failed() || ordinal >= componentNames.size() ||
					bytes > Schemas::MAXIMUM_DEFINITION_BYTES) {
					ENGINE_ERROR("store '{}': malformed component definition.", name);
					return refuse();
				}
				core::ByteReader definition(reader.ReadRawView(bytes));
				const uint32_t tagCount = reader.ReadUInt32();
				std::vector<std::string> tags;
				for (uint32_t tag = 0;
					 tag < tagCount && tag <= Schemas::MAXIMUM_DEFINITION_FIELDS && !reader.Failed();
					 tag++)
					tags.emplace_back(reader.ReadString());
				if (reader.Failed() || tagCount > Schemas::MAXIMUM_DEFINITION_FIELDS ||
					!Schemas::ReadDefinition(componentNames[ordinal], definition)) {
					ENGINE_ERROR(
						"store '{}': component '{}' does not match this process's declaration.",
						name,
						componentNames[ordinal].Text()
					);
					return refuse();
				}
				const ComponentId id = Components::Find(componentNames[ordinal]);
				if (Schemas::Tags(id).empty()) {
					std::vector<std::string_view> views(tags.begin(), tags.end());
					Schemas::SetTags(id, views);
				}
			}

			std::vector<ComponentId> resolved;
			resolved.reserve(componentNames.size());
			for (const core::Name componentName : componentNames) {
				const ComponentId id = Components::Find(componentName);
				if (!id.IsValid()) {
					ENGINE_ERROR(
						"store '{}': snapshot names component '{}', which this build does not have.",
						name,
						componentName.Text()
					);
					return refuse();
				}
				resolved.push_back(id);
			}

			const auto lookup = [&resolved](uint32_t ordinal) {
				return ordinal < resolved.size() ? resolved[ordinal] : ComponentId{};
			};

			// A store stays split, so an ordinary snapshot loaded into a split one
			// has to fit in block zero.
			const bool split = version >= 12;
			if (split && !state.Directory.Split(0)) {
				ENGINE_ERROR("store '{}': too many handles were issued here to split it.", name);
				return refuse();
			}

			// Two lists, one per index region - see `SaveSnapshot`.
			uint64_t sharedRuns = MAXIMUM_RUN_SLOTS;
			uint64_t predictedRuns = MAXIMUM_RUN_SLOTS;
			const auto issued = ReadSlots(
				state.Directory,
				0,
				state.Directory.IsSplit() ? SparseSet::BLOCK_INDICES : SparseSet::AUTHORITATIVE_INDICES,
				version,
				reader,
				sharedRuns
			);
			const auto predicted = issued ? ReadSlots(
												state.Directory,
												SparseSet::PREDICTED_BASE,
												SparseSet::PREDICTED_INDICES,
												version,
												reader,
												predictedRuns
											)
										  : std::nullopt;
			std::vector<SparseSet::BlockMark> blocks;
			uint64_t runSlots = MAXIMUM_RUN_SLOTS;
			bool blocksRead = predicted.has_value();
			if (blocksRead && split) {
				blocksRead = state.Directory.Split(reader.ReadUInt32());
				const uint32_t count = reader.ReadUInt32();
				blocksRead = blocksRead && !reader.Failed() && count < SparseSet::BLOCKS;
				for (uint32_t at = 0; at < count && blocksRead; at++) {
					// Ascending, so none is given twice and block zero never is.
					const uint32_t block = reader.ReadUInt32();
					blocksRead = !reader.Failed() && block < SparseSet::BLOCKS &&
								 block > (blocks.empty() ? 0 : blocks.back().Block);
					if (!blocksRead) break;
					const auto marked = ReadSlots(
						state.Directory,
						block * SparseSet::BLOCK_INDICES,
						SparseSet::BLOCK_INDICES,
						version,
						reader,
						runSlots
					);
					blocksRead = marked.has_value();
					if (blocksRead) blocks.push_back({block, *marked});
				}
			}
			if (!blocksRead) {
				ENGINE_ERROR("store '{}': snapshot has an invalid entity directory.", name);
				return refuse();
			}

			if (reader.Failed()) {
				return refuse();
			}
			state.Directory.FinishRestore(*issued, *predicted, blocks);
			if (!state.Directory.ReadAllocationState(reader, version >= 11)) {
				ENGINE_ERROR("store '{}': snapshot has invalid allocation state.", name);
				return refuse();
			}

			const uint32_t tableCount = reader.ReadUInt32();
			for (uint32_t index = 0; index < tableCount && !reader.Failed(); index++) {
				const uint32_t members = reader.ReadUInt32();
				if (members > reader.Remaining() / sizeof(uint32_t)) return refuse();
				std::vector<ComponentId> ids;
				ids.reserve(members);
				for (uint32_t member = 0; member < members && !reader.Failed(); member++) {
					ids.push_back(lookup(reader.ReadUInt32()));
				}

				const uint64_t rows = reader.ReadUInt64();
				if (reader.Failed()) {
					break;
				}

				// Interned directly rather than through TableFor, which would add a
				// DirtyBits column the snapshot has already accounted for.
				const ComponentSet &set = ComponentSet::Intern(ids);
				const auto table = static_cast<uint32_t>(state.Tables.size());
				state.Tables.emplace_back(set);
				state.TableBySet.emplace(set.Id(), table);

				// **`ids` rather than nothing, and it is the whole cross-process
				// fix.** The columns were written in the *writer's* id order and
				// this table's are in this process's, which differ whenever the two
				// programs registered their components in a different sequence.
				if (!state.Tables.back().Read(reader, static_cast<size_t>(rows), ids)) {
					return refuse();
				}

				// Every row's entity now knows where it lives again.
				const Archetype &restored = state.Tables.back();
				for (size_t row = 0; row < restored.Rows(); row++) {
					const EntityId key = EntityId::Of(restored.EntityAt(row));
					// A row for a handle the directory does not hold, or a second
					// row for one it does, leaves a table and the directory
					// disagreeing about an entity, and every reader of one trusts
					// the other.
					const EntityLocation *held = state.Directory.Locate(key.Index, key.Generation);
					if (held == nullptr || held->Archetype != EntityLocation::NO_ARCHETYPE) {
						ENGINE_ERROR("store '{}': snapshot has a row its directory does not.", name);
						return refuse();
					}
					state.Directory.Relocate(key.Index, EntityLocation{table, static_cast<uint32_t>(row)});
				}
			}

			if (!TreeIsSound(state)) {
				ENGINE_ERROR("store '{}': snapshot has a tree that does not close.", name);
				return refuse();
			}

			const uint32_t resourceCount = reader.ReadUInt32();
			for (uint32_t index = 0; index < resourceCount && !reader.Failed(); index++) {
				const ComponentId id = lookup(reader.ReadUInt32());
				if (!id.IsValid()) {
					return refuse();
				}

				Column column(id);
				if (!column.Read(reader, 1)) {
					return refuse();
				}
				state.Resources.Assign(id, std::move(column));
			}

			const uint32_t nameCount = reader.ReadUInt32();
			for (uint32_t index = 0; index < nameCount && !reader.Failed(); index++) {
				const uint32_t owner = reader.ReadUInt32();
				const std::string owned(reader.ReadString());
				if (reader.Failed()) {
					break;
				}
				state.NamesByIndex.insert_or_assign(owner, owned);
				state.EntitiesByName.insert_or_assign(
					owned, EntityId::Pack(owner, state.Directory.Generation(owner))
				);
			}

			const uint32_t watchedCount = reader.ReadUInt32();
			for (uint32_t index = 0; index < watchedCount && !reader.Failed(); index++) {
				if (!WatchComponent(state, lookup(reader.ReadUInt32()))) {
					return refuse();
				}
			}

			if (version >= 9 && !reader.Failed()) {
				const uint64_t savedChanges = reader.ReadUInt64();
				if (reader.Failed()) {
					return refuse();
				}
				state.Changes = std::max(state.Changes, savedChanges);
				for (const ComponentId id : state.Watched) {
					state.ComponentChanges[id.Index] = reader.ReadUInt64();
					state.ComponentClearedChanges[id.Index] = reader.ReadUInt64();
					state.ComponentMembershipChanges[id.Index] = reader.ReadUInt64();
					const uint64_t count = reader.ReadUInt64();
					if (reader.Failed() || state.ComponentChanges[id.Index] == 0 ||
						state.ComponentMembershipChanges[id.Index] == 0 ||
						state.ComponentClearedChanges[id.Index] > state.ComponentChanges[id.Index] ||
						count > reader.Remaining() / sizeof(uint64_t)) {
						return refuse();
					}
					auto &entities = state.ChangedEntities[id.Index];
					entities.reserve(static_cast<size_t>(count));
					for (uint64_t index = 0; index < count; index++)
						entities.push_back(Entity{reader.ReadUInt64()});
				}
				const bool watchTree = reader.ReadBool();
				const uint64_t count = reader.ReadUInt64();
				if (reader.Failed() || count > reader.Remaining() / (3 * sizeof(uint64_t))) {
					return refuse();
				}
				state.WatchTree = state.WatchTree || watchTree;
				std::vector<TreeChange> unheard;
				unheard.reserve(static_cast<size_t>(count));
				for (uint64_t index = 0; index < count; index++) {
					const Entity instance{reader.ReadUInt64()};
					const Entity from{reader.ReadUInt64()};
					const Entity to{reader.ReadUInt64()};
					unheard.push_back({instance, from, to});
				}
				state.EachTreeList([&](std::vector<TreeChange> &list) { list = unheard; });
			} else if (version == 8 && !reader.Failed()) {
				// Version 8 recorded bits but not the row queue. Reconstruct the
				// pending rows in table order; the original write order is unavailable.
				const ComponentId dirty = Components::Assigned<DirtyBits>();
				for (const Archetype &table : state.Tables) {
					const Column *bits = dirty.IsValid() ? table.Find(dirty) : nullptr;
					if (bits == nullptr) continue;
					const auto ids = table.Set().Ids();
					for (const ComponentId id : state.Watched) {
						const auto position = std::lower_bound(ids.begin(), ids.end(), id);
						if (position == ids.end() || *position != id) continue;
						const size_t bit = static_cast<size_t>(position - ids.begin());
						for (size_t row = 0; row < table.Rows(); row++) {
							if (static_cast<const DirtyBits *>(bits->At(row))->Test(bit)) {
								state.ChangedEntities[id.Index].push_back(table.EntityAt(row));
								state.Changes = std::max(state.Changes, uint64_t{1});
							}
						}
					}
				}
			}

			if (reader.Failed()) {
				return refuse();
			}

			// Existing listeners and polling observers belong to this store, not to
			// the sender. Keep their subscriptions when replacing its contents.
			const ComponentId dirty = Components::Assigned<DirtyBits>();
			for (const ComponentId id : previousWatched) {
				if (!WatchComponent(state, id)) continue;
				std::vector<Entity> moving;
				for (Archetype &table : state.Tables) {
					const auto ids = table.Set().Ids();
					const auto at = std::lower_bound(ids.begin(), ids.end(), id);
					if (at == ids.end() || *at != id) continue;
					Column *bits = dirty.IsValid() ? table.Find(dirty) : nullptr;
					if (bits == nullptr) {
						moving.insert(moving.end(), table.Entities().begin(), table.Entities().end());
						continue;
					}
					const size_t bit = static_cast<size_t>(at - ids.begin());
					if (bit >= DirtyBits::CAPACITY) continue;
					for (size_t row = 0; row < table.Rows(); row++) {
						static_cast<DirtyBits *>(bits->At(row))->Mask &= ~(uint64_t{1} << bit);
					}
				}
				for (const Entity entity : moving) {
					const EntityId key = EntityId::Of(entity);
					const EntityLocation location = *state.Directory.Locate(key.Index);
					const ComponentSet &set = state.Tables[location.Archetype].Set();
					Relocate(state, key.Index, location, TableFor(state, set));
				}
			}
			const auto nextVersion = [](uint64_t value) {
				return value == std::numeric_limits<uint64_t>::max() ? value : value + 1;
			};
			for (const ComponentId id : previousWatched) {
				if (id.Index >= previousChanges.size() || previousChanges[id.Index] == 0) continue;
				const uint64_t next = nextVersion(previousChanges[id.Index]);
				state.ComponentChanges[id.Index] = std::max(state.ComponentChanges[id.Index], next);
				state.ComponentClearedChanges[id.Index] =
					std::max(state.ComponentClearedChanges[id.Index], next);
				if (id.Index < previousMembership.size()) {
					state.ComponentMembershipChanges[id.Index] = std::max(
						state.ComponentMembershipChanges[id.Index], nextVersion(previousMembership[id.Index])
					);
				}
			}

			// The clock is a resource and came back with the rest, but a snapshot
			// written before one existed would leave the world without one.
			if (GetResourceValue(state, Components::Of<WorldTime>()) == nullptr) {
				const WorldTime clock{};
				SetResourceValue(state, Components::Of<WorldTime>(), &clock);
			}

			return true;
		} catch (...) {
			refuse();
			throw;
		}
	}

	bool ApplySnapshot(
		StoreState &state,
		core::ByteReader &reader,
		ApplyMode mode,
		ApplyClock clock,
		const std::function<bool(ComponentId)> &resourceAllow
	) {
		// Read into a scratch world first, so a corrupt snapshot cannot leave
		// the live one half-merged. The live world is only touched once the
		// whole thing has parsed.
		//
		// A second world rather than an in-place parse: correctness first, and
		// the in-place version is an optimisation with a measurement attached
		// rather than a starting point. `ecs/docs/TODO.md` carries it.
		StoreState scratch;
		std::string scratchName = "apply.scratch";
		if (!LoadSnapshot(scratch, scratchName, reader)) {
			return false;
		}

		if (scratch.Directory.IsSplit() && !state.Directory.IsSplit() && !state.Directory.Split(0)) {
			return false;
		}

		const ComponentId hierarchy = Components::Assigned<Hierarchy>();

		// --- what the snapshot knows about ---
		std::vector<Entity> incoming;
		for (const Archetype &table : scratch.Tables) {
			for (const Entity entity : table.Entities()) {
				incoming.push_back(entity);
			}
		}
		std::vector<Entity> hierarchyOrder;
		if (mode == ApplyMode::Overlay &&
			!OverlayHierarchyOrder(state, scratch, incoming, hierarchy, hierarchyOrder))
			return false;
		const auto localBranches = LocalBranches(state, scratch, mode);
		for (const LocalBranch branch : localBranches)
			IsolateLocalBranch(state, branch, hierarchy);

		// Whole rows are written below, links and all, so who watches the tree is told
		// afterwards what has another parent than it had.
		std::vector<std::pair<Entity, Entity>> parents;
		if (mode == ApplyMode::Authoritative && state.WatchTree && hierarchy.IsValid()) {
			parents.reserve(incoming.size());
			for (const Entity entity : incoming) {
				const EntityId key = EntityId::Of(entity);
				const Hierarchy *node = state.Directory.Alive(key.Index, key.Generation)
											? HierarchyOf(state, entity, hierarchy)
											: nullptr;
				parents.emplace_back(entity, node == nullptr ? NULL_ENTITY : node->Parent);
			}
			std::sort(parents.begin(), parents.end(), [](const auto &left, const auto &right) {
				return left.first.Id < right.first.Id;
			});
		}

		// --- entities here that the snapshot does not mention ---
		if (mode == ApplyMode::Authoritative) {
			std::vector<Entity> stale;
			for (const Archetype &table : state.Tables) {
				for (const Entity entity : table.Entities()) {
					const EntityId key = EntityId::Of(entity);
					if (SparseSet::IsPredicted(key.Index)) {
						// **A predicted entity is never stale.** "The sender did
						// not mention it" is the whole definition of a
						// prediction - the authority allocates nothing from this
						// range, so its snapshot cannot mention one, and
						// destroying it here would delete every prediction on
						// the first correction. Whether a prediction has outlived
						// its usefulness is the predicting layer's call, made
						// through `Promote` or a destroy; it is not something a
						// snapshot's silence decides.
						continue;
					}
					if (!scratch.Directory.Alive(key.Index, key.Generation)) {
						stale.push_back(entity);
					}
				}
			}
			// An entity without a component is in no table. A replica has one when
			// its creation arrived and none of its rows did.
			EachLive(state.Directory, [&](Entity entity) {
				const EntityId key = EntityId::Of(entity);
				if (state.Directory.Locate(key.Index)->Archetype == EntityLocation::NO_ARCHETYPE &&
					!SparseSet::IsPredicted(key.Index) && !scratch.Directory.Alive(key.Index, key.Generation))
					stale.push_back(entity);
			});
			for (const Entity entity : stale) {
				// Out of the tree before out of the directory, exactly as
				// `Store::Destroy` does it. See `DetachFromTree`: freeing a row
				// leaves every link that points at it naming something gone,
				// and the sibling walk stops at the first of those rather than
				// stepping over it.
				//
				// Masked here rather than harmless - the sweep takes every
				// unmentioned entity and the pass below rewrites `Hierarchy` on
				// the ones that survive - but a second reader should not have
				// to reconstruct that argument to know this line is safe, and
				// it stops being true the moment the sweep narrows.
				DetachFromTree(state, entity);
				DestroyEntity(state, entity);
			}
		}

		// --- bring every incoming entity into line ---
		// Indices nothing here holds are adopted first and together: the
		// directory then rebuilds its free lists once, where one adoption per
		// gap in the indices made a join quadratic in its entity count. Only
		// adoption order changes; every entity's component writes below keep
		// their order.
		if (mode == ApplyMode::Authoritative) {
			std::vector<SparseSet::Adoption> fresh;
			for (const Entity entity : incoming) {
				const EntityId key = EntityId::Of(entity);
				if (!state.Directory.Live(key.Index)) fresh.push_back({key.Index, key.Generation});
			}
			std::sort(fresh.begin(), fresh.end(), [](const auto &left, const auto &right) {
				return left.Index < right.Index;
			});
			state.Directory.AdoptAll(fresh);
		}
		const ComponentId dirtyBits = Components::Of<DirtyBits>();
		for (const Entity entity : incoming) {
			const EntityId key = EntityId::Of(entity);

			if (!state.Directory.Alive(key.Index, key.Generation)) {
				// Not here, or here at a different generation - which means the
				// sender destroyed and recreated it, so this is a different
				// entity and the old one goes.
				if (state.Directory.Live(key.Index)) {
					const Entity replaced = EntityId::Pack(key.Index, state.Directory.Generation(key.Index));

					// **This is the one that was reachable.** It sits outside
					// the authoritative-only sweep above, so it runs in Overlay
					// mode - where nothing rewrites the `Hierarchy` of entities
					// the snapshot does not mention. A surviving parent kept
					// naming the freed row, `EachChild` ended its walk there,
					// and every sibling behind it was alive, in the save file,
					// and reachable from nothing.
					DetachFromTree(state, replaced);
					DestroyEntity(state, replaced);
				}

				// Restored at the sender's index *and* generation, so a handle
				// held anywhere - including inside another component - still
				// names the same entity on both sides.
				state.Directory.Adopt(key.Index, key.Generation);
			}

			// The components the sender says it has, and only those: a component
			// the sender dropped has to be dropped here too, or a replica
			// accumulates state the authority no longer believes in.
			const EntityLocation from = *scratch.Directory.Locate(key.Index);
			const ComponentSet &wanted = from.Archetype == EntityLocation::NO_ARCHETYPE
											 ? ComponentSet::Empty()
											 : scratch.Tables[from.Archetype].Set();

			const EntityLocation here = *state.Directory.Locate(key.Index);
			// A fresh entity in an authoritative apply takes its whole table at
			// once. The writes below then overwrite in place: the same values,
			// written marks and membership changes as adding one component at a
			// time, without moving the row through every intermediate table.
			if (mode == ApplyMode::Authoritative && here.Archetype == EntityLocation::NO_ARCHETYPE &&
				!wanted.IsEmpty() && state.DeferDepth == 0) {
				const ComponentSet &complete =
					wanted.Contains(dirtyBits) ? wanted.Without(dirtyBits) : wanted;
				if (!complete.IsEmpty()) Relocate(state, key.Index, here, TableFor(state, complete));
			}
			if (here.Archetype != EntityLocation::NO_ARCHETYPE) {
				const ComponentSet &held = state.Tables[here.Archetype].Set();
				for (const ComponentId id : held.Ids()) {
					// DirtyBits belongs to the receiving store's observation policy.
					// A sender that does not observe this entity's components omits it,
					// but removing it here would immediately be undone by Tracked().
					if (id != dirtyBits && !wanted.Contains(id)) {
						if (id == hierarchy) DetachFromTree(state, entity);
						RemoveComponent(state, entity, id);
					}
				}
			}

			for (const ComponentId id : wanted.Ids()) {
				if (id == dirtyBits) continue;
				if (mode == ApplyMode::Overlay && id == hierarchy) {
					// A partial tree must not replace indexes of unmentioned children.
					if (HierarchyOf(state, entity, hierarchy) == nullptr) {
						const Hierarchy blank{};
						SetComponent(state, entity, id, &blank);
					}
					continue;
				}
				const Column *column = scratch.Tables[from.Archetype].Find(id);
				if (id == hierarchy) {
					// Only links the snapshot was checked with. One that names
					// nothing there could name an instance of the receiver's own.
					Hierarchy links = *static_cast<const Hierarchy *>(column->At(from.Row));
					for (Entity *link :
						 {&links.Parent,
						  &links.FirstChild,
						  &links.LastChild,
						  &links.NextSibling,
						  &links.PreviousSibling}) {
						if (HierarchyOf(scratch, *link, hierarchy) == nullptr) *link = NULL_ENTITY;
					}
					SetComponent(state, entity, id, &links);
					continue;
				}
				SetComponent(state, entity, id, column->At(from.Row));
			}
		}
		// Desired parents move before their children, and earlier incoming
		// siblings move first. Unchanged parents retain their live order.
		for (const Entity entity : hierarchyOrder) {
			const Entity parent = HierarchyOf(scratch, entity, hierarchy)->Parent;
			if (parent != NULL_ENTITY && HierarchyOf(state, parent, hierarchy) == nullptr) {
				// A join preface may arrive before its external parent. The full
				// world snapshot will install that relationship when it arrives.
				const EntityId key = EntityId::Of(parent);
				if (!scratch.Directory.Alive(key.Index, key.Generation)) continue;
			}
			if (!SetParent(state, entity, parent)) {
				for (const LocalBranch branch : localBranches)
					RestoreLocalBranch(state, branch, hierarchy);
				return false;
			}
		}

		for (const LocalBranch branch : localBranches)
			RestoreLocalBranch(state, branch, hierarchy);

		for (const auto &[entity, was] : parents) {
			const Hierarchy *node = HierarchyOf(state, entity, hierarchy);
			const Entity now = node == nullptr ? NULL_ENTITY : node->Parent;
			if (now == was) continue;
			state.EachTreeList([&](std::vector<TreeChange> &list) { list.push_back({entity, was, now}); });
		}

		// --- resources and the clock ---
		PreserveLocalAttributes(state, scratch);
		const ComponentId time = Components::Of<WorldTime>();
		for (const auto &entry : scratch.Resources.Entries()) {
			if (clock == ApplyClock::PreserveLocal && entry.Index == time.Index) continue;
			const ComponentId id{entry.Index};
			if (resourceAllow && !resourceAllow(id)) continue;
			SetResourceValue(state, id, entry.Storage.At(0));
		}

		return true;
	}
}

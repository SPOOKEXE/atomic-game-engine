#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Document.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/ProceduralJobs.hpp>

#include <algorithm>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <studio/Commands.hpp>
#include <studio/InstancePath.hpp>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace studio {

	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::game::PropertyValue;
	using engine::world::WorldId;

	namespace {
		template <typename T> void ReserveAdditional(std::vector<T> &entries, size_t count) {
			if (count <= entries.capacity() - entries.size()) return;
			if (count > entries.max_size() - entries.size()) throw std::length_error("history is full");
			const size_t growth =
				entries.capacity() > entries.max_size() / 2 ? entries.max_size() : entries.capacity() * 2;
			entries.reserve(std::max(entries.size() + count, growth));
		}
		template <typename T> void ReserveOne(std::vector<T> &entries) {
			ReserveAdditional(entries, 1);
		}
		// Finds the descriptor for a property on whatever class an instance is.
		//
		// **Looked up at apply time rather than stored in the command**, because
		// a `PropertyDescriptor` is a reference into a class table and a command
		// outlives the frame it was recorded in. The name is the stable thing;
		// everything else is derived from it.
		//
		// @param store    The world's store.
		// @param instance The instance.
		// @param property Which property.
		// @return The descriptor, or null when this class has no such property.
		const engine::ecs::PropertyDescriptor *
		DescriptorOf(Store &store, Entity instance, engine::core::Name property) {
			const engine::ecs::ClassId klass = store.ClassOf(instance);
			if (!klass.IsValid()) {
				return nullptr;
			}

			for (const engine::ecs::PropertyDescriptor &descriptor :
				 engine::ecs::Classes::Describe(klass).Properties) {
				if (descriptor.Name == property) {
					return &descriptor;
				}
			}

			return nullptr;
		}

		// Writes recorded component bytes back. Empty bytes mean the instance did not
		// hold the component, so applying them removes it; bytes for an absent
		// component attach it, which is how an added component is redone.
		bool ApplyComponent(
			Store &store, Entity instance, engine::core::Name name, std::span<const std::byte> bytes
		) {
			const engine::ecs::ComponentId id = engine::ecs::Components::Find(name);
			if (!id.IsValid()) return false;
			if (bytes.empty()) {
				if (!store.HasComponent(instance, id)) return false;
				store.RemoveComponent(instance, id);
				return true;
			}
			const engine::ecs::TypeDescriptor &type = engine::ecs::Components::Describe(id);
			if (!type.Serialisable || type.Size == 0 || type.DefaultConstruct == nullptr ||
				type.Destruct == nullptr || type.Read == nullptr)
				return false;
			void *value = ::operator new(type.Size, std::align_val_t(type.Alignment));
			type.DefaultConstruct(value, 1);
			engine::core::ByteReader reader(bytes);
			type.Read(reader, value, 1);
			const bool valid = !reader.Failed() && reader.AtEnd();
			// The bytes name the attachments by raw handle, and an undone delete
			// or a redone create gives an instance a new one. What a joint joins
			// is changed through its reference properties, which follow that, so
			// the live ends stay.
			if (valid && id == engine::ecs::Components::Of<engine::scene::Constraint>())
				if (const auto *live = store.Get<engine::scene::Constraint>(instance)) {
					auto &row = *static_cast<engine::scene::Constraint *>(value);
					row.Attachment0 = live->Attachment0;
					row.Attachment1 = live->Attachment1;
				}
			if (valid) store.SetComponent(instance, id, value);
			type.Destruct(value, 1);
			::operator delete(value, std::align_val_t(type.Alignment));
			return valid;
		}
	}

	void CommandLog::EnsureReverseIds() {
		if (!ReverseIdsComplete) {
			std::unordered_map<Bound, uint64_t, BoundHash> rebuilt;
			rebuilt.reserve(Entities.size());
			for (const auto &[id, bound] : Entities)
				if (bound.UnavailableWorld == 0) rebuilt.emplace(bound, id);
			Ids.swap(rebuilt);
			ReverseIdsComplete = true;
		}
	}

	EditId CommandLog::Track(WorldId world, Entity instance) {
		if (instance == NULL_ENTITY || !world.IsValid()) {
			return EditId{};
		}
		EnsureReverseIds();

		// Keyed on the pair. See `Bound`: the same handle exists in every world
		// at once, so keying on the handle alone hands one id to two instances.
		const Bound bound{world, instance};

		if (const auto found = Ids.find(bound); found != Ids.end()) {
			return EditId{found->second};
		}

		const uint64_t minted = NextId++;
		Ids.emplace(bound, minted);
		try {
			Entities.emplace(minted, bound);
		} catch (...) {
			Ids.erase(bound);
			throw;
		}
		return EditId{minted};
	}

	Entity CommandLog::Resolve(EditId id) const {
		if (!id) {
			return NULL_ENTITY;
		}

		const auto found = Entities.find(id.Value);
		return found == Entities.end() || found->second.UnavailableWorld != 0 ? NULL_ENTITY
																			  : found->second.Instance;
	}

	std::pair<WorldId, Entity> CommandLog::ResolveBinding(EditId id) const {
		if (!id) return {};
		const auto found = Entities.find(id.Value);
		if (found == Entities.end() || found->second.UnavailableWorld != 0) return {};
		return {found->second.World, found->second.Instance};
	}

	Entity CommandLog::ResolveInWorld(EditId id, WorldId world) const {
		if (!id || !world.IsValid()) return NULL_ENTITY;
		const auto found = Entities.find(id.Value);
		if (found == Entities.end() || found->second.World != world) return NULL_ENTITY;
		return found->second.Instance;
	}

	void CommandLog::Rebind(EditId id, WorldId world, Entity entity) {
		if (!id) {
			return;
		}
		if (!ReverseIdsComplete) {
			if (entity == NULL_ENTITY)
				Entities.erase(id.Value);
			else
				Entities[id.Value] = Bound{world, entity};
			return;
		}

		// The old entity's reverse row goes first. Leaving it would let `Track`
		// hand out this id for a handle that has been recycled into something
		// else entirely - the store reuses indices, so a stale reverse row is
		// not merely useless but actively wrong.
		if (const auto previous = Entities.find(id.Value); previous != Entities.end()) {
			Ids.erase(previous->second);
		}

		if (entity == NULL_ENTITY) {
			Entities.erase(id.Value);
			return;
		}

		const Bound bound{world, entity};
		Entities[id.Value] = bound;
		Ids[bound] = id.Value;
	}

	std::optional<CommandLog::PreparedWorldRemap> CommandLog::PrepareWorldRemap(
		engine::world::Universe &candidate, engine::core::Name affected, bool reset
	) const {
		return PrepareWorldRemapInternal(&candidate, {}, affected, reset);
	}

	std::optional<CommandLog::PreparedWorldRemap> CommandLog::PrepareRetiredWorldRemap(WorldId world) const {
		if (!world.IsValid()) return std::nullopt;
		return PrepareWorldRemapInternal(nullptr, world, {}, false);
	}

	std::optional<CommandLog::PreparedWorldRemap> CommandLog::PrepareWorldRemapInternal(
		engine::world::Universe *candidate, WorldId retired, engine::core::Name affected, bool reset
	) const {
		if (Universe == nullptr || BatchDepth != 0 || Replaying || BatchDraining) return std::nullopt;
		PreparedWorldRemap prepared;
		const auto worlds = Universe->Worlds();
		prepared.Worlds.reserve(worlds.size());
		prepared.WasAlive.reserve(Entities.size());
		prepared.Checking = std::make_unique<PreparedWorldRemap::Validation>();
		auto *checking = prepared.Checking.get();
		prepared.CheckAlive = [checking](Store &store, engine::ecs::Scheduler &) {
			checking->Alive = store.Alive(checking->Instance);
		};
		for (const WorldId world : worlds) {
			const auto name = Universe->NameOf(world);
			uint64_t identity = 0;
			(void)Universe->Enter(world, [&](Store &store) { identity = store.Identity(); });
			if (identity == 0) identity = std::numeric_limits<uint64_t>::max();
			const WorldId replacement = candidate == nullptr ? world : candidate->Find(name);
			const bool unavailable =
				world == retired || (reset && name == affected) || !replacement.IsValid();
			prepared.Worlds.emplace(
				world.Index, PreparedWorldRemap::World{replacement, identity, unavailable}
			);
		}
		for (const auto &[id, bound] : Entities) {
			if (bound.UnavailableWorld != 0 || !bound.World.IsValid()) continue;
			checking->Instance = bound.Instance;
			checking->Alive = false;
			(void)Universe->Enter(bound.World, prepared.CheckAlive);
			prepared.WasAlive.emplace(id, checking->Alive);
		}
		return prepared;
	}

	void CommandLog::CommitWorldRemap(PreparedWorldRemap &&prepared) noexcept {
		const auto remap = [&](WorldId &world, uint64_t &unavailable) {
			if (!world.IsValid() || unavailable != 0) return;
			const auto found = prepared.Worlds.find(world.Index);
			if (found == prepared.Worlds.end() || found->second.Unavailable) {
				unavailable = found == prepared.Worlds.end() ? std::numeric_limits<uint64_t>::max()
															 : found->second.OriginalIdentity;
				world = {};
				return;
			}
			world = found->second.Replacement;
		};
		const auto remapCommand = [&](Command &command) {
			remap(command.World, command.UnavailableWorld);
			for (auto &mouth : command.WorldRenameMouths)
				remap(mouth.World, mouth.UnavailableWorld);
		};
		for (Command &command : Done)
			remapCommand(command);
		for (Command &command : Undone)
			remapCommand(command);
		for (Command &command : BatchSnapshot)
			remapCommand(command);
		for (auto &publication : BatchPublications)
			for (Command &command : publication.Commands)
				remapCommand(command);
		for (auto &[id, bound] : Entities) {
			if (!bound.World.IsValid() || bound.UnavailableWorld != 0) continue;
			const auto found = prepared.Worlds.find(bound.World.Index);
			const uint64_t original = found == prepared.Worlds.end() ? std::numeric_limits<uint64_t>::max()
																	 : found->second.OriginalIdentity;
			remap(bound.World, bound.UnavailableWorld);
			if (bound.UnavailableWorld != 0) continue;
			prepared.Checking->Instance = bound.Instance;
			prepared.Checking->Alive = false;
			bool entered = false;
			try {
				entered = Universe != nullptr &&
						  Universe->Enter(bound.World, prepared.CheckAlive) == engine::world::WorldStatus::Ok;
			} catch (...) {}
			const auto was = prepared.WasAlive.find(id);
			const bool expectedAlive = was == prepared.WasAlive.end() ? true : was->second;
			if (!entered || expectedAlive != prepared.Checking->Alive) {
				bound.World = {};
				bound.UnavailableWorld = original;
			}
		}
		Ids.clear();
		ReverseIdsComplete = false;
	}

	bool CommandLog::HasUnavailableWorld(const Command &command) const {
		if (command.UnavailableWorld != 0) return true;
		const auto unavailable = [&](EditId id) {
			if (!id) return false;
			const auto found = Entities.find(id.Value);
			return found != Entities.end() && found->second.UnavailableWorld != 0;
		};
		if (unavailable(command.Subject) || unavailable(command.OldParent) || unavailable(command.NewParent))
			return true;
		if (unavailable(command.BeforeReference) || unavailable(command.AfterReference)) return true;
		for (const auto &reference : command.DocumentReferences)
			if (unavailable(reference.Target)) return true;
		for (const auto &reference : command.IncomingReferences)
			if (unavailable(reference.Owner)) return true;
		for (const auto child : command.AdditionalChildren)
			if (unavailable(child)) return true;
		for (const auto &binding : command.DocumentBindings)
			if (unavailable(binding.Instance)) return true;
		for (const auto &mouth : command.WorldRenameMouths)
			if (mouth.UnavailableWorld != 0 || unavailable(mouth.Instance)) return true;
		for (const auto id : command.Import.Roots)
			if (unavailable(id)) return true;
		for (const auto id : command.Import.Themes)
			if (unavailable(id)) return true;
		for (const auto id : command.Import.Parents)
			if (unavailable(id)) return true;
		return false;
	}

	const char *Describe(FinishOperation operation) {
		switch (operation) {
		case FinishOperation::Commit:
			return "commit";
		case FinishOperation::Cancel:
			return "cancel";
		case FinishOperation::Append:
			return "append";
		}
		// No default label, so adding an operation is a warning here.
		return "?";
	}

	uint64_t CommandLog::NextWaypoint() {
		return ++Waypoints;
	}

	CommandLog::Batch::Batch(
		CommandLog &log, bool group, uint64_t continueWaypoint, uint64_t continueRevision
	)
		: Owner(&log) {
		if (group && log.Recording_ && !log.Replaying && !log.Open.InProgress() && log.BatchWaypoint == 0) {
			if (log.BatchDepth != 0) {
				ReserveAdditional(log.BatchPublications, log.PreparedHistoryCount + 1);
				ReserveAdditional(log.SpareBatchSnapshot, log.PreparedHistoryCount);
			}
			log.BatchSnapshot.clear();
			log.BatchWaypoint = continueWaypoint != 0 && log.Revision == continueRevision &&
										!log.Done.empty() && log.Done.back().Waypoint == continueWaypoint &&
										log.Undone.empty()
									? continueWaypoint
									: log.NextWaypoint();
			AssignedWaypoint = log.BatchWaypoint;
			OwnsWaypoint = true;
		}
		++log.BatchDepth;
	}

	CommandLog::Batch::~Batch() {
		try {
			Finish();
		} catch (const std::exception &error) {
			ENGINE_ERROR("could not publish editor action: {}", error.what());
		} catch (...) {
			ENGINE_ERROR("could not publish editor action: unknown exception");
		}
	}

	void CommandLog::Batch::Finish() {
		if (Owner == nullptr) return;
		CommandLog *log = Owner;
		Owner = nullptr;
		struct ReleaseDepth {
			CommandLog &Log;
			~ReleaseDepth() {
				--Log.BatchDepth;
			}
		} release{*log};
		std::exception_ptr firstFailure;
		try {
			if (OwnsWaypoint) log->FinishBatch(log->BatchDepth > 1);
		} catch (...) {
			firstFailure = std::current_exception();
		}
		if (log->BatchDepth == 1) {
			try {
				log->FlushBatchPublications();
			} catch (...) {
				if (!firstFailure) firstFailure = std::current_exception();
			}
		}
		if (firstFailure) std::rethrow_exception(firstFailure);
	}

	void CommandLog::FinishBatch(bool defer) {
		// A nested batch can finish while an outer prepared edit still owns
		// slots. Moving its snapshot must not take those slots away from the
		// pending commit, and queuing this publication must leave them intact.
		const uint64_t waypoint = std::exchange(BatchWaypoint, 0);
		std::vector<Command> snapshot = std::move(BatchSnapshot);
		BatchSnapshot = std::move(SpareBatchSnapshot);
		if (waypoint == 0 || snapshot.empty() || Done.empty() || Done.back().Waypoint != waypoint) return;
		Cut = Done.size();
		if (defer) {
			BatchPublications.push_back(BatchPublication{waypoint, std::move(snapshot)});
		} else if (Listener.Committed) {
			struct PublicationScope {
				size_t &Depth;
				explicit PublicationScope(size_t &depth) : Depth(depth) {
					++Depth;
				}
				~PublicationScope() {
					--Depth;
				}
			} publishing{BatchPublishing};
			Listener.Committed(waypoint, snapshot);
		}
	}

	void CommandLog::FlushBatchPublications() {
		struct DrainScope {
			bool &Flag;
			bool Previous;
			explicit DrainScope(bool &flag) : Flag(flag), Previous(flag) {
				Flag = true;
			}
			~DrainScope() {
				Flag = Previous;
			}
		} draining{BatchDraining};
		std::exception_ptr firstFailure;
		while (!BatchPublications.empty()) {
			BatchPublication item = std::move(BatchPublications.front());
			BatchPublications.erase(BatchPublications.begin());
			if (Listener.Committed) {
				struct PublicationScope {
					size_t &Depth;
					explicit PublicationScope(size_t &depth) : Depth(depth) {
						++Depth;
					}
					~PublicationScope() {
						--Depth;
					}
				} publishing{BatchPublishing};
				try {
					Listener.Committed(item.Waypoint, item.Commands);
				} catch (...) {
					if (!firstFailure) firstFailure = std::current_exception();
				}
			}
		}
		if (firstFailure) std::rethrow_exception(firstFailure);
	}

	void CommandLog::Push(Command &&command, std::vector<Command> *preparedSnapshot) {
		// **Disabled and replaying are two different silences and both are
		// silences.** A log told to stop recording records nothing; a log
		// applying an undo must not record the opposite edit it is performing,
		// or Ctrl+Z toggles one instance in and out of existence for ever.
		if (!Recording_ || Replaying) {
			return;
		}
		++Revision;
		if (PreparedHistoryCount != 0) {
			// Nested hooks may record edits while other operations own reserved slots.
			// Preserve those slots before accepting another command.
			ReserveAdditional(Done, PreparedHistoryCount + 1);
			ReserveAdditional(BatchSnapshot, PreparedHistoryCount + 1);
			ReserveAdditional(BatchPublications, PreparedHistoryCount + 1);
		}

		// **One command is one waypoint unless a recording says otherwise**,
		// which is what this editor has always done and what every existing
		// suite asserts. Grouping is something a caller asks for; a default
		// that grouped would make one Ctrl+Z reverse an unbounded run of edits
		// nobody bracketed.
		command.Waypoint =
			Open.InProgress() ? Open.Waypoint : (BatchWaypoint != 0 ? BatchWaypoint : NextWaypoint());

		// The batch snapshot is prepared before the caller mutates the world, so
		// publication cannot fail to allocate after an edit has already landed.
		const bool batching = command.Waypoint == BatchWaypoint && BatchWaypoint != 0;
		const bool defer = !Open.InProgress() && !batching && BatchDepth != 0 &&
						   (BatchPublishing == 0 || BatchDraining || preparedSnapshot != nullptr);
		std::vector<Command> localSnapshot;
		if (defer) {
			if (preparedSnapshot == nullptr) {
				ReserveOne(BatchPublications);
				localSnapshot.push_back(command);
				preparedSnapshot = &localSnapshot;
			}
			preparedSnapshot->front().Waypoint = command.Waypoint;
		}
		if (batching) {
			if (preparedSnapshot != nullptr) {
				preparedSnapshot->front().Waypoint = command.Waypoint;
				BatchSnapshot.push_back(std::move(preparedSnapshot->front()));
			} else {
				BatchSnapshot.push_back(command);
			}
		}
		try {
			Done.push_back(std::move(command));
		} catch (...) {
			if (batching) BatchSnapshot.pop_back();
			throw;
		}
		Undone.clear();
		if (defer)
			BatchPublications.push_back(BatchPublication{Done.back().Waypoint, std::move(*preparedSnapshot)});

		while (Done.size() > DEPTH) {
			// **Dropped a whole waypoint at a time**, so the oldest step in the
			// history is never half of one. Erasing one command out of a group
			// would leave an undo that reverses part of an action, which is a
			// worse state than not being able to reach it at all.
			const uint64_t oldest = Done.front().Waypoint;
			// An open recording must remain reversible even when it alone is larger
			// than the normal limit. A later edit can evict the completed waypoint.
			if ((Open.InProgress() && oldest == Open.Waypoint) || oldest == BatchWaypoint) break;
			size_t drop = 0;
			while (drop < Done.size() && Done[drop].Waypoint == oldest) {
				drop++;
			}
			Done.erase(Done.begin(), Done.begin() + static_cast<ptrdiff_t>(drop));
			Cut = Cut > drop ? Cut - drop : 0;
			if (Open.InProgress()) {
				Open.DepthAtStart = Open.DepthAtStart > drop ? Open.DepthAtStart - drop : 0;
			}
		}

		if (Done.back().Kind == CommandKind::RenameWorld) Cut = Done.size();

		// A command outside a recording is its own waypoint and is complete the
		// moment it is pushed. Inside one, the commit is what publishes.
		if (!Open.InProgress() && BatchWaypoint == 0 && !defer && (BatchDepth == 0 || BatchPublishing != 0) &&
			Listener.Committed) {
			const uint64_t waypoint = Done.back().Waypoint;
			size_t first = Done.size();
			while (first > 0 && Done[first - 1].Waypoint == waypoint) {
				first--;
			}
			Listener.Committed(waypoint, std::span<const Command>(Done).subspan(first));
		}
	}

	std::optional<std::string> CommandLog::TryBeginRecording(std::string name, std::string displayName) {
		if (!Recording_ || Open.InProgress() || BatchDepth != 0) {
			// Refused rather than nested. A cancel of an outer recording that
			// contained a committed inner one has no answer that is not
			// surprising, so there is no way to ask the question.
			return std::nullopt;
		}

		++Revision;
		Open.Waypoint = NextWaypoint();
		// Derived from the waypoint rather than drawn, because it only has to
		// be unique within this log and a caller that forges one is a caller
		// that could have kept the real one.
		Open.Identifier = "rec-" + std::to_string(Open.Waypoint);
		Open.Name = std::move(name);
		Open.DisplayName = displayName.empty() ? Open.Name : std::move(displayName);
		Open.DepthAtStart = Done.size();

		// Opening a recording is not an edit. `Push` clears redo when a change
		// actually lands, so an empty or read-only recording preserves it.
		Cut = Done.size();

		if (Listener.RecordingStarted) {
			const Recording started = Open;
			Listener.RecordingStarted(started);
			// A listener may finish this recording and start another one.
			if (!Open.InProgress() || Open.Identifier != started.Identifier) return std::nullopt;
		}
		return Open.Identifier;
	}

	bool CommandLog::IsRecordingInProgress(std::string_view identifier) const {
		if (!Open.InProgress()) {
			return false;
		}
		return identifier.empty() || identifier == Open.Identifier;
	}

	bool CommandLog::FinishRecording(
		std::string_view identifier, FinishOperation operation, const std::function<void()> &afterRollback
	) {
		if (BatchDepth != 0 || !Open.InProgress()) {
			return false;
		}
		// The identifier is ignored for a cancel, which is Roblox's rule and is
		// the one case where not having kept it is the normal situation: a
		// plugin abandoning its own edit knows it has one open and may not know
		// what it was called.
		if (operation != FinishOperation::Cancel && identifier != Open.Identifier) {
			return false;
		}
		// A recording may span a factory replacement. Do not close or partly
		// roll it back while a world from that recording is unavailable.
		for (size_t index = Open.DepthAtStart; index < Done.size(); ++index)
			if (HasUnavailableWorld(Done[index])) return false;
		for (const Command &command : Undone)
			if (command.Waypoint == Open.Waypoint && HasUnavailableWorld(command)) return false;
		if (operation == FinishOperation::Append && Open.DepthAtStart > 0) {
			const uint64_t previous = Done[Open.DepthAtStart - 1].Waypoint;
			for (size_t index = Open.DepthAtStart; index > 0 && Done[index - 1].Waypoint == previous; --index)
				if (HasUnavailableWorld(Done[index - 1])) return false;
		}

		const Recording finished = Open;
		Open = {};

		switch (operation) {
		case FinishOperation::Cancel:
			RollBackTo(finished.DepthAtStart);
			// An edit already undone during this recording belongs to the cancelled
			// recording too. Keep unrelated redo entries in their original order.
			std::erase_if(Undone, [&](const Command &command) {
				return command.Waypoint == finished.Waypoint;
			});
			if (afterRollback) afterRollback();
			break;

		case FinishOperation::Append: {
			// Folded into the waypoint before it. Nothing moves and nothing is
			// re-applied - the commands are already in order and already
			// applied, so all that changes is which step one undo reverses.
			if (finished.DepthAtStart > 0) {
				const uint64_t into = Done[finished.DepthAtStart - 1].Waypoint;
				for (size_t index = finished.DepthAtStart; index < Done.size(); ++index) {
					Done[index].Waypoint = into;
				}
			}
			break;
		}

		case FinishOperation::Commit:
			break;
		}

		// **Published on commit and on append, and not on cancel.** A peer has
		// to be told about an appended recording - the changes happened - and
		// must not be told about a cancelled one, because the rollback above
		// already put everything back and there is nothing for them to apply.
		// Publish before plugin callbacks can change the history being published.
		if (operation != FinishOperation::Cancel && Listener.Committed &&
			finished.DepthAtStart < Done.size()) {
			Listener.Committed(
				Done[finished.DepthAtStart].Waypoint,
				std::span<const Command>(Done).subspan(finished.DepthAtStart)
			);
		}
		if (Listener.RecordingFinished) {
			Listener.RecordingFinished(finished, operation);
		}
		return true;
	}

	void CommandLog::RollBackTo(size_t depth) {
		// Reversed newest first, because the commands in a group are ordered and
		// reversing them forwards would re-create a parent after restoring the
		// child that hangs from it.
		const bool wasReplaying = Replaying;
		Replaying = true;
		while (Done.size() > depth) {
			Command command = std::move(Done.back());
			Done.pop_back();
			if (!Apply(command, false)) {
				ENGINE_WARN("could not roll back '{}' - its subject is gone", command.Description);
			}
		}
		Replaying = wasReplaying;
		Cut = Done.size();

		// **Nothing goes on the redo stack.** A cancel is "this never
		// happened", not "step back", and offering to redo a recording the
		// plugin decided to abandon would be offering a state nobody asked for.
	}

	void CommandLog::SetWaypoint(std::string name) {
		++Revision;
		if (!Recording_ || Open.InProgress() || BatchDepth != 0) {
			// A recording owns its own grouping. A cut inside one would split
			// an action the caller has already said is one.
			return;
		}

		// **Merges everything since the previous cut into one step and names
		// it.** That is Roblox's semantics - changes between two waypoints are
		// one undo - expressed over a log whose default is one command per
		// step. A plugin that writes forty properties and then calls this gets
		// one Ctrl+Z; the editor, which never calls it, is unaffected, and that
		// asymmetry is the point rather than an oversight.
		if (Cut < Done.size()) {
			const uint64_t into = Done[Cut].Waypoint;
			for (size_t index = Cut; index < Done.size(); ++index) {
				Done[index].Waypoint = into;
				if (!name.empty()) {
					Done[index].Description = name;
				}
			}

			// Published as one, for the same reason a commit is: a peer that
			// applied a merged group in pieces would show a state the author
			// never saw.
			if (Listener.Committed) {
				Listener.Committed(into, std::span<const Command>(Done).subspan(Cut));
			}
		}
		Cut = Done.size();
	}

	void CommandLog::ResetWaypoints() {
		++Revision;
		if (BatchDepth != 0) return;
		// Nothing is reverted. This establishes a floor rather than restoring
		// one - what it is for is the moment after a load or a save, where
		// reaching back past the current state means reaching into a document
		// that is no longer open.
		Done.clear();
		Undone.clear();
		Cut = 0;
		if (Open.InProgress()) Open.DepthAtStart = 0;
	}

	void CommandLog::SetEnabled(bool enabled) {
		++Revision;
		if (BatchDepth != 0) return;
		if (Recording_ == enabled) {
			return;
		}
		Recording_ = enabled;
		if (!enabled) {
			// Cleared and not repopulated when it comes back, which is Roblox's
			// behaviour and is the safe one: a log that kept its stacks across a
			// period it had been told not to watch would offer to undo across
			// edits it never saw.
			Open = {};
			Done.clear();
			Undone.clear();
			Cut = 0;
		}
	}

	EditId CommandLog::Mint() {
		return EditId{NextId++};
	}

	bool CommandLog::ApplyForeignCommand(Command &command) {
		++Revision;
		const bool wasReplaying = Replaying;
		Replaying = true;
		struct Restore {
			bool &Flag;
			bool Previous;
			~Restore() {
				Flag = Previous;
			}
		} restore{Replaying, wasReplaying};
		return Apply(command, true);
	}

	void CommandLog::RevertForeign(std::span<Command> applied) {
		if (applied.empty()) return;
		++Revision;
		const bool wasReplaying = Replaying;
		Replaying = true;
		struct Restore {
			bool &Flag;
			bool Previous;
			~Restore() {
				Flag = Previous;
			}
		} restore{Replaying, wasReplaying};
		for (auto command = applied.rbegin(); command != applied.rend(); ++command)
			if (!Apply(*command, false))
				ENGINE_WARN(
					"team create: could not reverse '{}' after a rejected waypoint", command->Description
				);
	}

	void CommandLog::CaptureInstanceDocument(Command &command, Store &store, Entity root) {
		EnsureReverseIds();
		command.PublicationSubject = PathOf(store, root);
		command.PublicationSubjectUnique = ResolveUniquePath(store, command.PublicationSubject) == root;
		std::vector<engine::game::InstanceDocumentIdentity> identities;
		if (command.SingleNodeDocument) {
			std::vector<engine::game::InstanceDocumentExternalReference> external;
			command.Document = engine::game::WriteInstanceNodeDocument(store, root, external, &identities);
			command.DocumentReferences.clear();
			for (const auto &reference : external) {
				const auto path = PathOf(store, reference.Target);
				command.DocumentReferences.push_back(
					{reference.Property,
					 Track(command.World, reference.Target),
					 path,
					 ResolveUniquePath(store, path) == reference.Target}
				);
			}
		} else {
			std::vector<engine::game::InstanceDocumentExternalReference> external;
			command.Document =
				engine::game::WriteInstanceForestDocument(store, {&root, 1}, &identities, &external);
			// A forest refuses a transient root, which this still has to rebuild.
			if (command.Document.empty())
				command.Document = engine::game::WriteInstanceDocument(store, root, &identities);
			command.DocumentReferences.clear();
			// Many parts share one Material, so each target is looked up once.
			std::unordered_map<Entity, std::pair<InstancePath, bool>> targets;
			for (const auto &reference : external) {
				const auto [target, added] = targets.try_emplace(reference.Target);
				if (added) {
					target->second.first = PathOf(store, reference.Target);
					target->second.second =
						ResolveUniquePath(store, target->second.first) == reference.Target;
				}
				command.DocumentReferences.push_back(
					{reference.Property,
					 Track(command.World, reference.Target),
					 target->second.first,
					 target->second.second,
					 reference.Item,
					 reference.Component}
				);
			}
			CaptureMaterialUsers(command, store, identities);
		}
		command.DocumentBindings.clear();
		for (const auto &identity : identities) {
			const auto found = Ids.find(Bound{command.World, identity.Instance});
			if (found != Ids.end())
				command.DocumentBindings.push_back({identity.LocalId, EditId{found->second}});
		}
	}

	void CommandLog::CaptureMaterialUsers(
		Command &command, Store &store, std::span<const engine::game::InstanceDocumentIdentity> identities
	) {
		command.IncomingReferences.clear();
		std::unordered_map<Entity, uint32_t> materials;
		for (const auto &identity : identities)
			if (store.Has<engine::scene::MaterialRef>(identity.Instance))
				materials.emplace(identity.Instance, identity.LocalId);
		if (materials.empty()) return;
		std::unordered_set<Entity> inside;
		for (const auto &identity : identities)
			inside.insert(identity.Instance);
		store.Each<const engine::scene::MaterialBinding>([&](Entity owner,
															 const engine::scene::MaterialBinding &binding) {
			const auto found = materials.find(binding.Material);
			if (found == materials.end() || inside.contains(owner)) return;
			command.IncomingReferences.push_back(
				{Track(command.World, owner), engine::core::Name("MaterialInstance"), {}, found->second}
			);
		});
	}

	void CommandLog::RecordCreate(Store &store, WorldId world, Entity created, std::string description) {
		if (created == NULL_ENTITY || !store.Alive(created)) {
			return;
		}

		Command command;
		command.Kind = CommandKind::Create;
		command.World = world;
		command.Subject = Track(world, created);
		command.OldParent = Track(world, store.ParentOf(created));
		CaptureInstanceDocument(command, store, created);
		command.Description = std::move(description);

		Push(std::move(command));
	}

	void CommandLog::RecordDestroy(Store &store, WorldId world, Entity doomed, std::string description) {
		if (doomed == NULL_ENTITY || !store.Alive(doomed)) {
			return;
		}

		Command command;
		command.Kind = CommandKind::Destroy;
		command.World = world;
		command.Subject = Track(world, doomed);
		command.OldParent = Track(world, store.ParentOf(doomed));
		CaptureInstanceDocument(command, store, doomed);
		command.Description = std::move(description);

		Push(std::move(command));
	}

	CommandLog::PreparedDestroy::~PreparedDestroy() {
		if (Owner != nullptr) --Owner->PreparedHistoryCount;
	}

	CommandLog::PreparedDestroy::PreparedDestroy(PreparedDestroy &&other) noexcept
		: Entry(std::move(other.Entry)), Publication(std::move(other.Publication)),
		  Owner(std::exchange(other.Owner, nullptr)) {}

	CommandLog::PreparedDestroy &CommandLog::PreparedDestroy::operator=(PreparedDestroy &&other) noexcept {
		if (this == &other) return *this;
		if (Owner != nullptr) --Owner->PreparedHistoryCount;
		Entry = std::move(other.Entry);
		Publication = std::move(other.Publication);
		Owner = std::exchange(other.Owner, nullptr);
		return *this;
	}

	CommandLog::PreparedDestroy
	CommandLog::PrepareDestroy(Store &store, WorldId world, Entity instance, std::string description) {
		if (!Recording_ || Replaying || instance == NULL_ENTITY || !store.Alive(instance)) return {};

		Command command;
		command.Kind = CommandKind::Destroy;
		command.World = world;
		command.Subject = Track(world, instance);
		command.OldParent = Track(world, store.ParentOf(instance));
		CaptureInstanceDocument(command, store, instance);
		command.Description = std::move(description);
		return PrepareHistoryCommand(std::move(command));
	}

	CommandLog::PreparedDestroy CommandLog::PrepareHistoryCommand(Command command) {
		PreparedDestroy prepared;
		if (!Recording_ || Replaying) return prepared;
		if (BatchDepth == 0) throw std::logic_error("prepared history requires an active batch");

		const size_t slots = PreparedHistoryCount + 1;
		ReserveAdditional(Done, slots);
		ReserveAdditional(BatchSnapshot, slots);
		ReserveAdditional(SpareBatchSnapshot, slots);
		ReserveAdditional(BatchPublications, slots + 1);
		// The recording can be finished by a nested teardown hook. Keep a ready
		// publication even when the recording is currently open.
		prepared.Publication.push_back(command);
		prepared.Entry.emplace(std::move(command));
		++PreparedHistoryCount;
		prepared.Owner = this;
		return prepared;
	}

	std::vector<CommandLog::PreparedDestroy> CommandLog::PrepareRawNodeDestroy(
		Store &store,
		WorldId world,
		Entity instance,
		std::span<const RawIncomingReference> incoming,
		std::string description
	) {
		std::vector<PreparedDestroy> prepared;
		if (!Recording_ || Replaying || instance == NULL_ENTITY || !store.Alive(instance)) return prepared;
		std::vector<Entity> children;
		store.EachChild(instance, [&](Entity child) { children.push_back(child); });
		prepared.reserve(children.size() + 1);
		const EditId rootId = Track(world, instance);
		for (const Entity child : children) {
			Command reparent;
			reparent.Kind = CommandKind::Reparent;
			reparent.World = world;
			reparent.Subject = Track(world, child);
			reparent.OldParent = rootId;
			reparent.PublicationSubject = PathOf(store, child);
			reparent.PublicationSubjectUnique =
				ResolveUniquePath(store, reparent.PublicationSubject) == child;
			reparent.Description = description;
			prepared.push_back(PrepareHistoryCommand(std::move(reparent)));
		}
		Command node;
		node.Kind = CommandKind::Destroy;
		node.World = world;
		node.Subject = rootId;
		node.OldParent = Track(world, store.ParentOf(instance));
		node.SingleNodeDocument = true;
		node.DestroyedSubject = instance;
		CaptureInstanceDocument(node, store, instance);
		if (node.Document.empty()) throw std::logic_error("cannot capture raw node destruction");
		for (const auto &reference : incoming) {
			if (!store.Alive(reference.Owner) || !reference.Property.IsValid())
				throw std::logic_error("invalid incoming node reference");
			node.IncomingReferences.push_back(
				{Track(world, reference.Owner), reference.Property, PathOf(store, reference.Owner)}
			);
		}
		node.Description = std::move(description);
		prepared.push_back(PrepareHistoryCommand(std::move(node)));
		return prepared;
	}

	void CommandLog::CommitRawNodeDestroy(std::vector<PreparedDestroy> &&prepared) noexcept {
		for (PreparedDestroy &entry : prepared)
			CommitDestroy(std::move(entry));
	}

	void CommandLog::CommitDestroy(PreparedDestroy &&prepared) noexcept {
		static_assert(std::is_nothrow_move_constructible_v<Command>);
		static_assert(std::is_nothrow_move_assignable_v<Command>);
		if (!prepared.Entry) return;
		if (prepared.Owner != nullptr) {
			--prepared.Owner->PreparedHistoryCount;
			prepared.Owner = nullptr;
		}
		Push(std::move(*prepared.Entry), prepared.Publication.empty() ? nullptr : &prepared.Publication);
	}

	bool CommandLog::RecordUiDocumentImport(
		Store &store,
		WorldId world,
		const engine::gui::UiDocument &document,
		std::span<const Entity> roots,
		std::span<const Entity> themes,
		std::span<const Entity> parents,
		std::string description
	) {
		if (!world.IsValid() || (roots.empty() && themes.empty()) || roots.size() != parents.size())
			return false;
		for (const Entity root : roots)
			if (root == NULL_ENTITY || !store.Alive(root)) return false;
		for (const Entity theme : themes)
			if (theme == NULL_ENTITY || !store.Alive(theme)) return false;
		for (const Entity parent : parents)
			if (parent == NULL_ENTITY || !store.Alive(parent)) return false;

		engine::core::ByteWriter writer(0, engine::gui::DocumentLimits::HARD_MAXIMUM_BINARY_BYTES);
		engine::gui::DocumentReport report;
		if (!engine::gui::EncodeDocument(document, writer, report)) return false;

		Command command;
		command.Kind = CommandKind::UiDocumentImport;
		command.World = world;
		if (!roots.empty()) {
			command.Subject = Track(world, roots.front());
			command.OldParent = Track(world, parents.front());
		}
		command.Import.Encoded.assign(writer.Bytes().begin(), writer.Bytes().end());
		command.Import.Roots.reserve(roots.size());
		command.Import.Themes.reserve(themes.size());
		command.Import.Parents.reserve(parents.size());
		for (const Entity root : roots)
			command.Import.Roots.push_back(Track(world, root));
		for (const Entity theme : themes)
			command.Import.Themes.push_back(Track(world, theme));
		for (const Entity parent : parents)
			command.Import.Parents.push_back(Track(world, parent));
		command.Description = std::move(description);
		Push(std::move(command));
		return true;
	}

	void CommandLog::RecordReparent(
		WorldId world, Entity instance, Entity from, Entity to, std::string description
	) {
		if (instance == NULL_ENTITY) {
			return;
		}

		Command command;
		command.Kind = CommandKind::Reparent;
		command.World = world;
		command.Subject = Track(world, instance);
		command.OldParent = Track(world, from);
		command.NewParent = Track(world, to);
		command.Description = std::move(description);

		Push(std::move(command));
	}

	CommandLog::PreparedReparent::~PreparedReparent() {
		if (Owner != nullptr) --Owner->PreparedHistoryCount;
	}

	CommandLog::PreparedReparent::PreparedReparent(PreparedReparent &&other) noexcept
		: Entry(std::move(other.Entry)), Publication(std::move(other.Publication)),
		  Owner(std::exchange(other.Owner, nullptr)) {}

	CommandLog::PreparedReparent &CommandLog::PreparedReparent::operator=(PreparedReparent &&other) noexcept {
		if (this == &other) return *this;
		if (Owner != nullptr) --Owner->PreparedHistoryCount;
		Entry = std::move(other.Entry);
		Publication = std::move(other.Publication);
		Owner = std::exchange(other.Owner, nullptr);
		return *this;
	}

	CommandLog::PreparedReparent CommandLog::PrepareReparent(
		WorldId world, Entity instance, Entity from, Entity to, std::string description
	) {
		PreparedReparent prepared;
		if (!Recording_ || Replaying || instance == NULL_ENTITY) return prepared;
		if (BatchDepth == 0) throw std::logic_error("prepared reparent requires an active batch");

		Command command;
		command.Kind = CommandKind::Reparent;
		command.World = world;
		command.Subject = Track(world, instance);
		command.OldParent = Track(world, from);
		command.NewParent = Track(world, to);
		command.Description = std::move(description);

		// Nested callbacks can record edits while other prepared entries still own
		// slots. Push preserves those slots, so reserve them before the tree moves.
		const size_t slots = PreparedHistoryCount + 1;
		ReserveAdditional(Done, slots);
		ReserveAdditional(BatchSnapshot, slots);
		ReserveAdditional(SpareBatchSnapshot, slots);
		ReserveAdditional(BatchPublications, slots + 1);
		prepared.Publication.push_back(command);
		prepared.Entry.emplace(std::move(command));
		++PreparedHistoryCount;
		prepared.Owner = this;
		return prepared;
	}

	void CommandLog::CommitReparent(PreparedReparent &&prepared) noexcept {
		static_assert(std::is_nothrow_move_constructible_v<Command>);
		static_assert(std::is_nothrow_move_assignable_v<Command>);
		if (!prepared.Entry) return;
		if (prepared.Owner != nullptr) {
			--prepared.Owner->PreparedHistoryCount;
			prepared.Owner = nullptr;
		}
		Push(std::move(*prepared.Entry), prepared.Publication.empty() ? nullptr : &prepared.Publication);
	}

	void CommandLog::RecordProperty(
		WorldId world,
		Entity instance,
		engine::core::Name property,
		const PropertyValue &before,
		const PropertyValue &after,
		std::string description
	) {
		if (instance == NULL_ENTITY || !property.IsValid()) {
			return;
		}

		// See the declaration: a properties panel submits on every keystroke
		// that parses, and an undo stack full of writes that changed nothing is
		// one somebody has to press through rather than use.
		if (engine::game::ValuesEqual(before, after)) {
			return;
		}

		Command command;
		command.Kind = CommandKind::Property;
		command.World = world;
		command.Subject = Track(world, instance);
		command.Property = property;
		command.Before = before;
		command.After = after;
		if (before.Type == engine::ecs::PropertyType::Reference &&
			after.Type == engine::ecs::PropertyType::Reference) {
			command.BeforeReference = Track(world, before.Reference);
			command.AfterReference = Track(world, after.Reference);
		}
		command.Description = std::move(description);

		Push(std::move(command));
	}

	void CommandLog::RecordAttribute(
		WorldId world,
		Entity instance,
		engine::core::Name attribute,
		const PropertyValue &before,
		const PropertyValue &after,
		std::string description
	) {
		if (instance == NULL_ENTITY || !attribute.IsValid() || engine::game::ValuesEqual(before, after))
			return;
		Command command;
		command.Kind = CommandKind::Attribute;
		command.World = world;
		command.Subject = Track(world, instance);
		command.Property = attribute;
		command.Before = before;
		command.After = after;
		command.Description = std::move(description);
		Push(std::move(command));
	}

	void CommandLog::RecordComponent(
		WorldId world,
		Entity instance,
		engine::core::Name component,
		std::vector<std::byte> before,
		std::vector<std::byte> after,
		std::string description
	) {
		if (instance == NULL_ENTITY || !component.IsValid() || before == after) return;
		Command command;
		command.Kind = CommandKind::UiComponent;
		command.World = world;
		command.Subject = Track(world, instance);
		command.Component = component;
		command.ComponentBefore = std::move(before);
		command.ComponentAfter = std::move(after);
		command.Description = std::move(description);
		Push(std::move(command));
	}

	bool CommandLog::RecordFoliage(
		const Store &store,
		WorldId world,
		Entity field,
		std::vector<engine::scene::FoliageBatch> before,
		std::string description
	) {
		const auto *now = store.Get<engine::scene::FoliageField>(field);
		if (now == nullptr) return false;
		// A batch's key follows its plants.
		if (std::ranges::equal(
				before, now->Batches, {}, &engine::scene::FoliageBatch::Key, &engine::scene::FoliageBatch::Key
			))
			return false;
		auto edit = std::make_shared<Command::FoliageEdit>();
		edit->Before = std::move(before);
		edit->After = now->Batches;
		Command command;
		command.Kind = CommandKind::Foliage;
		command.World = world;
		command.Subject = Track(world, field);
		command.Plants = std::move(edit);
		command.Description = std::move(description);
		Push(std::move(command));
		return true;
	}

	bool RecordPropertyWrite(
		Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity instance,
		std::string_view name,
		const engine::game::PropertyValue &after,
		const char *description,
		CommandLog &commands
	) {
		const engine::core::Name key(name);
		const engine::ecs::PropertyDescriptor *property = nullptr;
		for (const auto &candidate : store.PropertiesOf(instance))
			if (candidate.Name == key) property = &candidate;
		engine::game::PropertyValue before;
		if (property == nullptr || !engine::game::ReadProperty(store, instance, *property, before) ||
			engine::game::ValuesEqual(before, after) ||
			!engine::game::WriteAuthoredProperty(store, instance, *property, after))
			return false;
		commands.RecordProperty(world, instance, key, before, after, description);
		return true;
	}

	size_t CommandLog::RecordTerrain(
		Store &store,
		WorldId world,
		const engine::scene::TerrainVolume &before,
		std::string description,
		engine::scene::TerrainMatter matter
	) {
		const std::shared_ptr<const engine::scene::TerrainVolume> now =
			matter == engine::scene::TerrainMatter::Water
				? engine::scene::PaintedWaterOf(store).Volume
				: engine::scene::TerrainSnapshotOf(store, engine::scene::TerrainWait::Never).Volume;
		std::vector<engine::scene::TerrainBrickKey> changed;
		engine::scene::ChangedTerrainBricks(before, *now, changed);
		if (changed.empty()) return 0;
		// The bricks of a volume at the changed places, null where it has none.
		const auto take = [&changed](const engine::scene::TerrainVolume &volume) {
			std::vector<engine::scene::TerrainPlacedBrick> out;
			out.reserve(changed.size());
			const auto placed = volume.Bricks();
			for (const engine::scene::TerrainBrickKey &key : changed) {
				const auto at =
					std::ranges::lower_bound(placed, key, {}, &engine::scene::TerrainPlacedBrick::Key);
				if (at != placed.end() && at->Key == key)
					out.push_back(*at);
				else
					out.push_back({key, nullptr, 0});
			}
			return out;
		};
		auto edit = std::make_shared<Command::GroundEdit>();
		edit->Before = take(before);
		edit->After = take(*now);
		edit->Matter = matter;
		Command command;
		command.Kind = CommandKind::Terrain;
		command.World = world;
		command.Ground = std::move(edit);
		command.Description = std::move(description);
		Push(std::move(command));
		return changed.size();
	}

	void CommandLog::RecordProceduralAuthority(
		WorldId world, std::vector<std::byte> before, std::vector<std::byte> after, std::string description
	) {
		using engine::script::ProceduralHostLimits;
		if (!world.IsValid() || before == after ||
			before.size() > ProceduralHostLimits::MaximumAuthorityBytes ||
			after.size() > ProceduralHostLimits::MaximumAuthorityBytes)
			return;

		Command command;
		command.Kind = CommandKind::ProceduralAuthority;
		command.World = world;
		command.AuthorityBefore = std::move(before);
		command.AuthorityAfter = std::move(after);
		command.Description = std::move(description);
		Push(std::move(command));
	}

	WorldPhysicsTables WorldPhysicsTables::Of(const Store &store) {
		WorldPhysicsTables tables;
		tables.Groups = engine::scene::CollisionGroupsOf(store);
		if (const auto *surfaces = store.Resource<engine::scene::SurfaceTable>()) tables.Surfaces = *surfaces;
		return tables;
	}

	bool CommandLog::EditWorldPhysics(
		Store &store, WorldId world, std::string description, const std::function<void(Store &)> &edit
	) {
		using engine::scene::Collider;
		using engine::spatial::LayerMask;
		const WorldPhysicsTables before = WorldPhysicsTables::Of(store);
		struct Held {
			Entity Owner;
			LayerMask Layer;
			LayerMask Mask;
		};
		std::vector<Held> held;
		store.Each<const Collider>([&](Entity owner, const Collider &collider) {
			held.push_back({owner, collider.Layer, collider.Mask});
		});
		edit(store);
		WorldPhysicsTables after = WorldPhysicsTables::Of(store);
		if (before == after) return false;

		auto physics = std::make_shared<Command::PhysicsEdit>();
		for (const Held &was : held) {
			const Collider *collider = store.Alive(was.Owner) ? store.Get<Collider>(was.Owner) : nullptr;
			if (collider != nullptr && collider->Layer != was.Layer)
				physics->Moved.push_back({Track(world, was.Owner), was.Layer, was.Mask});
		}
		physics->Before = before;
		physics->After = std::move(after);

		Command command;
		command.Kind = CommandKind::WorldPhysics;
		command.World = world;
		command.Physics = std::move(physics);
		command.Description = std::move(description);
		Push(std::move(command));
		return true;
	}

	void CommandLog::RecordRenderingProfile(
		WorldId world,
		engine::core::Name profile,
		std::string before,
		std::string after,
		std::string description
	) {
		if (!world.IsValid() || !profile.IsValid() || before == after) return;
		Command command;
		command.Kind = CommandKind::RenderingProfile;
		command.World = world;
		command.ProfileName = profile;
		command.ProfileBefore = std::move(before);
		command.ProfileAfter = std::move(after);
		command.Description = std::move(description);
		Push(std::move(command));
	}

	bool CommandLog::RenameWorld(WorldId world, engine::core::Name desired) {
		if (Universe == nullptr || !world.IsValid() || !desired.IsValid() || !Recording_ || Replaying ||
			Open.InProgress() || BatchDepth != 0 || !WorldRenameCoordinator || Universe->TickInFlight())
			return false;
		const auto current = Universe->NameOf(world);
		if (!current.IsValid() || current == desired || Universe->Find(desired).IsValid()) return false;
		std::vector<Bound> added;
		auto rollback = [&] {
			for (const auto &bound : added) {
				const auto found = Ids.find(bound);
				if (found != Ids.end()) {
					Entities.erase(found->second);
					Ids.erase(found);
				}
			}
		};
		try {
			EnsureReverseIds();
			Command command;
			command.Kind = CommandKind::RenameWorld;
			command.World = world;
			command.WorldNameBefore = current;
			command.WorldNameAfter = desired;
			command.Description = "Rename world";
			std::vector<Bound> mouths;
			for (const WorldId candidate : Universe->Worlds()) {
				if (Universe->IsRemote(candidate)) return false;
				Universe->Enter(candidate, [&](Store &store) {
					store.Each<const engine::scene::Wormhole>([&](Entity entity,
																  const engine::scene::Wormhole &mouth) {
						if (mouth.DestinationWorld == current) mouths.push_back({candidate, entity});
					});
				});
			}
			added.reserve(mouths.size());
			command.WorldRenameMouths.reserve(mouths.size());
			Done.reserve(Done.size() + 1);
			for (const auto &mouth : mouths) {
				const bool isNew = !Ids.contains(mouth);
				const auto id = Track(mouth.World, mouth.Instance);
				if (isNew) added.push_back(mouth);
				command.WorldRenameMouths.push_back({mouth.World, id});
			}
			if (!ApplyWorldRename(command, true)) {
				rollback();
				return false;
			}
			// Push may notify an observer after storing the command.
			try {
				Push(std::move(command));
			} catch (...) {
				try {
					ENGINE_WARN("world rename observer failed after commit");
				} catch (...) {}
			}
			FinalizeWorldRename(world, current);
			return true;
		} catch (const std::bad_alloc &) {
			rollback();
			return false;
		} catch (const std::length_error &) {
			rollback();
			return false;
		}
	}

	void CommandLog::FinalizeWorldRename(WorldId world, engine::core::Name previous) {
		try {
			if (WorldRenameFinalizer) WorldRenameFinalizer(world, previous);
		} catch (...) {
			try {
				ENGINE_WARN("world rename presentation cleanup failed after commit");
			} catch (...) {}
		}
	}

	bool CommandLog::ApplyWorldRename(const Command &command, bool forward) {
		if (!WorldRenameCoordinator || Universe == nullptr || Universe->TickInFlight()) return false;
		const auto from = forward ? command.WorldNameBefore : command.WorldNameAfter;
		const auto to = forward ? command.WorldNameAfter : command.WorldNameBefore;
		if (Universe->NameOf(command.World) != from || Universe->Find(to).IsValid()) return false;

		using Write = std::function<void(Store &, engine::ecs::Scheduler &)>;
		struct PreparedWrite {
			WorldId World;
			Write Body;
		};
		std::vector<PreparedWrite> writes;
		writes.reserve(command.WorldRenameMouths.size());
		for (const WorldId world : Universe->Worlds()) {
			if (Universe->IsRemote(world)) return false;
			size_t count = 0;
			bool valid = true;
			Universe->Enter(world, [&](Store &store, engine::ecs::Scheduler &) {
				for (const auto &row : command.WorldRenameMouths) {
					if (row.World != world) continue;
					const Entity entity = ResolveInWorld(row.Instance, world);
					const auto *mouth = store.Get<engine::scene::Wormhole>(entity);
					if (mouth == nullptr || mouth->DestinationWorld != from) {
						valid = false;
						return;
					}
					++count;
					writes.push_back(
						{world, [entity, to](Store &target, engine::ecs::Scheduler &) {
							 target.GetMutable<engine::scene::Wormhole>(entity)->DestinationWorld = to;
						 }}
					);
				}
				if (count != 0)
					store.ReserveChangedEntities(
						engine::ecs::Components::Of<engine::scene::Wormhole>(), count
					);
			});
			if (!valid) return false;
		}
		if (writes.size() != command.WorldRenameMouths.size()) return false;
		if (!WorldRenameCoordinator(command.World, from, to)) return false;
		for (const auto &write : writes)
			Universe->Enter(write.World, write.Body);
		return true;
	}

	bool CommandLog::Apply(Command &command, bool forward) {
		if (Universe == nullptr || !command.World.IsValid()) {
			return false;
		}
		if (command.Kind == CommandKind::RenameWorld) return ApplyWorldRename(command, forward);
		if (command.Kind == CommandKind::RenderingProfile) {
			return RenderingProfileApplier &&
				   RenderingProfileApplier(
					   command.ProfileName, forward ? command.ProfileAfter : command.ProfileBefore
				   );
		}

		// **A rebuild is a create and its reverse is a destroy, so the two kinds
		// are one operation read in two directions.** Writing them as four cases
		// would be four places for the parent to be resolved differently.
		//
		// Redoing a `Create` rebuilds and undoing it destroys; a `Destroy` is
		// the same two the other way round.
		const bool rebuilding = (command.Kind == CommandKind::Create) == forward;

		bool landed = false;

		Universe->Enter(command.World, [&](Store &store) {
			switch (command.Kind) {
			case CommandKind::Create:
			case CommandKind::Destroy: {
				if (rebuilding) {
					std::vector<engine::ecs::StoredReferenceUpdate> restored;
					restored.reserve(command.IncomingReferences.size());
					if (command.SingleNodeDocument)
						for (const auto &reference : command.DocumentReferences) {
							const Entity target = ResolveInWorld(reference.Target, command.World);
							if (target == NULL_ENTITY || !store.Alive(target)) return;
						}
					// The parent may itself have been rebuilt since, which is
					// what the id table is for. A parent that no longer resolves
					// rebuilds as a root rather than refusing - the subtree is
					// still the author's work and losing it to a missing parent
					// would be the delete-nobody-asked-for this log exists to
					// undo.
					const Entity parent = Resolve(command.OldParent);

					std::string error;
					std::vector<engine::game::InstanceDocumentIdentity> identities;
					const Entity rebuilt = engine::game::ReadInstanceDocument(
						store,
						command.Document,
						store.Alive(parent) ? parent : NULL_ENTITY,
						error,
						&identities
					);

					if (rebuilt == NULL_ENTITY) {
						ENGINE_WARN("undo could not rebuild '{}': {}", command.Description, error);
						return;
					}
					std::unordered_map<uint32_t, Entity> items;
					if (!command.SingleNodeDocument &&
						(!command.DocumentReferences.empty() || !command.IncomingReferences.empty()))
						for (const auto &identity : identities)
							items.emplace(identity.LocalId, identity.Instance);
					for (const auto &reference : command.DocumentReferences) {
						const Entity target = ResolveInWorld(reference.Target, command.World);
						if (command.SingleNodeDocument) {
							if (store.RestoreReference(rebuilt, reference.Property, target)) continue;
							store.Destroy(rebuilt);
							return;
						}
						const auto holder = items.find(reference.Item);
						std::string reason = "its target is gone";
						if (holder == items.end() || target == NULL_ENTITY || !store.Alive(target) ||
							!engine::game::WriteForestReference(
								store, holder->second, reference.Property, reference.Component, target, reason
							))
							ENGINE_WARN(
								"'{}' came back without its {}: {}",
								command.Description,
								reference.Property.Text(),
								reason
							);
					}
					for (const EditId childId : command.AdditionalChildren) {
						const Entity child = ResolveInWorld(childId, command.World);
						if (child == NULL_ENTITY || !store.Alive(child) ||
							store.ParentOf(child) != NULL_ENTITY)
							continue;
						if (!store.SetParent(child, rebuilt)) {
							store.Destroy(rebuilt);
							return;
						}
					}
					for (const auto &reference : command.IncomingReferences) {
						const Entity owner = ResolveInWorld(reference.Owner, command.World);
						if (owner == NULL_ENTITY || !store.Alive(owner)) continue;
						Entity current = NULL_ENTITY;
						if (!store.GetStoredReference(owner, reference.Property, current)) continue;
						// A peer's rebuild names no local handle. The owner holds either
						// nothing or the handle of its own deleted copy.
						// A subtree's destroyed members are dead handles the same way.
						const bool foreign = command.DestroyedSubject == NULL_ENTITY;
						Entity target = rebuilt;
						if (!command.SingleNodeDocument) {
							const auto item = items.find(reference.Item);
							if (item == items.end()) continue;
							target = item->second;
						}
						if (foreign ? current != NULL_ENTITY && store.Alive(current)
									: current != command.DestroyedSubject)
							continue;
						restored.push_back({owner, reference.Property, current, target});
					}
					bool referencesRestored = false;
					try {
						referencesRestored = store.RestoreStoredReferences(restored);
					} catch (...) {
						if (command.SingleNodeDocument)
							store.Destroy(rebuilt);
						else
							store.DestroyInstance(rebuilt);
						throw;
					}
					if (!referencesRestored) {
						if (command.SingleNodeDocument)
							store.Destroy(rebuilt);
						else
							store.DestroyInstance(rebuilt);
						return;
					}

					for (const auto &binding : command.DocumentBindings) {
						const auto found =
							std::find_if(identities.begin(), identities.end(), [&](const auto &identity) {
								return identity.LocalId == binding.LocalId;
							});
						if (found != identities.end())
							Rebind(binding.Instance, command.World, found->Instance);
					}
					Rebind(command.Subject, command.World, rebuilt);
					landed = true;
					return;
				}

				const Entity subject = Resolve(command.Subject);
				if (subject == NULL_ENTITY || !store.Alive(subject)) {
					return;
				}
				if (command.SingleNodeDocument) {
					std::vector<EditId> children;
					store.EachChild(subject, [&](Entity child) {
						children.push_back(Track(command.World, child));
					});
					std::vector<Command::IncomingReference> incoming;
					bool readable = true;
					store.Each<const engine::ecs::InstanceClass>([&](Entity owner, const auto &) {
						if (owner == subject || !readable) return;
						const auto klass = store.ClassOf(owner);
						if (!klass.IsValid()) return;
						for (const auto &property : engine::ecs::Classes::Describe(klass).Properties) {
							if (property.Type != engine::ecs::PropertyType::Reference ||
								property.Name == engine::core::Name("Parent"))
								continue;
							PropertyValue value;
							if (!engine::game::ReadProperty(store, owner, property, value) ||
								value.Reference != subject)
								continue;
							Entity stored = NULL_ENTITY;
							if (!property.Writable || property.PrepareStoredReference == nullptr ||
								!store.GetStoredReference(owner, property.Name, stored) ||
								stored != subject) {
								readable = false;
								return;
							}
							incoming.push_back(
								{Track(command.World, owner), property.Name, PathOf(store, owner)}
							);
						}
					});
					if (!readable) {
						ENGINE_WARN(
							"cannot redo '{}': an incoming reference cannot be captured", command.Description
						);
						return;
					}
					command.AdditionalChildren = std::move(children);
					command.IncomingReferences = std::move(incoming);
				}

				// Photographed again rather than trusting the document recorded
				// at the time: everything done to the subtree since is part of
				// what the other direction has to give back.
				CaptureInstanceDocument(command, store, subject);
				if (command.SingleNodeDocument) command.DestroyedSubject = subject;
				command.OldParent = Track(command.World, store.ParentOf(subject));

				if (command.SingleNodeDocument)
					store.Destroy(subject);
				else
					store.DestroyInstance(subject);
				for (const auto &binding : command.DocumentBindings)
					Rebind(binding.Instance, command.World, NULL_ENTITY);
				Rebind(command.Subject, command.World, NULL_ENTITY);
				landed = true;
				return;
			}

			case CommandKind::Reparent: {
				const Entity subject = Resolve(command.Subject);
				if (subject == NULL_ENTITY || !store.Alive(subject)) {
					return;
				}

				const Entity target = Resolve(forward ? command.NewParent : command.OldParent);
				if (target != NULL_ENTITY && !store.Alive(target)) {
					return;
				}

				landed = store.SetParent(subject, target);
				return;
			}

			case CommandKind::Property: {
				const Entity subject = Resolve(command.Subject);
				if (subject == NULL_ENTITY || !store.Alive(subject)) {
					return;
				}

				const engine::ecs::PropertyDescriptor *descriptor =
					DescriptorOf(store, subject, command.Property);
				if (descriptor == nullptr) {
					return;
				}

				PropertyValue value = forward ? command.After : command.Before;
				if (value.Type == engine::ecs::PropertyType::Reference) {
					const EditId targetId = forward ? command.AfterReference : command.BeforeReference;
					value.Reference = ResolveInWorld(targetId, command.World);
					if (targetId && (value.Reference == NULL_ENTITY || !store.Alive(value.Reference))) return;
				}
				landed = engine::game::WriteProperty(store, subject, *descriptor, value);
				return;
			}

			case CommandKind::UiComponent: {
				const Entity subject = Resolve(command.Subject);
				if (subject == NULL_ENTITY || !store.Alive(subject)) return;
				landed = ApplyComponent(
					store,
					subject,
					command.Component,
					forward ? std::span<const std::byte>(command.ComponentAfter)
							: std::span<const std::byte>(command.ComponentBefore)
				);
				return;
			}

			case CommandKind::ProceduralAuthority: {
				const auto &bytes = forward ? command.AuthorityAfter : command.AuthorityBefore;
				if (bytes.empty()) {
					if (!store.HasResource<engine::script::ProceduralAuthority>()) return;
					store.RemoveResource<engine::script::ProceduralAuthority>();
					landed = true;
					return;
				}
				if (bytes.size() > engine::script::ProceduralHostLimits::MaximumAuthorityBytes) return;
				engine::procedural::Diagnostic diagnostic;
				landed = engine::script::DecodeProceduralAuthority(
					store,
					std::span(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()),
					diagnostic
				);
				return;
			}
			case CommandKind::Attribute: {
				const Entity subject = Resolve(command.Subject);
				if (subject == NULL_ENTITY || !store.Alive(subject)) return;
				// `Opaque` is the absent attribute, and writing it removes one.
				engine::ecs::AttributeValue value;
				(void)engine::game::ValueToAttribute(forward ? command.After : command.Before, value);
				landed = engine::ecs::SetAttribute(store, subject, command.Property, value);
				return;
			}

			case CommandKind::WorldPhysics: {
				if (command.Physics == nullptr) return;
				const WorldPhysicsTables &tables = forward ? command.Physics->After : command.Physics->Before;
				engine::scene::ReplaceCollisionGroups(store, tables.Groups);
				const auto *surfaces = store.Resource<engine::scene::SurfaceTable>();
				if ((surfaces != nullptr ? *surfaces : engine::scene::SurfaceTable{}) != tables.Surfaces)
					store.SetResource(tables.Surfaces);
				if (!forward) {
					for (const auto &member : command.Physics->Moved) {
						const Entity owner = ResolveInWorld(member.Instance, command.World);
						if (owner == NULL_ENTITY || !store.Alive(owner)) continue;
						auto *collider = store.GetMutable<engine::scene::Collider>(owner);
						if (collider == nullptr) continue;
						collider->Layer = member.Layer;
						collider->Mask = member.Mask;
					}
				}
				landed = true;
				return;
			}

			case CommandKind::Foliage: {
				const Entity subject = Resolve(command.Subject);
				if (command.Plants == nullptr || subject == NULL_ENTITY || !store.Alive(subject)) return;
				landed = engine::scene::SetFoliageBatches(
					store, subject, forward ? command.Plants->After : command.Plants->Before
				);
				return;
			}

			case CommandKind::Terrain:
				landed = command.Ground != nullptr &&
						 engine::scene::SetTerrainBricks(
							 store,
							 forward ? command.Ground->After : command.Ground->Before,
							 command.Ground->Matter
						 );
				return;

			case CommandKind::RenameWorld:
			case CommandKind::RenderingProfile:
				return;

			case CommandKind::UiDocumentImport: {
				const auto resolve = [this, &command](EditId id) {
					return ResolveInWorld(id, command.World);
				};
				if (!forward) {
					bool removed = false;
					for (const EditId id : command.Import.Roots) {
						const Entity root = resolve(id);
						if (root != NULL_ENTITY && store.Alive(root)) {
							store.DestroyInstance(root);
							removed = true;
						}
						Rebind(id, command.World, NULL_ENTITY);
					}
					for (const EditId id : command.Import.Themes) {
						const Entity theme = resolve(id);
						if (theme != NULL_ENTITY && store.Alive(theme)) {
							store.DestroyInstance(theme);
							removed = true;
						}
						Rebind(id, command.World, NULL_ENTITY);
					}
					landed = removed;
					return;
				}

				if ((command.Import.Roots.empty() && command.Import.Themes.empty()) ||
					command.Import.Roots.size() != command.Import.Parents.size() ||
					command.Import.Encoded.empty())
					return;
				std::vector<Entity> parents;
				parents.reserve(command.Import.Parents.size());
				for (const EditId id : command.Import.Parents) {
					const Entity parent = resolve(id);
					if (parent == NULL_ENTITY || !store.Alive(parent)) return;
					parents.push_back(parent);
				}
				engine::core::ByteReader reader(command.Import.Encoded);
				engine::gui::UiDocument document;
				engine::gui::DocumentReport report;
				if (!engine::gui::DecodeDocument(reader, document, report)) return;
				std::vector<Entity> roots;
				std::vector<Entity> themes;
				if (!engine::gui::ImportDocument(store, document, roots, report, {}, &themes)) return;
				if (roots.size() != command.Import.Roots.size() ||
					themes.size() != command.Import.Themes.size()) {
					for (const Entity root : roots)
						if (store.Alive(root)) store.DestroyInstance(root);
					for (const Entity theme : themes)
						if (store.Alive(theme)) store.DestroyInstance(theme);
					return;
				}
				for (size_t index = 0; index < roots.size(); ++index) {
					if (store.SetParent(roots[index], parents[index])) continue;
					for (const Entity root : roots)
						if (store.Alive(root)) store.DestroyInstance(root);
					for (const Entity theme : themes)
						if (store.Alive(theme)) store.DestroyInstance(theme);
					return;
				}
				for (size_t index = 0; index < roots.size(); ++index)
					Rebind(command.Import.Roots[index], command.World, roots[index]);
				for (size_t index = 0; index < themes.size(); ++index)
					Rebind(command.Import.Themes[index], command.World, themes[index]);
				landed = true;
				return;
			}
			}
		});

		return landed;
	}

	void CommandLog::AppendReplayPublication(
		std::vector<Command> &publication, const Command &command, bool forward
	) {
		// World renames, UI component edits, procedural authority, rendering
		// profiles, attributes, physics tables, plants and ground are not part of the peer protocol.
		if (Universe == nullptr || !command.World.IsValid() || command.Kind == CommandKind::RenameWorld ||
			command.Kind == CommandKind::UiComponent || command.Kind == CommandKind::ProceduralAuthority ||
			command.Kind == CommandKind::RenderingProfile || command.Kind == CommandKind::Attribute ||
			command.Kind == CommandKind::WorldPhysics || command.Kind == CommandKind::Foliage ||
			command.Kind == CommandKind::Terrain)
			return;
		const auto subjectPath = [&](Command &published) {
			published.PublicationSubject.clear();
			published.PublicationSubjectUnique = false;
			Universe->Enter(published.World, [&](Store &store) {
				const Entity subject = Resolve(published.Subject);
				if (subject == NULL_ENTITY || !store.Alive(subject)) return;
				published.PublicationSubject = PathOf(store, subject);
				published.PublicationSubjectUnique =
					ResolveUniquePath(store, published.PublicationSubject) == subject;
			});
		};
		if (!forward && command.Kind == CommandKind::UiDocumentImport) {
			// An import is undone by deleting each root it created.
			for (const EditId root : command.Import.Roots) {
				Command removal;
				removal.Kind = CommandKind::Destroy;
				removal.World = command.World;
				removal.Subject = root;
				removal.Description = command.Description;
				subjectPath(removal);
				if (!removal.PublicationSubject.empty()) publication.push_back(std::move(removal));
			}
			return;
		}
		Command published = command;
		published.Waypoint = 0;
		if (!forward) {
			switch (published.Kind) {
			case CommandKind::Create:
				published.Kind = CommandKind::Destroy;
				break;
			case CommandKind::Destroy:
				published.Kind = CommandKind::Create;
				break;
			case CommandKind::Reparent:
				std::swap(published.OldParent, published.NewParent);
				break;
			case CommandKind::Property:
				std::swap(published.Before, published.After);
				std::swap(published.BeforeReference, published.AfterReference);
				break;
			default:
				break;
			}
		}
		if (published.Kind != CommandKind::Create && published.Kind != CommandKind::UiDocumentImport)
			subjectPath(published);
		publication.push_back(std::move(published));
	}

	bool CommandLog::Undo(const std::function<void()> &afterReplay) {
		++Revision;
		if (BatchDepth != 0 || Done.empty()) {
			return false;
		}
		const uint64_t pendingWaypoint = Done.back().Waypoint;
		for (auto at = Done.rbegin(); at != Done.rend() && at->Waypoint == pendingWaypoint; ++at) {
			if (HasUnavailableWorld(*at)) {
				ENGINE_WARN("cannot undo: the edit's world is unavailable after factory replacement");
				return false;
			}
		}
		if (Done.back().Kind == CommandKind::RenameWorld) {
			try {
				const std::string named = Done.back().Description;
				Undone.reserve(Undone.size() + 1);
				if (!ApplyWorldRename(Done.back(), false)) return false;
				const auto world = Done.back().World;
				const auto previous = Done.back().WorldNameAfter;
				Undone.push_back(std::move(Done.back()));
				Done.pop_back();
				Cut = Done.size();
				if (Open.InProgress()) Open.DepthAtStart = std::min(Open.DepthAtStart, Done.size());
				FinalizeWorldRename(world, previous);
				if (afterReplay) afterReplay();
				try {
					if (Listener.Undone) Listener.Undone(named);
				} catch (...) {}
				return true;
			} catch (const std::bad_alloc &) {
				return false;
			} catch (const std::length_error &) {
				return false;
			}
		}

		// The whole waypoint, newest first. A command recorded outside a
		// recording is a waypoint of its own, so a log nobody groups behaves
		// exactly as it did before waypoints existed.
		const uint64_t waypoint = Done.back().Waypoint;
		const std::string named(Done.back().Description);

		const bool wasReplaying = Replaying;
		Replaying = true;

		size_t landed = 0;
		std::vector<Command> publication;
		while (!Done.empty() && Done.back().Waypoint == waypoint) {
			Command command = std::move(Done.back());
			Done.pop_back();

			// **A command whose subject has gone is dropped, not retried.** The
			// alternative is applying it to whatever now occupies the row, and
			// the store reuses indices - so the wrong instance is not a remote
			// possibility but the ordinary case.
			const size_t published = publication.size();
			AppendReplayPublication(publication, command, false);
			const bool applied = Apply(command, false);
			if (applied) {
				landed++;
			} else {
				publication.resize(published);
				ENGINE_WARN("nothing to undo for '{}' - its subject is gone", command.Description);
			}

			// **Kept on the redo stack even when it did not land**, so a group
			// is not silently split in half: a redo of a waypoint whose middle
			// command was unreversible has to face the same partial state
			// rather than a shorter group that looks complete.
			// An import whose whole membership was independently deleted is the
			// exception. Its original bytes would create a new, stale document on
			// redo, so the lost import is dropped from history rather than revived.
			if (command.Kind != CommandKind::UiDocumentImport || applied) {
				Undone.push_back(std::move(command));
			}
		}

		Replaying = wasReplaying;
		// A cut, so a later `SetWaypoint` cannot merge across an undo into
		// commands the stack no longer holds in the order they were made.
		Cut = Done.size();
		if (Open.InProgress()) Open.DepthAtStart = std::min(Open.DepthAtStart, Done.size());

		if (landed == 0) {
			return false;
		}
		if (afterReplay) afterReplay();
		// Peers hold the document this author just changed, so the reversal
		// crosses as one forward waypoint. It never enters their undo stacks.
		if (Listener.Committed && !publication.empty()) Listener.Committed(NextWaypoint(), publication);
		if (Listener.Undone) {
			Listener.Undone(named);
		}
		return true;
	}

	bool CommandLog::Redo(const std::function<void()> &afterReplay) {
		++Revision;
		if (BatchDepth != 0 || Undone.empty()) {
			return false;
		}
		const uint64_t pendingWaypoint = Undone.back().Waypoint;
		for (auto at = Undone.rbegin(); at != Undone.rend() && at->Waypoint == pendingWaypoint; ++at) {
			if (HasUnavailableWorld(*at)) {
				ENGINE_WARN("cannot redo: the edit's world is unavailable after factory replacement");
				return false;
			}
		}
		if (Undone.back().Kind == CommandKind::RenameWorld) {
			try {
				const std::string named = Undone.back().Description;
				Done.reserve(Done.size() + 1);
				if (!ApplyWorldRename(Undone.back(), true)) return false;
				const auto world = Undone.back().World;
				const auto previous = Undone.back().WorldNameBefore;
				Done.push_back(std::move(Undone.back()));
				Undone.pop_back();
				Cut = Done.size();
				if (Open.InProgress()) ++Open.DepthAtStart;
				FinalizeWorldRename(world, previous);
				if (afterReplay) afterReplay();
				try {
					if (Listener.Redone) Listener.Redone(named);
				} catch (...) {}
				return true;
			} catch (const std::bad_alloc &) {
				return false;
			} catch (const std::length_error &) {
				return false;
			}
		}

		const uint64_t waypoint = Undone.back().Waypoint;

		const bool wasReplaying = Replaying;
		Replaying = true;

		// Forwards, which is the order they were made in - the reverse of the
		// order `Undo` reversed them in, and the reason `Undone` holds them
		// newest-last.
		size_t landed = 0;
		std::string named;
		std::vector<Command> publication;
		while (!Undone.empty() && Undone.back().Waypoint == waypoint) {
			Command command = std::move(Undone.back());
			Undone.pop_back();

			const size_t published = publication.size();
			AppendReplayPublication(publication, command, true);
			if (Apply(command, true)) {
				landed++;
			} else {
				publication.resize(published);
				ENGINE_WARN("nothing to redo for '{}' - its subject is gone", command.Description);
			}

			named = command.Description;
			const bool priorRecording = Open.InProgress() && command.Waypoint != Open.Waypoint;
			Done.push_back(std::move(command));
			if (priorRecording) ++Open.DepthAtStart;
		}

		Replaying = wasReplaying;
		Cut = Done.size();

		if (landed == 0) {
			return false;
		}
		if (afterReplay) afterReplay();
		if (Listener.Committed && !publication.empty()) Listener.Committed(NextWaypoint(), publication);
		if (Listener.Redone) {
			Listener.Redone(named);
		}
		return true;
	}

	void CommandLog::Forget(WorldId world) {
		++Revision;
		if (BatchDepth != 0 || !world.IsValid()) {
			return;
		}
		const auto affects = [world](const Command &command) {
			return command.World == world || (command.Kind == CommandKind::RenameWorld &&
											  std::any_of(
												  command.WorldRenameMouths.begin(),
												  command.WorldRenameMouths.end(),
												  [world](const auto &mouth) { return mouth.World == world; }
											  ));
		};
		size_t cutThrough = 0;
		for (size_t index = 0; index < Done.size(); ++index) {
			if (Done[index].Kind == CommandKind::RenameWorld && affects(Done[index])) cutThrough = index + 1;
		}
		const bool renameInRedo = std::any_of(Undone.begin(), Undone.end(), [&](const Command &command) {
			return command.Kind == CommandKind::RenameWorld && affects(command);
		});
		if (cutThrough != 0) {
			Done.erase(Done.begin(), Done.begin() + static_cast<ptrdiff_t>(cutThrough));
			Cut = Cut > cutThrough ? Cut - cutThrough : 0;
			if (Open.InProgress())
				Open.DepthAtStart = Open.DepthAtStart > cutThrough ? Open.DepthAtStart - cutThrough : 0;
		}
		if (cutThrough != 0 || renameInRedo) Undone.clear();

		// The ids the dropped commands referred to go too. An `EditId` left
		// bound to a handle in a destroyed world is a row that `Track` could
		// hand back for an entity the store has since recycled into something
		// else - the same reasoning as `Rebind`'s reverse-row erase.
		const auto forgetIds = [this](const Command &command) {
			auto forget = [this](EditId id) {
				if (!id) {
					return;
				}
				if (const auto found = Entities.find(id.Value); found != Entities.end()) {
					Ids.erase(found->second);
					Entities.erase(found);
				}
			};
			for (const EditId id : {command.Subject, command.OldParent, command.NewParent}) {
				forget(id);
			}
			for (const EditId id : command.Import.Roots)
				forget(id);
			for (const EditId id : command.Import.Themes)
				forget(id);
			for (const EditId id : command.Import.Parents)
				forget(id);
		};

		const auto drop = [&](std::vector<Command> &stack) {
			const auto first = std::remove_if(stack.begin(), stack.end(), [&](const Command &command) {
				if (!affects(command)) {
					return false;
				}
				forgetIds(command);
				return true;
			});
			stack.erase(first, stack.end());
		};

		const auto survivingBoundary = [&](size_t boundary) {
			boundary = std::min(boundary, Done.size());
			return static_cast<size_t>(std::count_if(
				Done.begin(),
				Done.begin() + static_cast<ptrdiff_t>(boundary),
				[world](const Command &command) { return command.World != world; }
			));
		};
		Cut = survivingBoundary(Cut);
		if (Open.InProgress()) Open.DepthAtStart = survivingBoundary(Open.DepthAtStart);
		drop(Done);
		drop(Undone);
		for (auto at = Entities.begin(); at != Entities.end();) {
			if (at->second.World != world) {
				++at;
				continue;
			}
			Ids.erase(at->second);
			at = Entities.erase(at);
		}
	}

	void CommandLog::Clear() {
		++Revision;
		if (BatchDepth != 0) return;
		Done.clear();
		Undone.clear();
		Cut = 0;
		if (Open.InProgress()) Open.DepthAtStart = 0;
		Entities.clear();
		Ids.clear();
		ReverseIdsComplete = true;
		// Open tabs may still hold old identities; do not reuse them after a clear.
	}
}

#include "CommonRows.hpp"
#include "ShardSets.hpp"
#include "ShardTables.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardCommons.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		namespace common_limits = shard_common_limits;

		// Removals kept for a shard that has not heard of them. One that is further behind
		// starts from nothing.
		constexpr size_t KEPT_REMOVALS = 65'536;
		// Rows looked at in turn each tick, for what nothing else notices, and bodies
		// compared every tick.
		constexpr size_t TURNS = 64;
		constexpr size_t MOVERS = 512;
		// What names this module to `Store::ObserveTree`.
		constexpr char TREE_READER = 0;

		struct KnownRow {
			uint64_t Handle = 0;
			uint64_t Stamp = 0;
			uint64_t Print = 0;
		};

		// The rows that have one component, looked through when that was written anywhere.
		struct KnownColumn {
			uint64_t Seen = 0;
			uint64_t Reading = 0;
			size_t At = 0;
			std::vector<uint32_t> Rows;
		};

		// Resource: what this shard tells about, and in which order it changed. Never saved.
		struct ShardCommons {
			bool Open = false;
			uint64_t Stamp = 0;
			// Removals up to here are forgotten.
			uint64_t Pruned = 0;
			// By entity index.
			std::unordered_map<uint32_t, KnownRow> Rows;
			// By stamp.
			std::map<uint64_t, uint64_t> Changed;
			std::map<uint64_t, uint64_t> Removed;
			std::map<uint32_t, KnownColumn> Columns;
			std::vector<uint32_t> Order;
			size_t Turn = 0;
			std::vector<uint32_t> Movers;
			// Written by a copy that came, so nothing has to find them.
			std::vector<uint32_t> Again;
			// Rows that went to another shard, which will tell about them.
			std::unordered_set<uint64_t> Left;
			uint64_t Journal = 0;
			uint64_t JournalAt = 0;
		};

		// Resource, saved: players who changed shard, so a script is told of each once.
		struct ShardPlayers {
			// By handle.
			std::vector<uint64_t> Passing;
			uint32_t HandingOver = 0;
			// Who waits to be sent to the shard of their spawn, by handle. Never saved.
			std::vector<uint64_t> Held;
		};

		uint32_t IndexOf(Entity row) {
			return static_cast<uint32_t>(row.Id);
		}

		bool HasRow(const ecs::Store &store, Entity row) {
			return store.Alive(row) && store.ClassOf(row).IsValid();
		}

		ShardPlayers &PlayersIn(ecs::Store &store) {
			if (!store.HasResource<ShardPlayers>()) store.SetResource(ShardPlayers{});
			return *store.ResourceMutable<ShardPlayers>();
		}

		// Whether a row and what is under it may be the same in every shard.
		bool MayBeCommon(const ecs::Store &store, Entity row) {
			static const std::array OWN{
				// What one client sees, drawn by the shard it is in.
				ecs::Classes::Find(core::Name("PlayerGui")),
				ecs::Classes::Find(core::Name("PlayerScripts")),
				// Split into chunks by itself, and the same in every shard's file.
				ecs::Classes::Find(core::Name("Terrain"))
			};
			if (ecs::Store::IsPredicted(row) || store.Has<CellMember>(row)) return false;
			if (std::ranges::find(OWN, store.ClassOf(row)) != OWN.end()) return false;
			if (const auto *ghost = store.Get<ShardGhost>(row)) return ghost->Common != 0;
			// Something made since the start that has a place is shown by where it is.
			return store.Has<ServiceComponent>(row) || ecs::Store::HandleBlockOf(row) == 0 ||
				   StreamedRootOf(store, row) != row;
		}

		void Visit(const ecs::Store &store, Entity row, const std::function<void(Entity)> &body) {
			if (!MayBeCommon(store, row)) return;
			body(row);
			store.EachChild(row, [&](Entity child) { Visit(store, child, body); });
		}

		bool IsPlayer(const ecs::Store &store, Entity row) {
			return HasRow(store, row) && store.IsA(row, PlayerClass());
		}

		bool IsUnderPlayers(const ecs::Store &store, Entity row) {
			const Entity players = PlayersOf(store);
			for (Entity at = row; at != NULL_ENTITY; at = store.ParentOf(at))
				if (at == players) return true;
			return false;
		}

		// Whether this shard tells the others about a row.
		bool Tells(const ecs::Store &store, const WorldShard &shard, Entity row) {
			if (!HasRow(store, row)) return false;
			Entity top = row;
			bool played = false;
			for (Entity at = row; at != NULL_ENTITY; at = store.ParentOf(at)) {
				if (!MayBeCommon(store, at) || IsHeldForSpawn(store, at)) return false;
				played = played || IsPlayer(store, at);
				top = at;
			}
			if (!store.Has<ServiceComponent>(top)) return false;
			return shard.IsHome() || (played && !store.Has<ShardGhost>(row));
		}

		uint64_t PrintOf(const ecs::Store &store, Entity row) {
			uint64_t print = PrintOfRows(store, {row});
			core::ByteWriter writer;
			if (const auto *placed = store.Get<Transform>(row))
				writer.WriteRaw(&placed->Frame, sizeof(placed->Frame));
			if (const auto *motion = store.Get<Motion>(row)) {
				writer.WriteRaw(&motion->Linear, sizeof(motion->Linear));
				writer.WriteRaw(&motion->Angular, sizeof(motion->Angular));
			}
			if (const auto *ghost = store.Get<ShardGhost>(row)) writer.WriteUInt32(ghost->Owner + 1);
			for (const std::byte byte : writer.Bytes())
				print = (print ^ std::to_integer<uint64_t>(byte)) * 1'099'511'628'211ull;
			return print;
		}

		void Stamp(ShardCommons &commons, KnownRow &row) {
			commons.Changed.erase(row.Stamp);
			row.Stamp = ++commons.Stamp;
			commons.Changed.emplace(row.Stamp, row.Handle);
		}

		void Compare(const ecs::Store &store, ShardCommons &commons, uint32_t index) {
			const auto known = commons.Rows.find(index);
			if (known == commons.Rows.end()) return;
			const Entity row{known->second.Handle};
			if (!HasRow(store, row)) return;
			const uint64_t print = PrintOf(store, row);
			if (std::exchange(known->second.Print, print) != print) Stamp(commons, known->second);
		}

		void Learn(const ecs::Store &store, ShardCommons &commons, Entity row) {
			const auto [known, isNew] = commons.Rows.try_emplace(IndexOf(row));
			if (!isNew && known->second.Handle == row.Id) return Compare(store, commons, IndexOf(row));
			known->second.Handle = row.Id;
			known->second.Print = PrintOf(store, row);
			Stamp(commons, known->second);
			if (!isNew) return;
			commons.Order.push_back(IndexOf(row));
			if (store.Has<Motion>(row)) commons.Movers.push_back(IndexOf(row));
			for (const ecs::ComponentId id : store.ComponentsOf(row)) {
				if (!IsCopiedComponent(id.Index) || id == ecs::Components::Of<Transform>() ||
					id == ecs::Components::Of<Motion>())
					continue;
				const auto [column, first] = commons.Columns.try_emplace(id.Index);
				if (first) column->second.Seen = store.ComponentMutationVersion(id);
				column->second.Rows.push_back(IndexOf(row));
			}
		}

		void ForgetPassing(ecs::Store &store, uint64_t handle) {
			const auto *players = store.Resource<ShardPlayers>();
			if (players == nullptr || !std::ranges::binary_search(players->Passing, handle)) return;
			std::erase(store.ResourceMutable<ShardPlayers>()->Passing, handle);
		}

		// Rows that are not to be told about any more.
		void Unlearn(ecs::Store &store, const WorldShard &shard, ShardCommons &commons) {
			std::vector<std::pair<uint64_t, uint32_t>> gone;
			for (const auto &[index, row] : commons.Rows)
				if (!Tells(store, shard, Entity{row.Handle})) gone.emplace_back(row.Handle, index);
			std::sort(gone.begin(), gone.end());
			for (const auto &[handle, index] : gone) {
				commons.Changed.erase(commons.Rows.at(index).Stamp);
				commons.Rows.erase(index);
				if (commons.Left.contains(handle)) continue;
				ForgetPassing(store, handle);
				commons.Removed.emplace(++commons.Stamp, handle);
			}
			while (commons.Removed.size() > KEPT_REMOVALS) {
				commons.Pruned = commons.Removed.begin()->first;
				commons.Removed.erase(commons.Removed.begin());
			}
		}

		// Moves a list on by at most `most` rows, and drops those nobody is told about.
		void Turn(const ecs::Store &store, ShardCommons &commons, size_t most) {
			for (size_t looked = 0; looked < std::min(most, commons.Order.size()); looked++) {
				if (commons.Turn >= commons.Order.size()) {
					commons.Turn = 0;
					std::erase_if(commons.Order, [&](uint32_t index) {
						return !commons.Rows.contains(index);
					});
					if (commons.Order.empty()) return;
				}
				Compare(store, commons, commons.Order[commons.Turn++]);
			}
		}

		void ReadAttributes(const ecs::Store &store, ShardCommons &commons) {
			const auto *table = store.Resource<ecs::AttributeTable>();
			if (table == nullptr) return;
			std::vector<uint32_t> changed;
			// Another table than last time says nothing of what changed, and its rows are
			// found when their turn comes.
			if (commons.Journal == table->JournalId()) table->ChangedSince(commons.JournalAt, changed);
			commons.Journal = table->JournalId();
			commons.JournalAt = table->JournalCursor();
			for (const uint32_t index : changed)
				Compare(store, commons, index);
		}

		void ReadColumns(const ecs::Store &store, ShardCommons &commons) {
			size_t budget = common_limits::COMPARES;
			for (auto &[component, column] : commons.Columns) {
				const uint64_t now = store.ComponentMutationVersion(ecs::ComponentId{component});
				if (column.At == 0 && column.Seen == now) continue;
				if (budget == 0) return;
				if (column.At == 0) column.Reading = now;
				for (; column.At < column.Rows.size() && budget > 0; budget--)
					Compare(store, commons, column.Rows[column.At++]);
				if (column.At < column.Rows.size()) return;
				column.Seen = column.Reading;
				column.At = 0;
				std::erase_if(column.Rows, [&](uint32_t index) { return !commons.Rows.contains(index); });
			}
		}

		// Rows as `Store::Shelve` writes them, each by itself.
		bool WriteRows(const ecs::Store &store, const std::vector<Entity> &rows, core::ByteWriter &writer) {
			static const core::Name source{"script.LuaSourceContainer"};
			static const core::Name script{"Script"};
			static const ecs::Hierarchy BLANK{};
			ecs::Store scratch("shard-common");
			(void)scratch.SplitHandles(0);
			scratch.CreateAt(rows);
			for (const Entity row : rows) {
				const bool isScript = ecs::Classes::Describe(store.ClassOf(row)).Name == script;
				for (const ecs::ComponentId id : store.ComponentsOf(row))
					if (IsCopiedComponent(id.Index) &&
						!(isScript && ecs::Components::Describe(id).Name == source))
						scratch.SetComponent(row, id, store.GetComponent(row, id));
				scratch.Set(row, BLANK);
			}
			scratch.SetResource(ecs::SelectAttributes(store, rows));
			const BitNames names = NamesOfBits(scratch, rows, store);
			if (!scratch.Shelve(rows, writer)) return false;
			WriteBitNames(writer, names);
			return true;
		}

		// Everything of a batch is read into a world of its own before any of it is used.
		//
		// @param store Who numbers the bits.
		bool ReadRows(
			ecs::Store &store,
			std::span<const std::byte> bytes,
			const std::vector<Entity> &rows,
			ecs::Store &scratch
		) {
			(void)scratch.SplitHandles(0);
			scratch.CreateAt(rows);
			core::ByteReader reader(bytes);
			std::vector<Entity> roots;
			if (!scratch.Unshelve(reader, roots) || roots.size() != rows.size()) return false;
			const auto names = ReadBitNames(reader);
			if (!names || !names->Known || !reader.AtEnd()) return false;
			if (!std::ranges::all_of(
					rows,
					[&](Entity row) {
						return scratch.ClassOf(row).IsValid() && scratch.ParentOf(row) == NULL_ENTITY;
					}
				) ||
				!HasSoundBodies(scratch))
				return false;
			NumberBits(scratch, rows, *names, store);
			return true;
		}

		enum class Placed : uint8_t { Done, Refused, NoParent };

		Placed PlaceRow(ecs::Store &store, const CommonRow &common, uint32_t from, ecs::Store &scratch) {
			const Entity row = common.Row;
			const bool isService = scratch.Has<ServiceComponent>(row);
			const bool isPlayer = scratch.IsA(row, PlayerClass());
			// A shard other than the home one speaks for its players alone.
			if (from != 0 && (isService || !(isPlayer || IsUnderPlayers(store, common.Parent))))
				return Placed::Refused;
			const bool here = HasRow(store, row);
			if (here) {
				const auto *ghost = store.Get<ShardGhost>(row);
				if (store.ClassOf(row) != scratch.ClassOf(row)) return Placed::Refused;
				if (isService != store.Has<ServiceComponent>(row)) return Placed::Refused;
				// It came to this shard a moment ago, and the home shard has yet to hear.
				if (!isService && ghost == nullptr) return Placed::Done;
				if (ghost != nullptr && ghost->Common == 0) return Placed::Refused;
			}
			const Entity parent = isPlayer ? PlayersOf(store) : common.Parent;
			if (parent != NULL_ENTITY && !HasRow(store, parent)) return Placed::NoParent;

			// What the next player gets is counted by each shard for itself.
			const auto *settings = store.Get<PlayersServiceComponent>(row);
			const int64_t next = settings == nullptr ? 0 : settings->NextUserId;
			if (here) {
				WriteOverRow(store, row, scratch);
				TakeAttributes(store, {row}, scratch);
			} else {
				// A service is in every shard from the start, or under one that made it since.
				ExpectInstances(store, {row});
				core::ByteWriter writer;
				if (!scratch.Shelve({&row, 1}, writer)) {
					ForgetInstances(store, {row});
					return Placed::Refused;
				}
				core::ByteReader reader(writer.Bytes());
				std::vector<Entity> roots;
				if (!store.Unshelve(reader, roots)) {
					ForgetInstances(store, {row});
					return Placed::Refused;
				}
			}
			if (settings != nullptr)
				if (auto *kept = store.GetMutable<PlayersServiceComponent>(row)) kept->NextUserId = next;
			if (!isService) {
				const ShardGhost ghost{common.Owner, 1};
				if (const auto *held = store.Get<ShardGhost>(row); held == nullptr || !(*held == ghost))
					store.Set(row, ghost);
				// Never a script's owner, or what it listens to would be silent.
				if (store.Has<Transform>(row) && !store.Has<Suspended>(row)) store.Set(row, Suspended{});
			}
			if (store.ParentOf(row) != parent && !store.SetParent(row, parent)) return Placed::Refused;
			return Placed::Done;
		}
	}

	void EachCommon(const ecs::Store &store, const std::function<void(Entity)> &body) {
		std::vector<Entity> services;
		store.EachRoot([&](Entity root) {
			if (store.Has<ServiceComponent>(root)) services.push_back(root);
		});
		std::ranges::sort(services, {}, &Entity::Id);
		for (const Entity service : services)
			Visit(store, service, body);
	}

	void MarkCommons(ecs::Store &store) {
		std::vector<Entity> rows;
		EachCommon(store, [&](Entity row) {
			if (!store.Has<ServiceComponent>(row)) rows.push_back(row);
		});
		for (const Entity row : rows) {
			store.Set(row, ShardGhost{0, 1});
			// It stands still before the home shard says the first word.
			if (store.Has<Transform>(row) && !store.Has<Suspended>(row)) store.Set(row, Suspended{});
		}
	}

	bool IsHomeService(const ecs::Store &store, Entity instance) {
		const auto *shard = store.Resource<WorldShard>();
		return shard != nullptr && !shard->IsHome() && store.Has<ServiceComponent>(instance);
	}

	bool WasPlaying(const ecs::Store &store, Entity player) {
		const auto *players = store.Resource<ShardPlayers>();
		return players != nullptr && std::ranges::binary_search(players->Passing, player.Id);
	}

	void HoldForSpawn(ecs::Store &store, Entity player) {
		std::vector<uint64_t> &held = PlayersIn(store).Held;
		std::erase_if(held, [&](uint64_t handle) { return !store.Alive(Entity{handle}); });
		if (IsPlayer(store, player) && !IsHeldForSpawn(store, player)) held.push_back(player.Id);
	}

	bool IsHeldForSpawn(const ecs::Store &store, Entity player) {
		const auto *players = store.Resource<ShardPlayers>();
		return players != nullptr && std::ranges::find(players->Held, player.Id) != players->Held.end();
	}

	void ReleaseHeld(ecs::Store &store, Entity player) {
		if (!IsHeldForSpawn(store, player)) return;
		const Entity players = store.ParentOf(player);
		// Put in again, so whoever listens hears of a player who joins now.
		(void)store.SetParent(player, NULL_ENTITY);
		std::erase(PlayersIn(store).Held, player.Id);
		(void)store.SetParent(player, players);
	}

	bool IsHandingOver(const ecs::Store &store) {
		const auto *players = store.Resource<ShardPlayers>();
		return players != nullptr && players->HandingOver != 0;
	}

	HandingOver::HandingOver(ecs::Store &store) : World(store) {
		PlayersIn(World).HandingOver++;
	}

	HandingOver::~HandingOver() {
		PlayersIn(World).HandingOver--;
	}

	void NotePassing(ecs::Store &store, std::span<const Entity> roots, bool leaving) {
		for (const Entity root : roots) {
			if (!IsPlayer(store, root)) continue;
			std::vector<uint64_t> &passing = PlayersIn(store).Passing;
			if (const auto at = std::ranges::lower_bound(passing, root.Id);
				at == passing.end() || *at != root.Id)
				passing.insert(at, root.Id);
			if (!leaving || store.Has<ShardGhost>(root) || !store.HasResource<ShardCommons>()) continue;
			auto &left = store.ResourceMutable<ShardCommons>()->Left;
			left.insert(root.Id);
			store.EachDescendant(root, [&](Entity below) { left.insert(below.Id); });
		}
	}

	bool CopyPlayer(const ecs::Store &store, Entity root, uint32_t owner, KeptPlayer &out) {
		if (!IsPlayer(store, root)) return false;
		out = {};
		std::vector<Entity> rows;
		// One that cannot be written is told of by its new shard, as all of it was before.
		const auto write = [&] {
			core::ByteWriter writer;
			if (WriteRows(store, rows, writer)) {
				for (const Entity row : rows)
					out.Rows.push_back({row, store.ParentOf(row), owner});
				out.Batches.push_back(writer.TakeBytes());
			}
			rows.clear();
		};
		Visit(store, root, [&](Entity row) {
			rows.push_back(row);
			if (rows.size() == common_limits::ROWS) write();
		});
		if (!rows.empty()) write();
		return !out.Rows.empty();
	}

	void LeavePlayer(ecs::Store &store, const KeptPlayer &copy) {
		std::span<const CommonRow> left = copy.Rows;
		for (const std::vector<std::byte> &bytes : copy.Batches) {
			const auto some = left.first(std::min(left.size(), common_limits::ROWS));
			left = left.subspan(some.size());
			std::vector<Entity> rows;
			for (const CommonRow &row : some)
				rows.push_back(row.Row);
			ecs::Store scratch("shard-common");
			if (!ReadRows(store, bytes, rows, scratch)) return;
			// As if the home shard had told of them, which it does next.
			for (const CommonRow &row : some)
				(void)PlaceRow(store, row, 0, scratch);
		}
	}

	void TrackCommons(ecs::Store &store) {
		const auto *open = store.Resource<WorldShard>();
		if (open == nullptr) return;
		ENGINE_PROFILE_CAT("scene.TrackCommons", core::ProfileCategory::ECS);
		if (!store.HasResource<ShardCommons>()) store.SetResource(ShardCommons{});
		ShardCommons commons = std::move(*store.ResourceMutable<ShardCommons>());
		if (!commons.Open) {
			commons.Open = true;
			// Zero is what somebody who has heard nothing says.
			commons.Stamp = 1;
			store.ObserveTree(&TREE_READER);
			EachCommon(store, [&](Entity row) {
				if (Tells(store, *open, row)) Learn(store, commons, row);
			});
			ReadAttributes(store, commons);
		} else {
			std::vector<ecs::TreeChange> changes;
			store.TakeTreeChanges(changes, &TREE_READER);
			bool gone = false;
			for (const ecs::TreeChange &change : changes) {
				if (Tells(store, *open, change.Instance))
					Visit(store, change.Instance, [&](Entity row) { Learn(store, commons, row); });
				else
					gone = gone || commons.Rows.contains(IndexOf(change.Instance));
			}
			if (gone) Unlearn(store, *open, commons);
			for (const uint32_t index : std::exchange(commons.Again, {}))
				Compare(store, commons, index);
			ReadAttributes(store, commons);
			ReadColumns(store, commons);
			for (size_t at = 0; at < std::min(MOVERS, commons.Movers.size()); at++)
				Compare(store, commons, commons.Movers[at]);
			std::erase_if(commons.Movers, [&](uint32_t index) { return !commons.Rows.contains(index); });
			Turn(store, commons, TURNS);
		}
		commons.Left.clear();
		core::Metrics::SetGauge("shard.commons.rows", static_cast<double>(commons.Rows.size()));
		*store.ResourceMutable<ShardCommons>() = std::move(commons);
	}

	void BeginCommons(const ecs::Store &store, CommonReader &reader) {
		reader = {};
		const auto *commons = store.Resource<ShardCommons>();
		if (commons == nullptr) return;
		reader.Through = commons->Stamp;
		EachCommon(store, [&](Entity row) {
			if (commons->Rows.contains(IndexOf(row))) reader.Backlog.push_back(row.Id);
		});
	}

	void ServeCommons(
		const ecs::Store &store,
		const WorldShard &shard,
		uint32_t other,
		CommonReader &reader,
		size_t &room,
		core::ByteWriter &writer
	) {
		static const ShardCommons NOTHING;
		const auto *held = store.Resource<ShardCommons>();
		const ShardCommons &commons = held == nullptr ? NOTHING : *held;
		const bool lost = reader.Through < commons.Pruned;
		if (lost) BeginCommons(store, reader);

		constexpr size_t MOST = common_limits::ROWS * common_limits::BATCHES;
		// Each with the stamp to go on from when it does not fit.
		struct Next {
			Entity Row;
			uint64_t Before;
			size_t Sent;
		};
		std::vector<Next> rows;
		std::vector<std::pair<uint64_t, uint64_t>> removed;
		const auto take = [&](uint64_t handle, uint64_t before, size_t sent) {
			const Entity row{handle};
			const auto known = commons.Rows.find(IndexOf(row));
			if (known == commons.Rows.end() || known->second.Handle != handle || !HasRow(store, row)) return;
			// It knows its own best.
			if (const auto *ghost = store.Get<ShardGhost>(row); ghost != nullptr && ghost->Owner == other)
				return;
			rows.push_back({row, before, sent});
		};
		size_t sent = reader.Sent;
		uint64_t through = reader.Through;
		for (; sent < reader.Backlog.size() && rows.size() < MOST; sent++)
			take(reader.Backlog[sent], through, sent);
		if (sent == reader.Backlog.size()) {
			auto change = commons.Changed.upper_bound(through);
			auto removal = commons.Removed.upper_bound(through);
			while (rows.size() < MOST && removed.size() < common_limits::REMOVED) {
				const bool more = change != commons.Changed.end();
				const bool less = removal != commons.Removed.end();
				if (!more && !less) break;
				if (!less || (more && change->first < removal->first)) {
					take(change->second, through, sent);
					through = change->first;
					++change;
				} else {
					// It was taken away and came back.
					if (const auto known = commons.Rows.find(IndexOf(Entity{removal->second}));
						known == commons.Rows.end() || known->second.Handle != removal->second)
						removed.emplace_back(removal->first, removal->second);
					through = removal->first;
					++removal;
				}
			}
		}

		core::ByteWriter batches;
		uint32_t written = 0;
		size_t at = 0;
		const size_t whole = room - std::min<size_t>(room, removed.size() * sizeof(uint64_t));
		size_t left = whole;
		size_t size = common_limits::ROWS;
		while (at < rows.size() && written < common_limits::BATCHES) {
			const size_t count = std::min(size, rows.size() - at);
			std::vector<Entity> some;
			for (size_t index = 0; index < count; index++)
				some.push_back(rows[at + index].Row);
			core::ByteWriter bytes;
			constexpr size_t ROW_BYTES = 2 * sizeof(uint64_t) + sizeof(uint32_t);
			const bool good = WriteRows(store, some, bytes);
			const size_t used = bytes.Size() + 8 + count * ROW_BYTES;
			if (!good || bytes.Size() > common_limits::BYTES || used > left) {
				if (count > 1) {
					size = count / 2;
					continue;
				}
				// It fits in no answer.
				if (!good || bytes.Size() > common_limits::BYTES || (written == 0 && removed.empty())) {
					core::Metrics::Count("shard.commons.refused", 1.0);
					ENGINE_WARN_EVERY(
						30.0,
						"'{}' is too large for the other shards to be told of what it is now",
						store.InstanceNameOf(some.front()).Text()
					);
					at++;
					continue;
				}
				break;
			}
			batches.WriteUInt32(static_cast<uint32_t>(count));
			for (const Entity row : some) {
				const auto *ghost = store.Get<ShardGhost>(row);
				batches.WriteUInt64(row.Id);
				batches.WriteUInt64(store.ParentOf(row).Id);
				batches.WriteUInt32(ghost == nullptr ? shard.Shard : ghost->Owner);
			}
			batches.WriteUInt32(static_cast<uint32_t>(bytes.Size()));
			batches.WriteRaw(bytes.Bytes().data(), bytes.Size());
			left -= used;
			at += count;
			written++;
		}
		if (at < rows.size()) {
			sent = rows[at].Sent;
			through = rows[at].Before;
			std::erase_if(removed, [&](const auto &entry) { return entry.first > through; });
		}
		reader.Sent = sent;
		reader.Through = through;
		const bool settles = !reader.Settled && sent == reader.Backlog.size();
		if (settles) {
			reader.Settled = true;
			reader.Backlog = {};
			reader.Sent = 0;
		}

		writer.WriteUInt8((settles ? 1 : 0) | (lost ? 2 : 0));
		writer.WriteUInt32(static_cast<uint32_t>(removed.size()));
		for (const auto &entry : removed)
			writer.WriteUInt64(entry.second);
		writer.WriteUInt32(written);
		writer.WriteRaw(batches.Bytes().data(), batches.Size());
		room = left;
		core::Metrics::Count("shard.commons.sent", static_cast<double>(at));
	}

	std::optional<CommonAnswer> ReadCommons(core::ByteReader &reader, std::span<const std::byte> payload) {
		CommonAnswer answer;
		const uint8_t flags = reader.ReadUInt8();
		answer.Settles = (flags & 1) != 0;
		answer.Begins = (flags & 2) != 0;
		const uint32_t removed = reader.ReadUInt32();
		if (reader.Failed() || flags > 3 || removed > common_limits::REMOVED ||
			removed > reader.Remaining() / sizeof(uint64_t))
			return std::nullopt;
		for (uint32_t index = 0; index < removed; index++)
			answer.Removed.push_back(Entity{reader.ReadUInt64()});
		const uint32_t batches = reader.ReadUInt32();
		if (reader.Failed() || batches > common_limits::BATCHES) return std::nullopt;
		for (uint32_t index = 0; index < batches; index++) {
			CommonBatch batch;
			const uint32_t rows = reader.ReadUInt32();
			if (reader.Failed() || rows == 0 || rows > common_limits::ROWS) return std::nullopt;
			std::unordered_set<uint32_t> once;
			for (uint32_t at = 0; at < rows; at++) {
				CommonRow row;
				row.Row = Entity{reader.ReadUInt64()};
				row.Parent = Entity{reader.ReadUInt64()};
				row.Owner = reader.ReadUInt32();
				if (reader.Failed() || row.Row == NULL_ENTITY || ecs::Store::IsPredicted(row.Row) ||
					!once.insert(IndexOf(row.Row)).second)
					return std::nullopt;
				batch.Rows.push_back(row);
			}
			const uint32_t bytes = reader.ReadUInt32();
			if (reader.Failed() || bytes > common_limits::BYTES || bytes > reader.Remaining())
				return std::nullopt;
			batch.Bytes = payload.subspan(reader.Position(), bytes);
			(void)reader.Skip(bytes);
			answer.Batches.push_back(std::move(batch));
		}
		return reader.Failed() ? std::nullopt : std::optional(std::move(answer));
	}

	bool IsCommonCopy(const ecs::Store &store, Entity row) {
		const auto *ghost = store.Get<ShardGhost>(row);
		return ghost != nullptr && ghost->Common != 0;
	}

	bool HearsCommonFrom(const ecs::Store &store, const WorldShard &shard, Entity row, uint32_t from) {
		return IsCommonCopy(store, row) &&
			   (shard.IsHome() ? store.Get<ShardGhost>(row)->Owner == from : from == 0);
	}

	bool ApplyCommons(
		ecs::Store &store,
		const WorldShard &shard,
		uint32_t from,
		const CommonAnswer &answer,
		std::vector<uint64_t> &named
	) {
		ENGINE_PROFILE_CAT("scene.ApplyCommons", core::ProfileCategory::ECS);
		for (const Entity row : answer.Removed) {
			if (!HearsCommonFrom(store, shard, row, from)) continue;
			ForgetPassing(store, row.Id);
			DropCopy(store, row);
		}
		bool whole = true;
		std::vector<uint32_t> again;
		for (const CommonBatch &batch : answer.Batches) {
			std::vector<Entity> rows;
			for (const CommonRow &row : batch.Rows)
				rows.push_back(row.Row);
			ecs::Store scratch("shard-common");
			if (!ReadRows(store, batch.Bytes, rows, scratch)) {
				core::Metrics::Count("shard.commons.invalid", 1.0);
				ENGINE_WARN_EVERY(
					10.0, "shard: '{}' sent rows that cannot be read", shard.Table.NameOf(from).Text()
				);
				whole = false;
				continue;
			}
			for (const CommonRow &row : batch.Rows) {
				if (row.Owner == shard.Shard) continue;
				if (row.Owner >= shard.Table.ShardCount() || (from != 0 && row.Owner != from)) {
					core::Metrics::Count("shard.commons.invalid", 1.0);
					continue;
				}
				named.push_back(row.Row.Id);
				switch (PlaceRow(store, row, from, scratch)) {
				case Placed::Done:
					again.push_back(IndexOf(row.Row));
					break;
				case Placed::NoParent:
					whole = false;
					break;
				case Placed::Refused:
					core::Metrics::Count("shard.commons.invalid", 1.0);
					ENGINE_WARN_EVERY(
						10.0, "shard: a row from '{}' was refused", shard.Table.NameOf(from).Text()
					);
					break;
				}
			}
		}
		if (auto *commons = store.ResourceMutable<ShardCommons>())
			commons->Again.insert(commons->Again.end(), again.begin(), again.end());
		return whole;
	}

	void RegisterShardCommonComponents() {
		ecs::Components::Register<ShardCommons>(
			"scene.ShardCommons",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<ShardCommons *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
		ecs::Components::Register<ShardPlayers>(
			"scene.ShardPlayers",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				const auto *rows = static_cast<const ShardPlayers *>(source);
				for (size_t row = 0; row < count; row++) {
					writer.WriteUInt32(static_cast<uint32_t>(rows[row].Passing.size()));
					for (const uint64_t handle : rows[row].Passing)
						writer.WriteUInt64(handle);
				}
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *rows = static_cast<ShardPlayers *>(destination);
				for (size_t row = 0; row < count; row++) {
					rows[row] = {};
					const uint32_t players = reader.ReadUInt32();
					if (reader.Failed() || players > reader.Remaining() / sizeof(uint64_t)) {
						reader.Fail();
						return;
					}
					for (uint32_t at = 0; at < players; at++)
						rows[row].Passing.push_back(reader.ReadUInt64());
					std::ranges::sort(rows[row].Passing);
				}
			}
		);
	}
}

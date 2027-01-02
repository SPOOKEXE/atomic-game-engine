#include "CommonRows.hpp"
#include "ShardSets.hpp"
#include "ShardTables.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/world/CellDemand.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/TickExchange.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace engine::scene {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		namespace limits = shard_ghost_limits;

		constexpr std::string_view CHANNEL = "scene.ghosts";
		constexpr uint8_t GHOST_VERSION = 3;
		// Ticks between two looks at what is within the margin, and before a subtree that
		// was sent is compared with what it has become.
		constexpr uint64_t LOOK_TICKS = 4;
		// Subtrees that are made ready to be copied together.
		constexpr size_t COPIED_AT_ONCE = 256;
		constexpr uint64_t COMPARE_TICKS = 15;
		// The same for a character that is past the margin, and between two of its poses.
		constexpr uint64_t FAR_COMPARE_TICKS = 60;
		constexpr uint64_t FAR_POSE_TICKS = 15;
		// Subtrees compared in one tick for each neighbour.
		constexpr size_t COMPARES = 64;
		constexpr uint32_t LEFT_ANSWERS = 60;

		// How far an answer has got, so both ends know when one was missed.
		struct Mark {
			// The handle block of the run that answers. No two runs have the same.
			uint32_t Run = 0;
			uint64_t Sequence = 0;
			bool operator==(const Mark &) const = default;
		};

		struct SentPose {
			Entity Row;
			Transform Placed;
			Motion Moving;
			bool Moves = false;
		};

		// One subtree a neighbour has of this shard.
		struct SentTree {
			uint64_t Print = 0;
			uint64_t ComparedAt = 0;
			std::vector<SentPose> Poses;
			std::vector<Entity> Humanoids;
			// Too large to copy. The other side has nothing of it.
			bool Refused = false;
		};

		// What this shard has told one neighbour.
		struct Reader {
			Mark At;
			bool Settled = false;
			uint64_t LookedAt = 0;
			uint64_t Taken = 0;
			// By how far it is from the border, then by handle.
			std::vector<std::pair<uint32_t, uint64_t>> Near;
			// The next change of a character's state to look at.
			uint64_t States = 0;
			std::unordered_map<uint64_t, SentTree> Sent;
			size_t Cursor = 0;
			std::vector<world::InterestSource> Visitors;
			uint64_t VisitedAt = 0;
			CommonReader Commons;
		};

		// What this shard was told by one neighbour.
		struct Source {
			Mark At;
			// Ghosts from before it began again, until it names them.
			std::unordered_set<uint64_t> Stale;
			// Ghosts this shard left itself when it gave the real one away, and how many
			// answers there may be before one shows it.
			std::map<uint64_t, uint32_t> Left;
			// It was told all of it once.
			bool Whole = false;
			// A copy was refused since it began.
			bool Refused = false;
			// The same for the rows all shards have, dropped once every shard has named its own.
			std::unordered_set<uint64_t> StaleCommons;
			bool CommonsSettled = false;
		};

		// Resource, by shard on both sides. Never saved.
		struct ShardNeighbours {
			std::map<uint32_t, Reader> Readers;
			std::map<uint32_t, Source> Sources;
			uint64_t Joints = 0;
		};

		template <class T> void WriteOne(core::ByteWriter &writer, const T &value) {
			writer.WriteRaw(&value, sizeof(T));
		}
		template <class T> T ReadOne(core::ByteReader &reader) {
			T value{};
			(void)reader.ReadRaw(&value, sizeof(T));
			return value;
		}

		float MarginOf(const StreamingSettings &settings) {
			return std::max(settings.StreamingRange, settings.LeaveRange);
		}

		// Every shard and the home shard tell each other what all of them have.
		bool Speak(
			const WorldShard &shard,
			uint32_t left,
			uint32_t right,
			const world::CellSpace &space,
			float margin
		) {
			return left != right &&
				   (left == 0 || right == 0 || shard.Table.AreNear(left, right, space, margin));
		}

		// The answers every tick may hold, so one shard's share is known to all of them.
		size_t ShareOf(const WorldShard &shard, const world::CellSpace &space, float margin) {
			size_t pairs = 0;
			for (uint32_t left = 0; left < shard.Table.ShardCount(); left++)
				for (uint32_t right = 0; right < shard.Table.ShardCount(); right++)
					if (Speak(shard, left, right, space, margin)) pairs++;
			return limits::TICK_BYTES / std::max<size_t>(pairs, 1);
		}

		// What a copy is made of. What the engine writes each tick goes as a pose, and what
		// says how the owner runs it means nothing elsewhere.
		bool IsCopied(ecs::ComponentId id) {
			static const std::array LEFT{
				ecs::Components::Of<ecs::DirtyBits>(),
				ecs::Components::Of<ecs::Hierarchy>(),
				ecs::Components::Of<Suspended>(),
				ecs::Components::Of<AwaitsGround>(),
				ecs::Components::Of<ShardGhost>(),
				ecs::Components::Of<ShardPassenger>()
			};
			return std::find(LEFT.begin(), LEFT.end(), id) == LEFT.end() &&
				   ecs::Components::Describe(id).Serialisable;
		}
		bool IsPose(ecs::ComponentId id) {
			return id == ecs::Components::Of<Transform>() || id == ecs::Components::Of<Motion>();
		}
		// A server script is nobody's business but its shard's.
		bool IsScriptCode(const ecs::Store &store, Entity row, ecs::ComponentId id) {
			static const core::Name source{"script.LuaSourceContainer"};
			static const core::Name script{"Script"};
			return ecs::Components::Describe(id).Name == source && store.ClassOf(row).IsValid() &&
				   ecs::Classes::Describe(store.ClassOf(row)).Name == script;
		}

		std::vector<Entity> TreeOf(const ecs::Store &store, Entity root) {
			std::vector<Entity> rows{root};
			store.EachDescendant(root, [&](Entity below) { rows.push_back(below); });
			return rows;
		}

		// FNV-1a over everything a copy would hold but the poses.
		uint64_t PrintOf(const ecs::Store &store, const std::vector<Entity> &rows) {
			uint64_t print = 14'695'981'039'346'656'037ull;
			const auto add = [&print](std::span<const std::byte> bytes) {
				for (const std::byte byte : bytes)
					print = (print ^ std::to_integer<uint64_t>(byte)) * 1'099'511'628'211ull;
			};
			core::ByteWriter writer;
			for (const Entity row : rows) {
				writer.Clear();
				writer.WriteUInt64(row.Id);
				writer.WriteUInt64(store.ParentOf(row).Id);
				writer.WriteUInt8(store.Has<Simulated>(row) ? 1 : 0);
				for (const ecs::ComponentId id : store.ComponentsOf(row)) {
					if (!IsCopied(id) || IsPose(id)) continue;
					writer.WriteUInt32(id.Index);
					const ecs::TypeDescriptor &type = ecs::Components::Describe(id);
					if (type.Size > 0) type.Write(writer, store.GetComponent(row, id), 1);
				}
				add(writer.Bytes());
			}
			writer.Clear();
			const ecs::AttributeTable attributes = ecs::SelectAttributes(store, rows);
			ecs::Components::Describe(ecs::Components::Of<ecs::AttributeTable>())
				.Write(writer, &attributes, 1);
			add(writer.Bytes());
			return print;
		}

		bool MayBeCopied(const std::vector<Entity> &rows) {
			return std::none_of(rows.begin(), rows.end(), [](Entity row) {
				return row == NULL_ENTITY || ecs::Store::IsPredicted(row);
			});
		}

		// A world copies are written from or read into, with the handles of all of them. They are
		// made in one go, because `CreateAt` walks over every handle below the ones it makes.
		class CopyScratch {
		  public:
			explicit CopyScratch(const std::vector<Entity> &rows) {
				(void)World.SplitHandles(0);
				Expect(rows);
			}
			void Expect(const std::vector<Entity> &rows) {
				World.CreateAt(rows);
			}
			ecs::Store World{"shard-ghost"};
		};

		// A subtree as `Store::Shelve` writes one, with the real one left where it is.
		//
		// @param scratch Expects these rows, and forgets them again.
		bool CopyTree(
			const ecs::Store &store,
			const std::vector<Entity> &rows,
			ecs::Store &scratch,
			core::ByteWriter &writer
		) {
			static const ecs::Hierarchy BLANK{};
			for (const Entity row : rows) {
				for (const ecs::ComponentId id : store.ComponentsOf(row))
					if (IsCopied(id) && !IsScriptCode(store, row, id))
						scratch.SetComponent(row, id, store.GetComponent(row, id));
				if (store.Has<Simulated>(row)) scratch.Set(row, Simulated{});
				scratch.Set(row, BLANK);
			}
			// Children in their order, as `rows` has parents ahead of them.
			for (size_t at = 1; at < rows.size(); at++)
				if (!scratch.SetParent(rows[at], store.ParentOf(rows[at]))) return false;
			scratch.SetResource(ecs::SelectAttributes(store, rows));
			const BitNames names = NamesOfBits(scratch, rows, store);
			if (!scratch.Shelve({rows.data(), 1}, writer)) return false;
			WriteBitNames(writer, names);
			return true;
		}

		// Reads a copy into another world, so what is wrong with it shows there.
		//
		// @param store   Who numbers the bits.
		// @param scratch Expects these rows, and may have other copies in it.
		bool ReadTree(
			ecs::Store &store,
			std::span<const std::byte> bytes,
			ecs::Store &scratch,
			const std::vector<Entity> &rows
		) {
			if (!MayBeCopied(rows)) return false;
			core::ByteReader reader(bytes);
			std::vector<Entity> roots;
			if (!scratch.Unshelve(reader, roots) || roots.size() != 1 || roots.front() != rows.front())
				return false;
			const auto names = ReadBitNames(reader);
			if (!names || !names->Known || !reader.AtEnd()) return false;
			// Nothing but these, or a row of the next copy would come in with this one.
			std::vector<Entity> named = rows, came = TreeOf(scratch, rows.front());
			std::ranges::sort(named, {}, &Entity::Id);
			std::ranges::sort(came, {}, &Entity::Id);
			if (named != came || !HasSoundBodies(scratch, rows)) return false;
			NumberBits(scratch, rows, *names, store);
			return true;
		}

		bool SameValue(const ecs::TypeDescriptor &type, const void *left, const void *right) {
			if (type.Size == 0) return true;
			core::ByteWriter a, b;
			type.Write(a, left, 1);
			type.Write(b, right, 1);
			return std::ranges::equal(a.Bytes(), b.Bytes());
		}

		// Where a shard's own subtree is, and how far from another shard's cells.
		std::optional<float> DistanceTo(
			const ecs::Store &store,
			const world::CellSpace &space,
			const world::CellTable &table,
			uint32_t other,
			Entity root
		) {
			if (store.Has<ShardGhost>(root) || store.Has<OutsideWorld>(root)) return std::nullopt;
			// What the file has in no cell is in every shard already.
			if (ecs::Store::HandleBlockOf(root) == 0 && !store.Has<CellMember>(root)) return std::nullopt;
			const core::Vector3 at = StreamingPivotOf(store, root);
			if (!IsFiniteVector(at)) return std::nullopt;
			return table.DistanceTo(at, space, other);
		}

		// Past the range of any world, and small enough for a whole number.
		constexpr float FARTHEST = 1.0e9f;

		// Finds what is within the margin of a neighbour, nearest first, and for the home shard
		// every player's character.
		void Look(const ecs::Store &store, const WorldShard &shard, uint32_t other, Reader &reader) {
			ENGINE_PROFILE_CAT("scene.ShardGhosts.Look", core::ProfileCategory::ECS);
			ENGINE_DELTA("scene.shards.ghosts.look");
			const world::CellSpace space = StreamingSpaceOf(store);
			const float margin = MarginOf(StreamingSettingsOf(store));
			reader.Near.clear();
			if (shard.Table.AreNear(shard.Shard, other, space, margin))
				EachStreamedRoot(store, [&](Entity root) {
					const auto away = DistanceTo(store, space, shard.Table, other, root);
					if (away && *away <= margin)
						reader.Near.emplace_back(static_cast<uint32_t>(std::max(*away, 0.0f)), root.Id);
				});
			if (other == 0) {
				size_t far = 0;
				store.EachChild(PlayersOf(store), [&](Entity player) {
					const Entity root = StreamedRootOf(store, CharacterOf(store, player));
					if (root == NULL_ENTITY) return;
					const auto away = DistanceTo(store, space, shard.Table, other, root);
					if (!away || *away <= margin) return;
					reader.Near.emplace_back(static_cast<uint32_t>(std::min(*away, FARTHEST)), root.Id);
					far++;
				});
				core::Metrics::SetGauge("shard.ghosts.far_characters", static_cast<double>(far));
			}
			std::sort(reader.Near.begin(), reader.Near.end());
			// Two characters of one player can be in one subtree.
			reader.Near.erase(std::unique(reader.Near.begin(), reader.Near.end()), reader.Near.end());
			if (reader.Near.size() > limits::SUBTREES) {
				const size_t dropped = reader.Near.size() - limits::SUBTREES;
				core::Metrics::Count("shard.ghosts.dropped", static_cast<double>(dropped));
				ENGINE_WARN_EVERY(
					30.0,
					"shard: {} subtrees near a border are not shown past it, because there are too many",
					dropped
				);
				reader.Near.resize(limits::SUBTREES);
			}
		}

		void WriteVisitor(core::ByteWriter &writer, const world::InterestSource &source) {
			WriteOne(writer, source.Position);
			WriteOne(writer, source.HalfExtent);
			WriteOne(writer, source.Velocity);
			writer.WriteFloat(source.HorizonSeconds);
			writer.WriteFloat(source.EnterRange);
			writer.WriteFloat(source.LeaveRange);
		}
		constexpr size_t VISITOR_BYTES = 3 * sizeof(core::Vector3) + 3 * sizeof(float);

		std::optional<world::InterestSource> ReadVisitor(core::ByteReader &reader) {
			world::InterestSource source;
			source.Name = core::Name("shard.visitor");
			source.Kind = world::InterestKind::Character;
			source.Needs = world::CellNeed::Simulation;
			source.Position = ReadOne<core::Vector3>(reader);
			source.HalfExtent = ReadOne<core::Vector3>(reader);
			source.Velocity = ReadOne<core::Vector3>(reader);
			source.HorizonSeconds = reader.ReadFloat();
			source.EnterRange = reader.ReadFloat();
			source.LeaveRange = reader.ReadFloat();
			const bool good = !reader.Failed() && IsFiniteVector(source.Position) &&
							  IsFiniteVector(source.HalfExtent) && IsFiniteVector(source.Velocity) &&
							  source.HorizonSeconds >= 0.0f && source.HorizonSeconds <= 60.0f &&
							  source.EnterRange >= 0.0f && source.LeaveRange >= 0.0f &&
							  source.EnterRange <= world::cell_limits::RANGE &&
							  source.LeaveRange <= world::cell_limits::RANGE;
			return good ? std::optional(source) : std::nullopt;
		}

		void Collect(ecs::Store &store, std::vector<world::TickExchangeRequest> &out) {
			const auto *shard = store.Resource<WorldShard>();
			if (shard == nullptr) return;
			ENGINE_PROFILE_CAT("scene.ShardGhosts.Collect", core::ProfileCategory::ECS);
			ENGINE_DELTA("scene.shards.ghosts.collect");
			const StreamingSettings settings = StreamingSettingsOf(store);
			const world::CellSpace space = StreamingSpaceOf(store);
			const float margin = MarginOf(settings);
			std::vector<world::InterestSource> here;
			AppendSimulationInterest(store, settings, false, here);
			if (!store.HasResource<ShardNeighbours>()) store.SetResource(ShardNeighbours{});
			TrackCommons(store);
			shard = store.Resource<WorldShard>();
			const uint64_t tables = shard->IsHome() ? 0 : PrintOfHomeTables(WriteHomeTables(store));
			const auto &sources = store.Resource<ShardNeighbours>()->Sources;
			for (uint32_t other = 0; other < shard->Table.ShardCount(); other++) {
				if (!Speak(*shard, shard->Shard, other, space, margin)) continue;
				world::TickExchangeRequest request;
				request.Stamp.DestinationWorld = shard->Table.NameOf(other).Text();
				const auto known = sources.find(other);
				const Mark at = known == sources.end() ? Mark{} : known->second.At;
				std::vector<const world::InterestSource *> near;
				for (const world::InterestSource &source : here)
					if (near.size() < limits::VISITORS && IsFiniteVector(source.Position) &&
						shard->Table.DistanceTo(source.Position, space, other) <=
							std::max(source.LeaveRange, margin))
						near.push_back(&source);
				core::ByteWriter writer;
				writer.WriteUInt8(GHOST_VERSION);
				writer.WriteUInt32(at.Run);
				writer.WriteUInt64(at.Sequence);
				writer.WriteUInt64(other == 0 ? tables : 0);
				writer.WriteUInt32(static_cast<uint32_t>(near.size()));
				for (const world::InterestSource *source : near)
					WriteVisitor(writer, *source);
				request.Payload = writer.TakeBytes();
				out.push_back(std::move(request));
			}
		}

		std::vector<SentPose> PosesOf(const ecs::Store &store, const std::vector<Entity> &rows) {
			std::vector<SentPose> poses;
			for (const Entity row : rows) {
				const auto *placed = store.Get<Transform>(row);
				if (placed == nullptr) continue;
				SentPose pose{row, *placed, {}, false};
				if (const auto *motion = store.Get<Motion>(row)) {
					pose.Moving = *motion;
					pose.Moves = true;
				}
				poses.push_back(pose);
			}
			return poses;
		}

		bool SameFrame(const core::CFrame &left, const core::CFrame &right) {
			return left.Position == right.Position && left.QuaternionX == right.QuaternionX &&
				   left.QuaternionY == right.QuaternionY && left.QuaternionZ == right.QuaternionZ &&
				   left.QuaternionW == right.QuaternionW;
		}

		// Writes one pose when it is not the one that was sent last.
		bool WritePose(const ecs::Store &store, SentPose &sent, core::ByteWriter &writer) {
			const auto *placed = store.Get<Transform>(sent.Row);
			if (placed == nullptr) return false;
			const auto *motion = store.Get<Motion>(sent.Row);
			const bool same =
				SameFrame(placed->Frame, sent.Placed.Frame) && (motion != nullptr) == sent.Moves &&
				(motion == nullptr ||
				 (motion->Linear == sent.Moving.Linear && motion->Angular == sent.Moving.Angular));
			if (same) return false;
			sent.Placed = *placed;
			sent.Moves = motion != nullptr;
			if (motion != nullptr) sent.Moving = *motion;
			writer.WriteUInt64(sent.Row.Id);
			WriteOne(writer, placed->Frame);
			writer.WriteUInt8(sent.Moves ? 1 : 0);
			WriteOne(writer, sent.Moving.Linear);
			WriteOne(writer, sent.Moving.Angular);
			return true;
		}
		constexpr size_t POSE_BYTES = 8 + sizeof(core::CFrame) + 1 + 2 * sizeof(core::Vector3);

		// Which humanoids the reader has a copy of died since it was told last. The list of changes
		// says so for those whose body is gone by now too.
		std::vector<Entity> DiedSince(const ecs::Store &store, Reader &reader) {
			std::vector<Entity> died;
			const auto *events = store.Resource<CharacterStateEvents>();
			if (events == nullptr) return died;
			const uint64_t from = std::exchange(reader.States, events->NextSequence);
			std::unordered_set<uint64_t> dead;
			for (const CharacterStateEvent &event : events->Log)
				if (event.Sequence >= from && event.To == core::Name(DEAD_STATE))
					dead.insert(event.Humanoid.Id);
			if (dead.empty()) return died;
			for (const auto &[root, tree] : reader.Sent)
				for (const Entity humanoid : tree.Humanoids)
					if (dead.contains(humanoid.Id)) died.push_back(humanoid);
			std::ranges::sort(died, {}, &Entity::Id);
			return died;
		}

		world::TickExchangeStatus
		Serve(ecs::Store &store, const world::TickExchangeRequest &request, std::vector<std::byte> &payload) {
			using world::TickExchangeStatus;
			const auto *shard = store.Resource<WorldShard>();
			const auto other =
				shard == nullptr ? std::nullopt : shard->Table.ShardNamed(request.Stamp.SourceWorld);
			if (!other || *other == shard->Shard) return TickExchangeStatus::Refused;
			ENGINE_PROFILE_CAT("scene.ShardGhosts.Serve", core::ProfileCategory::ECS);
			ENGINE_DELTA("scene.shards.ghosts.serve");
			core::ByteReader asked(request.Payload);
			const uint8_t version = asked.ReadUInt8();
			const uint32_t run = asked.ReadUInt32();
			const Mark at{run, asked.ReadUInt64()};
			const uint64_t knows = asked.ReadUInt64();
			const uint32_t visitors = asked.ReadUInt32();
			if (asked.Failed() || version != GHOST_VERSION || visitors > limits::VISITORS ||
				asked.Remaining() != visitors * VISITOR_BYTES)
				return TickExchangeStatus::Refused;
			std::vector<world::InterestSource> looking;
			for (uint32_t index = 0; index < visitors; index++) {
				const auto source = ReadVisitor(asked);
				if (!source) return TickExchangeStatus::Refused;
				looking.push_back(*source);
			}

			if (!store.HasResource<ShardNeighbours>()) store.SetResource(ShardNeighbours{});
			Reader reader = std::move(store.ResourceMutable<ShardNeighbours>()->Readers[*other]);
			const uint64_t tick = store.Time().Tick;
			reader.Visitors = std::move(looking);
			reader.VisitedAt = tick;
			// It never had the last answer, or this shard began again.
			const bool begins = reader.At == Mark{} || !(reader.At == at);
			if (begins) {
				reader.Sent.clear();
				reader.Settled = false;
				reader.Cursor = 0;
				reader.LookedAt = 0;
				BeginCommons(store, reader.Commons);
			}
			const Mark before = reader.At;
			reader.At = {store.HandleBlock(), before.Sequence + 1};
			if (reader.LookedAt == 0 || tick - reader.LookedAt >= LOOK_TICKS ||
				reader.Taken != shard->Applied) {
				Look(store, *shard, *other, reader);
				reader.LookedAt = tick;
				reader.Taken = shard->Applied;
			}
			const world::CellSpace space = StreamingSpaceOf(store);
			size_t room = ShareOf(*shard, space, MarginOf(StreamingSettingsOf(store)));
			room -= std::min<size_t>(room, 1024);
			const auto spend = [&room](size_t bytes) {
				if (bytes > room) return false;
				room -= bytes;
				return true;
			};
			// It says which ones it has, so one that lost some is told again.
			std::vector<std::byte> tables;
			if (shard->IsHome()) tables = WriteHomeTables(store);
			if (tables.empty() || PrintOfHomeTables(tables) == knows) {
				tables.clear();
			} else if (!spend(tables.size())) {
				ENGINE_WARN_EVERY(
					30.0,
					"shard: there are too many surfaces and contact rules for the other shards to have them"
				);
				tables.clear();
			}
			// Half at most, and always the same, so what fits does not depend on the ghosts.
			core::ByteWriter commons;
			const bool speaks = shard->IsHome() || *other == 0;
			if (speaks) {
				size_t half = room / 2;
				const size_t offered = half;
				ServeCommons(store, *shard, *other, reader.Commons, half, commons);
				room -= offered - half;
			}

			const std::vector<Entity> died = DiedSince(store, reader);
			(void)spend(died.size() * sizeof(uint64_t));

			// What is gone from here or is too far by now, and what another shard has now.
			std::unordered_set<uint64_t> near;
			for (const auto &entry : reader.Near)
				near.insert(entry.second);
			std::vector<uint64_t> gone, passed;
			for (const auto &[root, tree] : reader.Sent) {
				const Entity row{root};
				if (near.contains(root) && store.Alive(row) && store.ClassOf(row).IsValid() &&
					!store.Has<ShardGhost>(row))
					continue;
				(store.Alive(row) && store.Has<ShardGhost>(row) ? passed : gone).push_back(root);
			}
			for (std::vector<uint64_t> *list : {&gone, &passed}) {
				std::sort(list->begin(), list->end());
				for (size_t index = 0; index < list->size(); index++)
					if (!spend(sizeof(uint64_t))) list->resize(index);
				for (const uint64_t root : *list)
					reader.Sent.erase(root);
			}

			const float margin = MarginOf(StreamingSettingsOf(store));
			const auto isFar = [margin](uint32_t away) { return static_cast<float>(away) > margin; };
			// What was changed otherwise than by moving, a few at a time.
			std::vector<uint64_t> again;
			for (size_t looked = 0; looked < std::min(COMPARES, reader.Near.size()); looked++) {
				reader.Cursor = (reader.Cursor + 1) % reader.Near.size();
				const auto [away, root] = reader.Near[reader.Cursor];
				const auto sent = reader.Sent.find(root);
				if (sent == reader.Sent.end() ||
					tick - sent->second.ComparedAt < (isFar(away) ? FAR_COMPARE_TICKS : COMPARE_TICKS))
					continue;
				sent->second.ComparedAt = tick;
				if (PrintOf(store, TreeOf(store, Entity{root})) != sent->second.Print) again.push_back(root);
			}

			core::ByteWriter poses;
			uint32_t posed = 0;
			for (const auto &entry : reader.Near) {
				const auto sent = reader.Sent.find(entry.second);
				if (sent == reader.Sent.end()) continue;
				// Something that never moves by itself is looked at when its turn comes.
				const bool full = sent->second.ComparedAt == tick;
				// By handle, so not all of them at once.
				if (isFar(entry.first) && !full && (tick + entry.second) % FAR_POSE_TICKS != 0) continue;
				for (SentPose &pose : sent->second.Poses) {
					if (!pose.Moves && !full) continue;
					if (posed == limits::POSES || room < POSE_BYTES) break;
					if (WritePose(store, pose, poses)) {
						posed++;
						(void)spend(POSE_BYTES);
					}
				}
			}

			core::ByteWriter copies;
			uint32_t copied = 0;
			bool all = true;
			CopyScratch scratch({});
			const auto copy = [&](uint64_t id, const std::vector<Entity> &rows) {
				const Entity root{id};
				SentTree tree;
				tree.ComparedAt = tick;
				core::ByteWriter bytes;
				const bool fits = rows.size() <= limits::INSTANCES &&
								  CopyTree(store, rows, scratch.World, bytes) &&
								  bytes.Size() <= limits::BYTES;
				if (!fits) {
					core::Metrics::Count("shard.ghosts.refused", 1.0);
					ENGINE_WARN_EVERY(
						30.0,
						"'{}' is too large to be shown past the border of its shard",
						store.InstanceNameOf(root).Text()
					);
					tree.Refused = true;
					tree.Print = PrintOf(store, rows);
					reader.Sent.insert_or_assign(id, std::move(tree));
					return;
				}
				if (!spend(bytes.Size() + (rows.size() + 2) * sizeof(uint64_t))) {
					all = false;
					return;
				}
				tree.Print = PrintOf(store, rows);
				tree.Poses = PosesOf(store, rows);
				for (const Entity row : rows)
					if (store.Has<Humanoid>(row)) tree.Humanoids.push_back(row);
				copies.WriteUInt64(store.ParentOf(root).Id);
				copies.WriteUInt32(static_cast<uint32_t>(rows.size()));
				for (const Entity row : rows)
					copies.WriteUInt64(row.Id);
				copies.WriteUInt32(static_cast<uint32_t>(bytes.Size()));
				copies.WriteRaw(bytes.Bytes().data(), bytes.Size());
				copied++;
				reader.Sent.insert_or_assign(id, std::move(tree));
			};
			std::vector<uint64_t> next;
			for (const auto &entry : reader.Near)
				if (!reader.Sent.contains(entry.second)) next.push_back(entry.second);
			next.insert(next.end(), again.begin(), again.end());
			for (size_t start = 0; all && start < next.size(); start += COPIED_AT_ONCE) {
				std::vector<std::pair<uint64_t, std::vector<Entity>>> trees;
				std::vector<Entity> expected;
				for (size_t index = start; index < std::min(start + COPIED_AT_ONCE, next.size()); index++) {
					const Entity root{next[index]};
					if (!store.Alive(root) || !store.ClassOf(root).IsValid() || store.Has<ShardGhost>(root))
						continue;
					trees.emplace_back(root.Id, TreeOf(store, root));
					const std::vector<Entity> &rows = trees.back().second;
					if (rows.size() <= limits::INSTANCES)
						expected.insert(expected.end(), rows.begin(), rows.end());
				}
				scratch.Expect(expected);
				for (const auto &[root, rows] : trees) {
					if (!all) break;
					copy(root, rows);
				}
			}
			// It has everything there was to have since it began.
			const bool settles = all && !reader.Settled;
			reader.Settled = reader.Settled || all;

			core::ByteWriter writer;
			writer.WriteUInt8(GHOST_VERSION);
			writer.WriteUInt8((begins ? 1 : 0) | (settles ? 2 : 0));
			writer.WriteUInt32(before.Run);
			writer.WriteUInt64(before.Sequence);
			writer.WriteUInt32(reader.At.Run);
			writer.WriteUInt64(reader.At.Sequence);
			writer.WriteUInt32(static_cast<uint32_t>(gone.size()));
			for (const uint64_t root : gone)
				writer.WriteUInt64(root);
			writer.WriteUInt32(static_cast<uint32_t>(passed.size()));
			for (const uint64_t root : passed)
				writer.WriteUInt64(root);
			writer.WriteUInt32(static_cast<uint32_t>(died.size()));
			for (const Entity humanoid : died)
				writer.WriteUInt64(humanoid.Id);
			writer.WriteUInt32(posed);
			writer.WriteRaw(poses.Bytes().data(), poses.Size());
			writer.WriteUInt32(copied);
			writer.WriteRaw(copies.Bytes().data(), copies.Size());
			writer.WriteUInt8(speaks ? 1 : 0);
			writer.WriteRaw(commons.Bytes().data(), commons.Size());
			writer.WriteUInt32(static_cast<uint32_t>(tables.size()));
			writer.WriteRaw(tables.data(), tables.size());
			payload = writer.TakeBytes();
			core::Metrics::Count("shard.ghosts.bytes", static_cast<double>(payload.size()));
			core::Metrics::Count("shard.ghosts.poses", posed);
			core::Metrics::Count("shard.ghosts.copies", copied);
			store.ResourceMutable<ShardNeighbours>()->Readers[*other] = std::move(reader);
			return TickExchangeStatus::Complete;
		}

		struct GhostPose {
			Entity Row;
			core::CFrame Frame;
			core::Vector3 Linear;
			core::Vector3 Angular;
			bool Moves = false;
		};
		struct GhostCopy {
			Entity Parent;
			// The root and everything under it.
			std::vector<Entity> Rows;
			std::span<const std::byte> Bytes;
		};
		struct GhostAnswer {
			bool Begins = false;
			bool Settles = false;
			Mark Before;
			Mark At;
			std::vector<Entity> Gone;
			// In another shard now, which tells of them itself.
			std::vector<Entity> Passed;
			// Humanoids that died since the last answer.
			std::vector<Entity> Died;
			std::vector<GhostPose> Poses;
			std::vector<GhostCopy> Copies;
			std::optional<CommonAnswer> Commons;
			// Empty when this shard has the same.
			std::span<const std::byte> Tables;
		};

		// The whole answer is read before any of it is used.
		std::optional<GhostAnswer> ReadAnswer(std::span<const std::byte> payload) {
			core::ByteReader reader(payload);
			GhostAnswer answer;
			const uint8_t version = reader.ReadUInt8();
			const uint8_t flags = reader.ReadUInt8();
			answer.Begins = (flags & 1) != 0;
			answer.Settles = (flags & 2) != 0;
			answer.Before.Run = reader.ReadUInt32();
			answer.Before.Sequence = reader.ReadUInt64();
			answer.At.Run = reader.ReadUInt32();
			answer.At.Sequence = reader.ReadUInt64();
			if (reader.Failed() || version != GHOST_VERSION || flags > 3 || answer.At.Sequence == 0)
				return std::nullopt;
			for (std::vector<Entity> *list : {&answer.Gone, &answer.Passed, &answer.Died}) {
				const uint32_t count = reader.ReadUInt32();
				if (reader.Failed() || count > reader.Remaining() / sizeof(uint64_t)) return std::nullopt;
				for (uint32_t index = 0; index < count; index++)
					list->push_back(Entity{reader.ReadUInt64()});
			}
			const uint32_t poses = reader.ReadUInt32();
			if (reader.Failed() || poses > limits::POSES || poses > reader.Remaining() / POSE_BYTES)
				return std::nullopt;
			for (uint32_t index = 0; index < poses; index++) {
				GhostPose pose;
				pose.Row = Entity{reader.ReadUInt64()};
				pose.Frame = ReadOne<core::CFrame>(reader);
				const uint8_t moves = reader.ReadUInt8();
				pose.Moves = moves == 1;
				pose.Linear = ReadOne<core::Vector3>(reader);
				pose.Angular = ReadOne<core::Vector3>(reader);
				if (moves > 1 || !IsSoundFrame(pose.Frame) || !IsFiniteVector(pose.Linear) ||
					!IsFiniteVector(pose.Angular))
					return std::nullopt;
				answer.Poses.push_back(pose);
			}
			const uint32_t copies = reader.ReadUInt32();
			if (reader.Failed() || copies > limits::SUBTREES) return std::nullopt;
			for (uint32_t index = 0; index < copies; index++) {
				GhostCopy copy;
				copy.Parent = Entity{reader.ReadUInt64()};
				const uint32_t rows = reader.ReadUInt32();
				if (reader.Failed() || rows == 0 || rows > limits::INSTANCES ||
					rows > reader.Remaining() / sizeof(uint64_t))
					return std::nullopt;
				for (uint32_t at = 0; at < rows; at++)
					copy.Rows.push_back(Entity{reader.ReadUInt64()});
				const uint32_t bytes = reader.ReadUInt32();
				if (reader.Failed() || bytes > limits::BYTES || bytes > reader.Remaining())
					return std::nullopt;
				copy.Bytes = payload.subspan(reader.Position(), bytes);
				(void)reader.Skip(bytes);
				answer.Copies.push_back(std::move(copy));
			}
			const uint8_t speaks = reader.ReadUInt8();
			if (reader.Failed() || speaks > 1) return std::nullopt;
			if (speaks == 1) {
				answer.Commons = ReadCommons(reader, payload);
				if (!answer.Commons) return std::nullopt;
			}
			const uint32_t tables = reader.ReadUInt32();
			if (reader.Failed() || tables != reader.Remaining()) return std::nullopt;
			answer.Tables = payload.last(tables);
			return answer;
		}

	}

	bool IsCopiedComponent(uint32_t component) {
		return IsCopied(ecs::ComponentId{component});
	}

	uint64_t PrintOfRows(const ecs::Store &store, const std::vector<Entity> &rows) {
		return PrintOf(store, rows);
	}

	void DropCopy(ecs::Store &store, Entity root) {
		const std::vector<Entity> rows = TreeOf(store, root);
		WithdrawInstances(store, rows);
		ForgetInstances(store, rows);
	}

	void WriteOverRow(ecs::Store &store, Entity row, const ecs::Store &from) {
		const auto held = store.ComponentsOf(row);
		const std::vector<ecs::ComponentId> now(held.begin(), held.end());
		for (const ecs::ComponentId id : now)
			if (IsCopied(id) && from.GetComponent(row, id) == nullptr) store.RemoveComponent(row, id);
		for (const ecs::ComponentId id : from.ComponentsOf(row)) {
			if (!IsCopied(id)) continue;
			const void *is = store.GetComponent(row, id);
			const void *shall = from.GetComponent(row, id);
			if (is == nullptr || !SameValue(ecs::Components::Describe(id), is, shall))
				store.SetComponent(row, id, shall);
		}
	}

	// Makes the attributes of these instances what they are in `from`.
	void TakeAttributes(ecs::Store &store, const std::vector<Entity> &rows, const ecs::Store &from) {
		for (const Entity row : rows) {
			const auto each = [&](const ecs::Store &world, const auto &body) {
				const auto *table = world.Resource<ecs::AttributeTable>();
				const auto *held = table == nullptr ? nullptr : table->Find(static_cast<uint32_t>(row.Id));
				if (held == nullptr) return;
				std::vector<core::Name> names;
				for (const ecs::AttributeSlot &slot : held->Slots)
					names.push_back(core::Name::FromId(slot.Name));
				for (const core::Name name : names)
					body(name);
			};
			each(store, [&](core::Name name) {
				ecs::AttributeValue value;
				if (ecs::GetAttribute(store, row, name, value) && !ecs::GetAttribute(from, row, name, value))
					(void)ecs::SetAttribute(store, row, name, {});
			});
			each(from, [&](core::Name name) {
				ecs::AttributeValue is, shall;
				if (!ecs::GetAttribute(from, row, name, shall)) return;
				core::ByteWriter left, right;
				const bool had = ecs::GetAttribute(store, row, name, is);
				if (had) ecs::WriteAttributeValue(left, is);
				ecs::WriteAttributeValue(right, shall);
				if (!had || !std::ranges::equal(left.Bytes(), right.Bytes()))
					(void)ecs::SetAttribute(store, row, name, shall);
			});
		}
	}

	namespace {
		bool IsGhostOf(const ecs::Store &store, Entity row, uint32_t owner) {
			const auto *ghost = store.Get<ShardGhost>(row);
			return ghost != nullptr && ghost->Owner == owner && ghost->Common == 0;
		}

		// Whether a copy names something this shard has itself.
		bool NamesOwn(const ecs::Store &store, const std::vector<Entity> &rows) {
			return std::ranges::any_of(rows, [&](Entity row) {
				if (!store.Alive(row)) return IsSlotOfOwn(store, row);
				if (!store.ClassOf(row).IsValid()) return false;
				const auto *ghost = store.Get<ShardGhost>(row);
				return ghost == nullptr || ghost->Common != 0;
			});
		}

		// Writes a copy over what is here.
		//
		// @param scratch What `ReadTree` read it into.
		// @return Its root, or null for one that names something this shard has itself.
		Entity Place(ecs::Store &store, const GhostCopy &copy, uint32_t owner, const ecs::Store &scratch) {
			const std::vector<Entity> &rows = copy.Rows;
			if (NamesOwn(store, rows)) return NULL_ENTITY;
			const auto here = [&](Entity row) { return store.Alive(row) && store.ClassOf(row).IsValid(); };

			const KeptStates states = StatesOf(store, rows);
			const Entity root = rows.front();
			const std::vector<Entity> before = here(root) ? TreeOf(store, root) : std::vector<Entity>{};
			const bool same = before.size() == rows.size() &&
							  std::equal(rows.begin(), rows.end(), before.begin(), [&](Entity a, Entity b) {
								  return a == b && (a == root || scratch.ParentOf(a) == store.ParentOf(b));
							  });
			if (same) {
				// The same instances with other values, so nobody sees them come and go.
				for (const Entity row : rows) {
					WriteOverRow(store, row, scratch);
				}
				TakeAttributes(store, rows, scratch);
			} else {
				if (!before.empty()) DropCopy(store, root);
				// One that hung elsewhere.
				for (const Entity row : rows)
					if (here(row)) DropCopy(store, row);
				std::vector<Entity> missing;
				for (const Entity row : rows) {
					if (store.Alive(row) && !store.ComponentsOf(row).empty()) store.Destroy(row);
					if (!store.Alive(row)) missing.push_back(row);
				}
				store.CreateAt(missing);
				core::ByteReader reader(copy.Bytes);
				std::vector<Entity> roots;
				if (!UnshelveNamed(store, reader, roots)) {
					ForgetInstances(store, rows);
					return NULL_ENTITY;
				}
			}
			for (const Entity row : rows) {
				// Physics holds a copy still, and who asks still learns that its owner does not.
				const ShardGhost ghost{owner, 0, scratch.Has<Simulated>(row) ? 1u : 0u};
				if (store.Has<Simulated>(row)) store.Remove<Simulated>(row);
				// It may have gone from one neighbour to another.
				if (const auto *held = store.Get<ShardGhost>(row); held == nullptr || !(*held == ghost))
					store.Set(row, ghost);
				if (!store.Has<Suspended>(row)) store.Set(row, Suspended{});
			}
			const Entity parent = here(copy.Parent) ? copy.Parent : WorkspaceOf(store);
			if (store.ParentOf(root) != parent) (void)store.SetParent(root, parent);
			NoteStates(store, states);
			return root;
		}

		// Writes all copies of one answer over what is here.
		//
		// @param placed Called with the root of each, or null for one that is damaged or names
		//               something this shard has itself.
		void PlaceAll(
			ecs::Store &store,
			const std::vector<GhostCopy> &copies,
			uint32_t owner,
			const std::function<void(Entity)> &placed
		) {
			if (copies.empty()) return;
			std::vector<Entity> expected;
			for (const GhostCopy &copy : copies)
				if (MayBeCopied(copy.Rows))
					expected.insert(expected.end(), copy.Rows.begin(), copy.Rows.end());
			CopyScratch scratch(expected);
			std::vector<bool> sound;
			// The handles that are new here are made in one go too.
			std::vector<Entity> made;
			for (const GhostCopy &copy : copies) {
				sound.push_back(ReadTree(store, copy.Bytes, scratch.World, copy.Rows));
				if (!sound.back() || NamesOwn(store, copy.Rows)) continue;
				for (const Entity row : copy.Rows)
					if (!store.Alive(row)) made.push_back(row);
			}
			store.CreateAt(made);
			for (size_t index = 0; index < copies.size(); index++)
				placed(sound[index] ? Place(store, copies[index], owner, scratch.World) : NULL_ENTITY);
			std::erase_if(made, [&](Entity row) {
				return !store.Alive(row) || !store.ComponentsOf(row).empty();
			});
			ForgetInstances(store, made);
		}

		// The copy dies as its shard said, without waiting for the rest of what changed.
		void Die(ecs::Store &store, Entity humanoid) {
			const core::Name before = CharacterStateOf(store, humanoid);
			if (before == core::Name(DEAD_STATE)) return;
			if (auto *tuning = store.GetMutableImmediate<Humanoid>(humanoid)) tuning->Health = 0.0f;
			const auto *held = store.Get<CharacterState>(humanoid);
			CharacterState state = held == nullptr ? CharacterState{} : *held;
			state.Previous = before;
			state.Name = core::Name(DEAD_STATE);
			state.Elapsed = 0.0f;
			state.Revision++;
			store.Set(humanoid, state);
			NoteCharacterState(store, humanoid, before, 0.0f);
		}

		// A joint may not hold on to a copy: it would hold on to nothing its shard knows of.
		void RefuseJoints(ecs::Store &store) {
			const uint64_t links = store.ComponentMutationVersion(ecs::Components::Of<Constraint>()) +
								   store.ComponentMutationVersion(ecs::Components::Of<WeldConstraint>()) +
								   store.ComponentMutationVersion(ecs::Components::Of<JointInstance>());
			auto *neighbours = store.ResourceMutable<ShardNeighbours>();
			if (std::exchange(neighbours->Joints, links) == links) return;
			std::vector<Entity> joints;
			const auto look = [&](Entity joint, Entity a, Entity b) {
				if (store.Has<ShardGhost>(joint) || !store.Alive(a) || !store.Alive(b)) return;
				if (store.Has<ShardGhost>(a) != store.Has<ShardGhost>(b)) joints.push_back(joint);
			};
			store.Each<const Constraint>([&](Entity row, const Constraint &joint) {
				Entity a, b;
				if (joint.Enabled && JointBodies(store, joint, a, b)) look(row, a, b);
			});
			store.Each<const WeldConstraint>([&](Entity row, const WeldConstraint &weld) {
				if (weld.Enabled) look(row, weld.Part0, weld.Part1);
			});
			store.Each<const JointInstance>([&](Entity row, const JointInstance &weld) {
				if (weld.Enabled) look(row, weld.Part0, weld.Part1);
			});
			for (const Entity joint : joints) {
				ENGINE_WARN(
					"'{}' joins a part to one in another shard, so it is turned off. Bring both to one side "
					"first",
					store.InstanceNameOf(joint).Text()
				);
				core::Metrics::Count("shard.ghosts.joints_refused", 1.0);
				if (auto *constraint = store.GetMutable<Constraint>(joint)) constraint->Enabled = false;
				if (auto *weld = store.GetMutable<WeldConstraint>(joint)) weld->Enabled = false;
				if (auto *motor = store.GetMutable<JointInstance>(joint)) motor->Enabled = false;
			}
		}

		// A player who is not where they were may be in the next shard's list, so nobody is
		// taken for gone before all have named theirs.
		void DropStaleCommons(ecs::Store &store, const WorldShard &shard) {
			auto &sources = store.ResourceMutable<ShardNeighbours>()->Sources;
			const size_t speakers = shard.IsHome() ? shard.Table.ShardCount() - 1 : 1;
			size_t settled = 0;
			std::vector<std::pair<uint64_t, uint32_t>> stale;
			for (const auto &[from, source] : sources) {
				settled += source.CommonsSettled ? 1 : 0;
				for (const uint64_t row : source.StaleCommons)
					stale.emplace_back(row, from);
			}
			if (stale.empty() || settled < speakers) return;
			for (auto &[from, source] : sources)
				source.StaleCommons.clear();
			std::sort(stale.begin(), stale.end());
			for (const auto &[row, from] : stale)
				if (HearsCommonFrom(store, shard, Entity{row}, from)) DropCopy(store, Entity{row});
		}

		void Apply(ecs::Store &store, std::span<const world::TickExchangeReply> replies) {
			const auto *shard = store.Resource<WorldShard>();
			if (shard == nullptr) return;
			ENGINE_PROFILE_CAT("scene.ShardGhosts.Apply", core::ProfileCategory::ECS);
			ENGINE_DELTA("scene.shards.ghosts.apply");
			// The driver orders replies by their stamp, which begins with the shard's name.
			std::map<std::string_view, const world::TickExchangeReply *> ordered;
			for (const world::TickExchangeReply &reply : replies)
				if (reply.Status == world::TickExchangeStatus::Complete)
					ordered.emplace(reply.Stamp.DestinationWorld, &reply);
			for (const auto &[name, reply] : ordered) {
				const auto owner = shard->Table.ShardNamed(name);
				if (!owner || *owner == shard->Shard) continue;
				const auto answer = ReadAnswer(reply->Payload);
				Source source = std::move(store.ResourceMutable<ShardNeighbours>()->Sources[*owner]);
				const auto keep = [&] {
					store.ResourceMutable<ShardNeighbours>()->Sources[*owner] = std::move(source);
				};
				if (!answer || (!answer->Begins && !(answer->Before == source.At))) {
					// Asking with the old mark again makes the owner begin again.
					if (!answer) ENGINE_WARN_EVERY(10.0, "shard: '{}' sent copies that cannot be read", name);
					source.At = {};
					keep();
					continue;
				}
				// First, as they say what the rest means.
				if (!answer->Tables.empty() &&
					(*owner != 0 || shard->IsHome() || !TakeHomeTables(store, answer->Tables))) {
					core::Metrics::Count("shard.tables.invalid", 1.0);
					ENGINE_WARN_EVERY(10.0, "shard: tables from '{}' were refused", name);
				}
				if (answer->Begins) {
					source.Stale.clear();
					source.Refused = false;
					store.Each<const ShardGhost>([&](Entity row, const ShardGhost &ghost) {
						if (ghost.Owner == *owner && ghost.Common == 0 &&
							!IsGhostOf(store, store.ParentOf(row), *owner))
							source.Stale.insert(row.Id);
					});
				}
				for (const Entity humanoid : answer->Died)
					if (IsGhostOf(store, humanoid, *owner) && store.Has<Humanoid>(humanoid))
						Die(store, humanoid);
				for (const Entity root : answer->Gone)
					if (IsGhostOf(store, root, *owner)) DropCopy(store, root);
				for (const Entity root : answer->Passed)
					if (IsGhostOf(store, root, *owner)) source.Left.try_emplace(root.Id, LEFT_ANSWERS);
				for (const GhostPose &pose : answer->Poses) {
					if (!IsGhostOf(store, pose.Row, *owner) || !store.Has<Transform>(pose.Row)) continue;
					store.Set(pose.Row, Transform{pose.Frame});
					if (const auto *motion = store.Get<Motion>(pose.Row); motion != nullptr && pose.Moves) {
						Motion moving = *motion;
						moving.Linear = pose.Linear;
						moving.Angular = pose.Angular;
						store.Set(pose.Row, moving);
					}
				}
				PlaceAll(store, answer->Copies, *owner, [&](Entity root) {
					if (root == NULL_ENTITY) {
						core::Metrics::Count("shard.ghosts.invalid", 1.0);
						ENGINE_WARN_EVERY(10.0, "shard: a copy from '{}' was refused", name);
						source.Refused = true;
						return;
					}
					source.Stale.erase(root.Id);
					source.Left.erase(root.Id);
				});
				std::erase_if(source.Left, [&](auto &left) {
					if (--left.second > 0) return false;
					if (IsGhostOf(store, Entity{left.first}, *owner)) DropCopy(store, Entity{left.first});
					return true;
				});
				bool again = false;
				if (answer->Settles) {
					// What is stale may have been in the way of what was refused.
					again = source.Refused && !source.Stale.empty();
					source.Whole = true;
					std::vector<uint64_t> stale(source.Stale.begin(), source.Stale.end());
					std::sort(stale.begin(), stale.end());
					for (const uint64_t root : stale)
						if (IsGhostOf(store, Entity{root}, *owner)) DropCopy(store, Entity{root});
					source.Stale.clear();
				}
				bool whole = true;
				if (answer->Commons) {
					const CommonAnswer &commons = *answer->Commons;
					if (answer->Begins || commons.Begins) {
						source.StaleCommons.clear();
						source.CommonsSettled = false;
						store.Each<const ShardGhost>([&](Entity row, const ShardGhost &) {
							if (HearsCommonFrom(store, *shard, row, *owner))
								source.StaleCommons.insert(row.Id);
						});
					}
					std::vector<uint64_t> named;
					whole = ApplyCommons(store, *shard, *owner, commons, named);
					for (const uint64_t row : named)
						source.StaleCommons.erase(row);
					source.CommonsSettled = source.CommonsSettled || commons.Settles;
				}
				source.At = whole && !again ? answer->At : Mark{};
				keep();
			}
			if (!store.HasResource<ShardNeighbours>()) return;
			DropStaleCommons(store, *shard);
			RefuseJoints(store);
		}
	}

	KeptStates StatesOf(const ecs::Store &store, const std::vector<Entity> &rows) {
		KeptStates states;
		for (const Entity row : rows)
			if (store.Has<ShardGhost>(row) && store.Has<Humanoid>(row))
				states.emplace_back(row, CharacterStateOf(store, row));
		return states;
	}

	void NoteStates(ecs::Store &store, const KeptStates &before) {
		for (const auto &[humanoid, state] : before)
			if (const auto *tuning = store.Get<Humanoid>(humanoid))
				NoteCharacterState(store, humanoid, state, tuning->WalkSpeed);
	}

	bool CopyForGhost(const ecs::Store &store, Entity root, KeptCopy &out) {
		// The home shard shows a character that no cell has yet.
		if (!store.Has<CellMember>(root) && !store.Has<Character>(root)) return false;
		core::ByteWriter bytes;
		out.Parent = store.ParentOf(root);
		out.Rows = TreeOf(store, root);
		if (out.Rows.size() > limits::INSTANCES) return false;
		CopyScratch scratch(out.Rows);
		if (!CopyTree(store, out.Rows, scratch.World, bytes)) return false;
		out.Bytes = bytes.TakeBytes();
		return out.Bytes.size() <= limits::BYTES;
	}

	void LeaveGhost(ecs::Store &store, const KeptCopy &copy, uint32_t owner) {
		Entity root = NULL_ENTITY;
		PlaceAll(store, {{copy.Parent, copy.Rows, copy.Bytes}}, owner, [&](Entity placed) { root = placed; });
		if (root == NULL_ENTITY) return;
		if (!store.HasResource<ShardNeighbours>()) store.SetResource(ShardNeighbours{});
		store.ResourceMutable<ShardNeighbours>()->Sources[owner].Left[root.Id] = LEFT_ANSWERS;
	}

	bool SeesShard(const ecs::Store &store, uint32_t shard) {
		const auto *neighbours = store.Resource<ShardNeighbours>();
		if (neighbours == nullptr) return false;
		const auto found = neighbours->Sources.find(shard);
		return found != neighbours->Sources.end() && found->second.Whole;
	}

	void ShowAgain(ecs::Store &store, const std::vector<Entity> &handles) {
		auto *neighbours = store.ResourceMutable<ShardNeighbours>();
		if (neighbours == nullptr) return;
		for (auto &[shard, reader] : neighbours->Readers)
			for (const Entity handle : handles)
				reader.Sent.erase(handle.Id);
	}

	bool OpenShardGhosts(ecs::Store &store) {
		// Asking with the old mark again makes the owner begin again.
		const world::TickExchangeChannel channel{std::string(CHANNEL), Collect, Serve, Apply, true};
		return world::RegisterTickExchangeChannel(channel) && world::OpenTickExchange(store, CHANNEL, 1);
	}

	bool IsGhost(const ecs::Store &store, Entity instance) {
		return store.Has<ShardGhost>(instance);
	}

	std::string GhostOwnerOf(const ecs::Store &store, Entity instance) {
		const auto *ghost = store.Get<ShardGhost>(instance);
		const auto *shard = store.Resource<WorldShard>();
		if (ghost == nullptr || shard == nullptr) return {};
		return std::string(shard->Table.NameOf(ghost->Owner).Text());
	}

	void AppendShardVisitors(const ecs::Store &store, std::vector<world::InterestSource> &out) {
		// Those of a shard that stopped asking are kept for a moment, so one missed tick puts
		// no cell away.
		constexpr uint64_t KEPT_TICKS = 60;
		const auto *neighbours = store.Resource<ShardNeighbours>();
		if (neighbours == nullptr) return;
		for (const auto &[shard, reader] : neighbours->Readers)
			if (store.Time().Tick - reader.VisitedAt <= KEPT_TICKS)
				out.insert(out.end(), reader.Visitors.begin(), reader.Visitors.end());
	}

	void RegisterShardGhostComponents() {
		ecs::Components::Register<ShardGhost>("scene.ShardGhost");
		ecs::Components::Register<ShardNeighbours>(
			"scene.ShardNeighbours",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<ShardNeighbours *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
	}
}

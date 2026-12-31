#include "Births.hpp"
#include "ShardSets.hpp"
#include "ShardTables.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/ShardBirths.hpp>
#include <engine/scene/streaming/ShardGhosts.hpp>
#include <engine/scene/streaming/ShardPassenger.hpp>
#include <engine/scene/streaming/ShardPiles.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/world/CellBalance.hpp>
#include <engine/world/CellMover.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

namespace engine::scene {

	namespace {
		// Puts a stored cell's instances back, moved by however far the
		// world's origin went while they were away.
		//
		// @param back Appended to: the roots that came back.
		// @return False when they could not be read back, which loses them.
		bool Unstore(ecs::Store &store, CellActivity &activity, std::vector<ecs::Entity> *back = nullptr) {
			std::vector<std::byte> bytes = std::exchange(activity.Contents, {});
			const std::shared_ptr<world::SpilledCell> spilled = std::exchange(activity.Spilled, nullptr);
			activity.Instances = 0;
			const bool read = spilled == nullptr || spilled->Read(bytes);
			core::ByteReader reader(bytes);
			std::vector<ecs::Entity> roots;
			if (!read || !UnshelveNamed(store, reader, roots)) {
				ENGINE_ERROR("streaming: a stored cell could not be put back and is lost");
				return false;
			}
			MoveToWorldOrigin(store, roots, {activity.Origin[0], activity.Origin[1], activity.Origin[2]});
			if (back != nullptr) back->insert(back->end(), roots.begin(), roots.end());
			return true;
		}

		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using world::CellCoordinate;
		using world::CellSimulation;
		using world::CellSpan;

		// How much further than it starts running a cell goes on running.
		constexpr float LEAVE_SIMULATION = 1.25f;
		// Metres added around a moving body before a stored cell is put back.
		constexpr float STORED_MARGIN = 4.0f;
		// How much further than it is put back a spilled cell is read ahead.
		constexpr float READ_AHEAD = 1.25f;
		// How far past a border a body is before it changes shard, in metres. It has to
		// come as far back to return, so standing on the line does nothing.
		constexpr float SHARD_BAND = 1.0f;
		// Ticks before a set that nobody took is offered again.
		constexpr uint64_t OFFER_AGAIN = 64;

		// One subtree with rows that simulate.
		struct SimulatedSubtree {
			Entity Root;
			// The part that says where it is, or null when nothing in it moves.
			Entity Lead;
			// Its rows, as a run in `SimulatedSubtrees::Rows`.
			uint32_t First = 0;
			uint32_t Count = 0;
			// The first subtree of the set joints connect it to.
			uint32_t Set = 0;
			// Whether its rows carry `Suspended`. Two until they were looked at.
			uint8_t Resting = 2;
		};

		// Resource: what could rest, derived from the tree and rebuilt when that
		// changes. Never saved.
		struct SimulatedSubtrees {
			struct Key {
				uint64_t Identity = 0;
				uint64_t Layout = 0;
				uint64_t Parents = 0;
				uint64_t Overrides = 0;
				bool operator==(const Key &) const = default;
			};
			Key Taken;
			// Mutation versions of the rows that connect subtrees.
			std::array<uint64_t, 3> Links{};
			uint64_t Declarations = 0;
			StreamingIndex Index;
			// The groups among those.
			std::vector<CellCoordinate> Groups;
			// By root id.
			std::vector<SimulatedSubtree> Subtrees;
			std::vector<Entity> Rows;
			// Each row's subtree, by row id.
			std::vector<std::pair<uint64_t, uint32_t>> Owners;
			// What simulates and is always loaded, which no cell holds.
			std::vector<Entity> Lasting;
			// In a shard, the sets that are in another shard's cells: by the root that
			// leads each, since when, and the shard it is to go to while it is offered.
			struct Outside {
				Entity Root;
				uint64_t Since = 0;
				std::optional<uint32_t> To;
			};
			std::vector<Outside> Leaving;
			// What has run in each cell, counted in rows and averaged over some reports. A
			// cell that only just rests is still one that costs.
			std::map<CellCoordinate, float> Costs;

			// What a step needs to know of each entry of `CellActivities::Cells`
			// without asking its declaration, and what those entries were made from.
			struct Roll {
				uint64_t Declarations = 0;
				// Cells with something in them that nobody declared.
				std::vector<CellCoordinate> Undeclared;
				// Each region's number and load rule.
				std::vector<std::pair<uint32_t, RegionLoad>> Regions;
				// The entries by their place in the grid.
				world::CellIndex ByCoordinate;
				// Those that cannot be found by their own cell alone: groups, and
				// cells whose contents reach into others.
				std::vector<uint32_t> Elsewhere;
				// Whether each may be taken out of the world.
				std::vector<uint8_t> MayLeave;
			};
			Roll Entries;
		};

		SimulatedSubtrees::Key KeyOf(const ecs::Store &store) {
			return {
				store.Identity(),
				store.LayoutRevision(),
				store.ComponentMutationVersion(ecs::Components::Of<ecs::Hierarchy>()),
				store.ComponentMutationVersion(ecs::Components::Of<StreamingOverride>())
			};
		}

		// Everything that simulates, by the subtree it comes and goes with.
		void CollectSubtrees(ecs::Store &store, SimulatedSubtrees &out) {
			ENGINE_PROFILE_CAT("scene.CollectSubtrees", core::ProfileCategory::ECS);
			ENGINE_DELTA("scene.cells.subtrees.collect");
			out.Subtrees.clear();
			out.Rows.clear();
			out.Owners.clear();
			out.Lasting.clear();
			std::vector<std::pair<Entity, Entity>> found;
			const auto take = [&](Entity row) {
				if (store.Has<OutsideWorld>(row) || store.Has<ShardGhost>(row)) return;
				if (const Entity root = StreamedRootOf(store, row); root != NULL_ENTITY)
					found.emplace_back(root, row);
				else
					out.Lasting.push_back(row);
			};
			store.Each<const Motion>([&](Entity row, const Motion &) { take(row); });
			store.Each<const Humanoid>([&](Entity row, const Humanoid &) { take(row); });
			store.Each<const Animator>([&](Entity row, const Animator &) { take(row); });
			store.Each<const AnimationTrack>([&](Entity row, const AnimationTrack &) { take(row); });
			static const core::Name script{"script.LuaSourceContainer"};
			if (const ecs::ComponentId source = ecs::Components::Find(script); source.IsValid())
				store.EachMatching(std::array{source}, take);
			std::sort(found.begin(), found.end(), [](const auto &left, const auto &right) {
				return std::tie(left.first.Id, left.second.Id) < std::tie(right.first.Id, right.second.Id);
			});
			found.erase(std::unique(found.begin(), found.end()), found.end());

			Entity humanoid;
			for (const auto &[root, row] : found) {
				if (out.Subtrees.empty() || out.Subtrees.back().Root != root) {
					out.Subtrees.push_back({root, NULL_ENTITY, static_cast<uint32_t>(out.Rows.size())});
					humanoid = NULL_ENTITY;
				}
				SimulatedSubtree &subtree = out.Subtrees.back();
				if (const auto *controls = store.Get<Humanoid>(row);
					controls != nullptr && humanoid == NULL_ENTITY) {
					humanoid = controls->RootPart == NULL_ENTITY ? row : controls->RootPart;
					if (store.Has<Motion>(humanoid)) subtree.Lead = humanoid;
				}
				if (subtree.Lead == NULL_ENTITY && store.Has<Motion>(row)) subtree.Lead = row;
				out.Owners.emplace_back(row.Id, static_cast<uint32_t>(out.Subtrees.size() - 1));
				out.Rows.push_back(row);
				subtree.Count++;
			}
			std::sort(out.Owners.begin(), out.Owners.end());
		}

		const std::pair<uint64_t, uint32_t> *OwnerOf(const SimulatedSubtrees &subtrees, Entity row) {
			const auto at = std::lower_bound(
				subtrees.Owners.begin(), subtrees.Owners.end(), std::pair<uint64_t, uint32_t>{row.Id, 0}
			);
			return at != subtrees.Owners.end() && at->first == row.Id ? &*at : nullptr;
		}

		// Joins the subtrees that enabled joints and welds connect.
		void ConnectSubtrees(ecs::Store &store, SimulatedSubtrees &out) {
			std::vector<uint32_t> parents(out.Subtrees.size());
			for (uint32_t at = 0; at < parents.size(); at++)
				parents[at] = at;
			const auto top = [&](uint32_t at) {
				while (parents[at] != at)
					at = parents[at] = parents[parents[at]];
				return at;
			};
			const auto link = [&](Entity a, Entity b) {
				const auto *first = OwnerOf(out, a);
				const auto *second = OwnerOf(out, b);
				if (first == nullptr || second == nullptr) return;
				const uint32_t left = top(first->second), right = top(second->second);
				parents[std::max(left, right)] = std::min(left, right);
			};
			store.Each<const Constraint>([&](Entity, const Constraint &joint) {
				Entity a, b;
				if (joint.Enabled && JointBodies(store, joint, a, b)) link(a, b);
			});
			store.Each<const WeldConstraint>([&](Entity, const WeldConstraint &weld) {
				if (weld.Enabled) link(weld.Part0, weld.Part1);
			});
			store.Each<const JointInstance>([&](Entity, const JointInstance &weld) {
				if (weld.Enabled) link(weld.Part0, weld.Part1);
			});
			for (uint32_t at = 0; at < parents.size(); at++)
				out.Subtrees[at].Set = top(at);
		}

		// Brings the derived lists up to date with the world.
		void RefreshSubtrees(ecs::Store &store, SimulatedSubtrees &out) {
			const SimulatedSubtrees::Key key = KeyOf(store);
			const std::array links{
				store.ComponentMutationVersion(ecs::Components::Of<Constraint>()),
				store.ComponentMutationVersion(ecs::Components::Of<WeldConstraint>()),
				store.ComponentMutationVersion(ecs::Components::Of<JointInstance>())
			};
			const bool moved = key != out.Taken;
			if (moved) {
				CollectSubtrees(store, out);
				// What was moved or copied out of a resting subtree goes on.
				std::vector<Entity> strays;
				store.Each<const Suspended>([&](Entity row, const Suspended &) {
					if (OwnerOf(out, row) == nullptr && !store.Has<ShardGhost>(row)) strays.push_back(row);
				});
				for (const Entity row : strays)
					store.Remove<Suspended>(row);
			}
			if (moved || links != out.Links) ConnectSubtrees(store, out);
			out.Taken = key;
			out.Links = links;
		}

		// Reads the declared cells again when they have changed.
		void RefreshIndex(const ecs::Store &store, SimulatedSubtrees &out) {
			const uint64_t version = StreamingDeclarationVersion(store);
			if (out.Declarations == version) return;
			BuildStreamingIndex(store, out.Index);
			out.Declarations = version;
			out.Groups.clear();
			for (const world::DeclaredCell &cell : out.Index.Cells)
				if (world::IsGroup(cell.Coordinate)) out.Groups.push_back(cell.Coordinate);
		}

		// The regions of the world, each with a number and each group with its
		// declaration.
		StreamingRegions SettleRegions(ecs::Store &store, SimulatedSubtrees &subtrees) {
			if (subtrees.Groups.empty() && store.Query<const StreamingRegion>().Count() == 0)
				return {{}, world::CellSpace{StreamingGridOf(store), {}}, 0};
			(void)NumberRegions(store);
			StreamingRegions regions = StreamingRegionsOf(store);
			const bool matches =
				std::all_of(
					subtrees.Groups.begin(),
					subtrees.Groups.end(),
					[&](const CellCoordinate &cell) { return regions.Space.GroupOf(cell) != nullptr; }
				) &&
				std::all_of(
					regions.Space.Groups().begin(),
					regions.Space.Groups().end(),
					[&](const world::CellGroup &group) {
						return subtrees.Index.ByCoordinate.Find(world::GroupCell(group.Number)).has_value();
					}
				);
			if (!matches && DeclareRegionGroups(store, regions)) RefreshIndex(store, subtrees);
			return regions;
		}

		// How far a source is heading, or nowhere when that is out of all range.
		core::Vector3 LookaheadOf(const world::InterestSource &source) {
			const core::Vector3 ahead = source.Velocity * source.HorizonSeconds;
			return ahead.Dot(ahead) <= world::cell_limits::RANGE * world::cell_limits::RANGE
					   ? ahead
					   : core::Vector3{};
		}

		// Distance from a cell to a source, now or at any point it is heading to.
		float DistanceTo(const core::AABB &bounds, const world::InterestSource &source) {
			const core::AABB grown{bounds.Minimum - source.HalfExtent, bounds.Maximum + source.HalfExtent};
			const core::Vector3 ahead = LookaheadOf(source);
			float nearest = std::numeric_limits<float>::max();
			for (int step = 0; step <= 4; step++)
				nearest = std::min(
					nearest,
					world::DistanceSquaredTo(
						grown, source.Position + ahead * (static_cast<float>(step) * 0.25f)
					)
				);
			return std::sqrt(nearest);
		}

		CellSpan ReachOf(const StreamingCellDeclaration *declared, const CellCoordinate &cell) {
			return declared != nullptr && declared->Reach.Contains(cell) ? declared->Reach
																		 : CellSpan{cell, cell};
		}

		// How much further than its margin a player is when an `Inside` group is
		// read ahead, in metres.
		constexpr float GROUP_READ_AHEAD = 32.0f;

		// Whether two lists say the same groups, the first one moved by `delta`.
		// Moving the origin rounds a middle and is no change.
		bool SameGroups(
			std::span<const world::CellGroup> before,
			std::span<const world::CellGroup> now,
			const core::Vector3 &delta
		) {
			constexpr float SAME_PLACE = 0.05f;
			return std::equal(
				before.begin(),
				before.end(),
				now.begin(),
				now.end(),
				[&](const world::CellGroup &left, world::CellGroup right) {
					const core::Vector3 apart =
						left.Volume.Frame.Position + delta - right.Volume.Frame.Position;
					right.Volume.Frame.Position = left.Volume.Frame.Position;
					return left == right && apart.Dot(apart) <= SAME_PLACE * SAME_PLACE;
				}
			);
		}

		// Puts a subtree in the cell that owns where it stands.
		//
		// Only into a group and out of one. A thing that was authored in a grid
		// cell keeps that one as its home wherever it moves.
		void Rehome(ecs::Store &store, const world::CellSpace &space, Entity root) {
			const auto *member = store.Get<CellMember>(root);
			if (member == nullptr) return;
			const auto owner = space.OwnerOf(StreamingPivotOf(store, root));
			if (!owner || *owner == member->Home ||
				(!world::IsGroup(*owner) && !world::IsGroup(member->Home)))
				return;
			store.Set(root, CellMember{*owner});
			if (store.Has<CellCoverage>(root)) store.Remove<CellCoverage>(root);
		}

		// One step over one world.
		struct CellStep {
			ecs::Store &Store;
			// arch-waiver ecs-copy: a reference for one step, which the store outlives.
			SimulatedSubtrees &Subtrees;
			// arch-waiver ecs-copy: a reference for one step, which the store outlives.
			CellActivities &Activities;
			const CellSimulationHost &Host;
			// arch-waiver ecs-copy: read once per step, so every cell meets the same rules.
			const StreamingSettings Settings;
			const StreamingRegions Regions;
			const world::CellSpace &Space = Regions.Space;
			const world::CellGrid &Grid = Regions.Space.Grid();
			const uint64_t Tick = Store.Time().Tick;
			std::vector<world::InterestSource> Sources{};
			std::vector<StreamingEvent> Events{};
			// The cell each subtree is in, in their order.
			std::vector<CellCoordinate> Cells{};
			// Cells a moving body is about to touch.
			std::vector<CellSpan> Touched{};
			// Groups the middle of a moving body is about to be in.
			std::vector<CellCoordinate> TouchedGroups{};
			// What the regions ask for.
			std::vector<world::CellHold> Holds{};
			// The entries somebody may be near, and those a moving body may touch.
			std::vector<uint8_t> Near{};
			std::vector<uint8_t> Reached{};
			// The cell that goes while it is busy, once no player is in it.
			std::optional<CellCoordinate> Cleared{};

			const StreamingCellDeclaration *DeclarationOf(const CellCoordinate &cell) const {
				const auto at = Subtrees.Index.ByCoordinate.Find(cell);
				return at ? Store.Get<StreamingCellDeclaration>(Subtrees.Index.Rows[*at]) : nullptr;
			}

			CellActivity *ActivityOf(const CellCoordinate &cell) const {
				return const_cast<CellActivity *>(Activities.Find(cell));
			}

			CellSimulation SimulationOfCell(const CellCoordinate &cell) const {
				const StreamingRegions::Row *region = Regions.Of(cell);
				return SimulationOf(
					Settings, DeclarationOf(cell), region == nullptr ? nullptr : &region->Settings
				);
			}

			// Finds out what the regions ask for.
			void Ask() {
				AppendRegionHolds(Store, Regions, Sources, NULL_ENTITY, Activities.Held, Holds);
			}

			// When the groups have changed, puts everything in the cell that owns
			// it now. A stored group that is gone or somewhere else comes back
			// first, because what is in it stands where it did.
			//
			// @return Whether the world changed.
			bool Regroup() {
				const world::WorldPoint zero = world::WorldPointOf(Store, {});
				const std::array<double, 3> before =
					std::exchange(Activities.Origin, {zero.X, zero.Y, zero.Z});
				const core::Vector3 delta{
					static_cast<float>(before[0] - zero.X),
					static_cast<float>(before[1] - zero.Y),
					static_cast<float>(before[2] - zero.Z)
				};
				const auto now = Space.Groups();
				if (SameGroups(Activities.Groups, now, delta)) {
					// Kept as it was otherwise, so many small moves are one.
					for (world::CellGroup &group : Activities.Groups)
						group.Volume.Frame.Position = group.Volume.Frame.Position + delta;
					return false;
				}
				for (CellActivity &activity : Activities.Cells) {
					if (activity.Ring != CellRing::Stored || !world::IsGroup(activity.Coordinate)) continue;
					const auto was = std::find_if(
						Activities.Groups.begin(),
						Activities.Groups.end(),
						[&](const world::CellGroup &group) {
							return world::GroupCell(group.Number) == activity.Coordinate;
						}
					);
					const world::CellGroup *is = Space.GroupOf(activity.Coordinate);
					if (is != nullptr && was != Activities.Groups.end() &&
						SameGroups({&*was, 1}, {is, 1}, delta))
						continue;
					PutBack(activity);
				}
				Activities.Groups.assign(now.begin(), now.end());
				std::vector<Entity> members;
				Store.Each<const CellMember>([&](Entity root, const CellMember &) {
					members.push_back(root);
				});
				for (const Entity root : members)
					Rehome(Store, Space, root);
				return true;
			}

			// Marks what is off the grid. No cell can have it.
			static constexpr CellCoordinate NOWHERE{std::numeric_limits<int32_t>::max(), 0, 0};

			// Whether another shard simulates what is in a cell. What is in no
			// cell is the home shard's.
			bool IsForeign(const WorldShard &shard, const CellCoordinate &cell) const {
				return cell == NOWHERE ? !shard.IsHome() : !shard.Owns(cell, Space);
			}

			// The shard whose cells hold a subtree well past the border, or nothing.
			std::optional<uint32_t> ShardPast(
				const WorldShard &shard, const SimulatedSubtree &subtree, const CellCoordinate &cell
			) const {
				if (cell == NOWHERE) return shard.IsHome() ? std::nullopt : std::optional<uint32_t>(0);
				const auto *placed = Store.Get<Transform>(subtree.Lead);
				if (placed == nullptr || shard.Owns(cell, Space)) return std::nullopt;
				for (int axis = 0; axis < 6; axis++) {
					core::Vector3 near = placed->Frame.Position;
					(axis / 2 == 0	 ? near.X
					 : axis / 2 == 1 ? near.Y
									 : near.Z) += axis % 2 == 0 ? SHARD_BAND : -SHARD_BAND;
					const auto beside = Space.OwnerOf(near);
					if (beside && shard.Owns(*beside, Space)) return std::nullopt;
				}
				return shard.Table.OwnerOf(cell, Space).Shard;
			}

			// Stops what is in the cells of other shards, and picks what is to go there.
			//
			// The first moving subtree of a set says where all of it is. A set with nothing
			// that moves stays and stops, and so does one with a player whose client could
			// not follow yet.
			void Border(const WorldShard &shard, std::vector<uint8_t> &runs) {
				// Where the clients of each set can go: one more than the shard, or nowhere.
				constexpr uint32_t ANYWHERE = std::numeric_limits<uint32_t>::max();
				std::vector<uint32_t> ready(Subtrees.Subtrees.size(), ANYWHERE);
				// A character on its way to where it will first stand rests, and a player
				// who came to the home shard for it does not wait for the client.
				std::vector<uint8_t> unborn(Subtrees.Subtrees.size(), 0);
				std::vector<uint8_t> goes(Subtrees.Subtrees.size(), 0);
				EachPlayedSubtree([&](size_t at, Entity player) {
					if (const auto *birth = Store.Get<ShardBirth>(player)) {
						unborn[Subtrees.Subtrees[at].Set] = 1;
						if (birth->At == ShardBirth::Stage::Passing) return;
					}
					const auto *passenger = Store.Get<ShardPassenger>(player);
					const uint32_t follows = passenger == nullptr ? 0 : passenger->ReadyFor;
					uint32_t &all = ready[Subtrees.Subtrees[at].Set];
					all = all == ANYWHERE || all == follows ? follows : 0;
				});
				std::vector<uint8_t> led(Subtrees.Subtrees.size(), 0);
				std::vector<uint8_t> foreign(Subtrees.Subtrees.size(), 0);
				// A pile that was handed to this shard is its own wherever it stands.
				std::vector<uint8_t> guests(Subtrees.Subtrees.size(), 0);
				std::vector<Entity> settled;
				for (size_t at = 0; at < Cells.size(); at++) {
					const SimulatedSubtree &subtree = Subtrees.Subtrees[at];
					if (!Store.Has<ShardGuest>(subtree.Root)) continue;
					if (IsForeign(shard, Cells[at]))
						guests[subtree.Set] = 1;
					else
						settled.push_back(subtree.Root);
				}
				for (const Entity root : settled)
					Store.Remove<ShardGuest>(root);
				std::vector<SimulatedSubtrees::Outside> leaving;
				for (size_t at = 0; at < Cells.size(); at++) {
					const SimulatedSubtree &subtree = Subtrees.Subtrees[at];
					const uint32_t set = subtree.Set;
					if (guests[set] != 0) continue;
					if (subtree.Lead == NULL_ENTITY) {
						foreign[set] |= IsForeign(shard, Cells[at]) ? 1 : 0;
						continue;
					}
					if (std::exchange(led[set], uint8_t{1}) != 0) continue;
					const std::optional<uint32_t> to = ShardPast(shard, subtree, Cells[at]);
					if (!to) {
						// Past the border, on ground this shard was not told of yet.
						if (Cells[at] != NOWHERE && IsForeign(shard, Cells[at]) &&
							!SeesShard(Store, shard.Table.OwnerOf(Cells[at], Space).Shard))
							runs[set] = 0;
						continue;
					}
					goes[set] = 1;
					if (unborn[set] != 0) runs[set] = 0;
					if (ready[set] != ANYWHERE && ready[set] != *to + 1) {
						runs[set] = 0;
						continue;
					}
					const auto known = std::find_if(
						Subtrees.Leaving.begin(),
						Subtrees.Leaving.end(),
						[&](const SimulatedSubtrees::Outside &before) { return before.Root == subtree.Root; }
					);
					SimulatedSubtrees::Outside next{subtree.Root, Tick, to};
					if (known != Subtrees.Leaving.end()) {
						// It was offered, and it is still here.
						runs[set] = 0;
						next.Since = known->Since;
						if (Tick - known->Since < OFFER_AGAIN)
							next.To.reset();
						else
							next.Since = Tick;
					}
					leaving.push_back(next);
				}
				Subtrees.Leaving = std::move(leaving);
				for (size_t set = 0; set < runs.size(); set++)
					if (foreign[set] != 0 && led[set] == 0) runs[set] = 0;
				std::vector<Entity> born;
				EachPlayedSubtree([&](size_t at, Entity player) {
					if (goes[Subtrees.Subtrees[at].Set] == 0 && Store.Has<ShardBirth>(player))
						born.push_back(player);
				});
				for (const Entity player : born)
					EndBirth(Store, player);
			}

			bool Runs(const CellCoordinate &cell) const {
				const CellActivity *activity = ActivityOf(cell);
				return activity == nullptr || activity->Ring == CellRing::Running;
			}

			void Say(const CellActivity &activity, StreamingEventKind kind, uint64_t away = 0) {
				if (DeclarationOf(activity.Coordinate) != nullptr)
					Events.push_back({activity.Coordinate, kind, world::CellFailure::None, 0, away});
			}

			// The cell a subtree is in now. Something off the grid is in none, and
			// runs.
			std::optional<CellCoordinate> CellOf(const SimulatedSubtree &subtree) const {
				if (subtree.Lead != NULL_ENTITY)
					if (const auto *placed = Store.Get<Transform>(subtree.Lead))
						return Space.OwnerOf(placed->Frame.Position);
				if (const auto *member = Store.Get<CellMember>(subtree.Root)) return member->Home;
				return Space.OwnerOf(StreamingPivotOf(Store, subtree.Root));
			}

			// Finds out where every subtree is, and keeps one entry for each cell
			// that may rest and is declared or has something in it.
			void Occupy() {
				Cells.clear();
				Cells.reserve(Subtrees.Subtrees.size());
				std::vector<CellCoordinate> known;
				for (const SimulatedSubtree &subtree : Subtrees.Subtrees) {
					const CellCoordinate cell = CellOf(subtree).value_or(NOWHERE);
					Cells.push_back(cell);
					if (cell != NOWHERE && (known.empty() || known.back() != cell) &&
						!Subtrees.Index.ByCoordinate.Find(cell))
						known.push_back(cell);
				}
				// One that goes to another shard has an entry though all in it sleeps.
				if (const LeavingCell *goes = Leaving();
					goes != nullptr && !Subtrees.Index.ByCoordinate.Find(goes->Unit))
					known.push_back(goes->Unit);
				const auto settle = [&] {
					std::sort(known.begin(), known.end());
					known.erase(std::unique(known.begin(), known.end()), known.end());
				};
				settle();
				std::vector<std::pair<uint32_t, RegionLoad>> regions;
				for (const StreamingRegions::Row &region : Regions.Rows)
					regions.emplace_back(region.Settings.Number, region.Settings.Load);
				SimulatedSubtrees::Roll &entries = Subtrees.Entries;
				if (!std::exchange(Activities.Edited, false) &&
					entries.Declarations == Subtrees.Declarations && entries.Undeclared == known &&
					entries.Regions == regions && entries.MayLeave.size() == Activities.Cells.size())
					return;
				entries.Declarations = Subtrees.Declarations;
				entries.Undeclared = known;
				entries.Regions = std::move(regions);
				for (const world::DeclaredCell &cell : Subtrees.Index.Cells)
					known.push_back(cell.Coordinate);
				settle();

				std::vector<CellActivity> kept;
				kept.reserve(known.size());
				auto held = Activities.Cells.begin();
				const auto keep = [&](const CellCoordinate *cell) {
					// What is stored stays until it is put back, whoever declares it.
					for (; held != Activities.Cells.end() && (cell == nullptr || held->Coordinate < *cell);
						 ++held)
						if (held->Ring == CellRing::Stored) kept.push_back(std::move(*held));
				};
				for (const CellCoordinate &cell : known) {
					keep(&cell);
					const bool was = held != Activities.Cells.end() && held->Coordinate == cell;
					const bool stored = was && held->Ring == CellRing::Stored;
					if (stored || SimulationOfCell(cell) != CellSimulation::AlwaysSimulate) {
						if (was)
							kept.push_back(std::move(*held));
						else
							kept.push_back({cell, CellRing::Running, Tick, Tick});
					}
					if (was) ++held;
				}
				keep(nullptr);
				Activities.Cells = std::move(kept);

				entries.Elsewhere.clear();
				entries.MayLeave.clear();
				std::vector<CellCoordinate> places;
				places.reserve(Activities.Cells.size());
				for (const CellActivity &activity : Activities.Cells) {
					const CellCoordinate &cell = activity.Coordinate;
					const StreamingCellDeclaration *declared = DeclarationOf(cell);
					if (world::IsGroup(cell) || ReachOf(declared, cell) != CellSpan{cell, cell})
						entries.Elsewhere.push_back(static_cast<uint32_t>(places.size()));
					entries.MayLeave.push_back(
						declared != nullptr && MayStore(SimulationOfCell(cell)) ? 1 : 0
					);
					places.push_back(cell);
				}
				(void)entries.ByCoordinate.Build(places);
			}

			// Marks the entries whose cell a box touches.
			void Mark(const CellSpan &span, std::vector<uint8_t> &marks) const {
				std::vector<uint32_t> found;
				(void)Subtrees.Entries.ByCoordinate.Query(span, found, marks.size());
				for (const uint32_t entry : found)
					marks[entry] = 1;
			}

			// Finds the entries anybody is near enough to for `Measure` to ask about
			// them. It may name one that nobody is near and never misses one.
			void Survey() {
				Near.assign(Activities.Cells.size(), 0);
				for (const uint32_t entry : Subtrees.Entries.Elsewhere)
					Near[entry] = 1;
				for (const world::InterestSource &source : Sources) {
					if (!std::isfinite(source.Position.Dot(source.Position))) continue;
					const float range = std::max(
						Settings.SimulationRange * LEAVE_SIMULATION,
						std::max(source.EnterRange, source.LeaveRange) * READ_AHEAD
					);
					const core::Vector3 ahead = LookaheadOf(source);
					const core::Vector3 margin = source.HalfExtent + core::Vector3{range, range, range};
					const core::AABB box{source.Position - margin, source.Position + margin};
					Mark(Grid.ClampedSpanOf(box.Union({box.Minimum + ahead, box.Maximum + ahead})), Near);
				}
				for (const world::CellHold &hold : Holds)
					if (!hold.Group) Mark(Grid.ClampedSpanOf(hold.Volume.Bounds()), Near);
			}

			// Finds out whether the cell that goes while it is busy may stand still, which
			// is when no player is in it any more.
			void Clear() {
				const LeavingCell *goes = Leaving();
				if (goes == nullptr || !goes->Busy) return;
				bool played = false;
				EachPlayedSubtree([&](size_t at, Entity) { played = played || Cells[at] == goes->Unit; });
				if (!played) Cleared = goes->Unit;
			}

			// Hands the players of that cell to the shard that is to have it, as soon as
			// their clients can follow. They wait for the cell there.
			void HandOver() {
				const LeavingCell *goes = Leaving();
				if (goes == nullptr || !goes->Busy) return;
				EachPlayedSubtree([&](size_t at, Entity player) {
					const auto *passenger = Store.Get<ShardPassenger>(player);
					if (Cells[at] != goes->Unit || Store.Has<ShardGuest>(Subtrees.Subtrees[at].Root) ||
						passenger == nullptr || passenger->ReadyFor != *goes->Busy + 1)
						return;
					OfferPile(
						Store,
						{Subtrees.Subtrees[at].Root},
						*goes->Busy,
						world::cell_move_limits::DEADLINE_TICKS
					);
				});
			}

			// Measures every cell against everybody, and starts or stops it.
			void Measure() {
				Survey();
				Clear();
				for (size_t entry = 0; entry < Activities.Cells.size(); entry++) {
					CellActivity &activity = Activities.Cells[entry];
					// Far from everybody and not running: there it stays.
					if (Near[entry] == 0 && activity.Ring != CellRing::Running) {
						if (activity.Spilled != nullptr) activity.Spilled->Cool();
						continue;
					}
					if (world::IsGroup(activity.Coordinate)) {
						MeasureGroup(activity);
						continue;
					}
					const StreamingCellDeclaration *declared = DeclarationOf(activity.Coordinate);
					const CellSpan reach = ReachOf(declared, activity.Coordinate);
					const core::AABB cell = Grid.BoundsOf(activity.Coordinate);
					const core::AABB all = Grid.BoundsOf(reach.Minimum).Union(Grid.BoundsOf(reach.Maximum));
					const bool running = activity.Ring == CellRing::Running;
					bool near = false;
					bool wanted = false;
					bool soon = false;
					for (const world::InterestSource &source : Sources) {
						const float range = running ? std::min(
														  Settings.SimulationRange * LEAVE_SIMULATION,
														  std::max(source.EnterRange, source.LeaveRange)
													  )
													: std::min(Settings.SimulationRange, source.EnterRange);
						near = near || DistanceTo(cell, source) <= range;
						const float distance = DistanceTo(all, source);
						const float reached = std::max(source.EnterRange, source.LeaveRange);
						wanted = wanted || distance <= reached;
						soon = soon || distance <= reached * READ_AHEAD;
						if (near && wanted) break;
					}
					for (const world::CellHold &hold : Holds) {
						if (near && wanted) break;
						if (hold.Group || !world::HoldsCell(Space, hold, activity.Coordinate, reach))
							continue;
						wanted = true;
						near = near || hold.Runs;
					}
					Put(activity, near, wanted, soon || wanted);
				}
			}

			// A group is wanted when its own region asks for it and by nothing else.
			void MeasureGroup(CellActivity &activity) {
				const StreamingRegions::Row *region = Regions.Of(activity.Coordinate);
				const auto hold = std::find_if(Holds.begin(), Holds.end(), [&](const world::CellHold &held) {
					return held.Group && world::GroupCell(held.Number) == activity.Coordinate;
				});
				const bool asked = region != nullptr && hold != Holds.end();
				float nearest = std::numeric_limits<float>::max();
				if (region != nullptr)
					for (const world::InterestSource &source : Sources)
						nearest = std::min(nearest, region->Volume.DistanceTo(source.Position));
				const float range =
					Settings.SimulationRange * (activity.Ring == CellRing::Running ? LEAVE_SIMULATION : 1.0f);
				const bool soon = region != nullptr && region->Settings.Load != RegionLoad::Manual &&
								  nearest <= region->Settings.EntryMargin + GROUP_READ_AHEAD;
				const bool in = activity.Ring != CellRing::Stored;
				Put(activity, asked && (hold->Runs || nearest <= range), asked, asked || soon);
				if (activity.Asked == asked || (asked && !in)) return;
				activity.Asked = asked;
				if (region != nullptr)
					Events.push_back(
						{.Coordinate = activity.Coordinate,
						 .Kind = asked ? StreamingEventKind::RegionReady : StreamingEventKind::RegionLeaving,
						 .Region = region->Instance}
					);
			}

			// Starts or stops a cell.
			//
			// @param near   Whether it is to run.
			// @param wanted Whether it is to be in the world.
			// @param soon   Whether it may be wanted soon.
			void Put(CellActivity &activity, bool near, bool wanted, bool soon) {
				if (activity.Spilled != nullptr) {
					if (soon)
						activity.Spilled->ReadAhead();
					else
						activity.Spilled->Cool();
				}
				if (Cleared == activity.Coordinate) near = wanted = false;
				if (wanted || near) activity.WantedTick = Tick;
				if (activity.Ring == CellRing::Stored || near == (activity.Ring == CellRing::Running)) return;
				activity.Ring = near ? CellRing::Running : CellRing::Resting;
				// Only a cell that is to be caught up is owed the time.
				const bool owed =
					near && SimulationOfCell(activity.Coordinate) == CellSimulation::OfflineAdvance;
				Say(activity,
					near ? StreamingEventKind::Resumed : StreamingEventKind::Suspended,
					owed ? Tick - activity.SinceTick : 0);
				activity.SinceTick = Tick;
			}

			// Boxes around everything that `IsTouched` is asked about, which is what does
			// not run: the cells of the grid, and the groups. A little too wide, so that
			// no rounding of a face leaves something out.
			struct Quiet {
				std::optional<core::AABB> Cells{};
				std::optional<core::AABB> Groups{};
			};
			Quiet QuietBounds() const {
				Quiet quiet;
				const auto add = [](std::optional<core::AABB> &all, const core::AABB &one) {
					all = all ? all->Union(one) : one;
				};
				std::optional<CellSpan> grid;
				for (const CellActivity &activity : Activities.Cells) {
					const CellCoordinate &cell = activity.Coordinate;
					if (activity.Ring == CellRing::Running || world::IsGroup(cell)) continue;
					if (!grid) grid = CellSpan{cell, cell};
					grid->Minimum = {
						std::min(grid->Minimum.X, cell.X),
						std::min(grid->Minimum.Y, cell.Y),
						std::min(grid->Minimum.Z, cell.Z)
					};
					grid->Maximum = {
						std::max(grid->Maximum.X, cell.X),
						std::max(grid->Maximum.Y, cell.Y),
						std::max(grid->Maximum.Z, cell.Z)
					};
				}
				if (grid) quiet.Cells = Grid.BoundsOf(grid->Minimum).Union(Grid.BoundsOf(grid->Maximum));
				// The entries that are not just their own cell.
				for (const uint32_t entry : Subtrees.Entries.Elsewhere) {
					const CellActivity &activity = Activities.Cells[entry];
					if (activity.Ring == CellRing::Running) continue;
					if (const world::CellGroup *group = Space.GroupOf(activity.Coordinate)) {
						add(quiet.Groups, group->Volume.Bounds());
					} else if (!world::IsGroup(activity.Coordinate)) {
						const CellSpan reach =
							ReachOf(DeclarationOf(activity.Coordinate), activity.Coordinate);
						add(quiet.Cells, Grid.BoundsOf(reach.Minimum).Union(Grid.BoundsOf(reach.Maximum)));
					}
				}
				const auto widen = [](std::optional<core::AABB> &box, const core::Vector3 &by) {
					if (box) box = core::AABB{box->Minimum - by, box->Maximum + by};
				};
				widen(quiet.Cells, Grid.Size);
				widen(quiet.Groups, {1.0f, 1.0f, 1.0f});
				return quiet;
			}

			// Where the bodies that run can get to before the next step. What comes
			// near nothing that rests or is stored is left out: a town runs thousands
			// of bodies, and nobody asks about where they are.
			void Follow() {
				Touched.clear();
				TouchedGroups.clear();
				const bool stored = std::any_of(
					Activities.Cells.begin(), Activities.Cells.end(), [](const CellActivity &activity) {
						return activity.Ring == CellRing::Stored;
					}
				);
				if (!stored) return;
				const Quiet quiet = QuietBounds();
				const float ahead =
					static_cast<float>(CELL_SIMULATION_INTERVAL + 1) * std::max(Store.Time().Delta, 0.0f);
				// A player's own body never brings a group back: its region says when
				// they may come in.
				std::vector<uint32_t> played;
				if (!Space.Groups().empty())
					EachPlayedSubtree([&](size_t at, Entity) {
						played.push_back(static_cast<uint32_t>(at));
					});
				const auto touch =
					[&](Entity body, const core::Vector3 &from, const core::Vector3 &to, float around) {
						const core::Vector3 margin{around, around, around};
						const core::AABB path{
							{std::min(from.X, to.X), std::min(from.Y, to.Y), std::min(from.Z, to.Z)},
							{std::max(from.X, to.X), std::max(from.Y, to.Y), std::max(from.Z, to.Z)}
						};
						const core::AABB swept{path.Minimum - margin, path.Maximum + margin};
						// A body on its way to nowhere compares as outside of every box.
						if (quiet.Groups &&
							(quiet.Groups->Overlaps(path) || !std::isfinite(from.Dot(from) + to.Dot(to)))) {
							const auto *owner = OwnerOf(Subtrees, body);
							if (owner == nullptr ||
								std::find(played.begin(), played.end(), owner->second) == played.end())
								for (int step = 0; step <= 4; step++)
									if (const auto cell = Space.OwnerOf(
											from + (to - from) * (static_cast<float>(step) * 0.25f)
										);
										cell && world::IsGroup(*cell))
										TouchedGroups.push_back(*cell);
						}
						if (!quiet.Cells || !quiet.Cells->Overlaps(swept)) return;
						if (const auto span = Grid.SpanOf(swept)) Touched.push_back(*span);
					};
				Store.Query<const Motion, const Transform>().Without<Suspended, OutsideWorld>().Each(
					[&](Entity body, const Motion &motion, const Transform &placed) {
						// Its size matters to the grid alone.
						const Bounds *size = quiet.Cells ? Store.Get<Bounds>(body) : nullptr;
						const float radius = size == nullptr ? 0.0f : size->HalfExtent.Magnitude();
						const core::Vector3 &at = placed.Frame.Position;
						touch(body, at, at + motion.Linear * ahead, radius + STORED_MARGIN);
					}
				);
				// Something in a throat comes out at either mouth.
				Store.Each<const WormholeRider>([&](Entity body, const WormholeRider &rider) {
					for (const Entity mouth : {rider.MouthA, rider.MouthB})
						if (const Transform *placed = Store.Get<Transform>(mouth))
							touch(
								body,
								placed->Frame.Position,
								placed->Frame.Position,
								rider.Size.Magnitude() + PORTAL_ARRIVAL_MARGIN * 2.0f
							);
				});
			}

			bool IsTouched(const CellActivity &activity) const {
				if (world::IsGroup(activity.Coordinate))
					return std::find(TouchedGroups.begin(), TouchedGroups.end(), activity.Coordinate) !=
						   TouchedGroups.end();
				const CellSpan reach = ReachOf(DeclarationOf(activity.Coordinate), activity.Coordinate);
				return std::any_of(Touched.begin(), Touched.end(), [&](const CellSpan &span) {
					return reach.Minimum.X <= span.Maximum.X && reach.Maximum.X >= span.Minimum.X &&
						   reach.Minimum.Y <= span.Maximum.Y && reach.Maximum.Y >= span.Minimum.Y &&
						   reach.Minimum.Z <= span.Maximum.Z && reach.Maximum.Z >= span.Minimum.Z;
				});
			}

			void PutBack(CellActivity &activity) {
				std::vector<Entity> back;
				(void)Unstore(Store, activity, &back);
				// The groups may have changed while a grid cell was away.
				for (const Entity root : back)
					Rehome(Store, Space, root);
				activity.Ring = CellRing::Resting;
				activity.WantedTick = Tick;
				Say(activity, StreamingEventKind::Activated);
			}

			// The cell another shard is to have, which stays out once it is out.
			LeavingCell *Leaving() {
				auto *shard = Store.HasResource<WorldShard>() ? Store.ResourceMutable<WorldShard>() : nullptr;
				return shard != nullptr && shard->Leaving ? &*shard->Leaving : nullptr;
			}

			// Puts back the stored cells somebody or something is about to reach,
			// and those the disk did not take.
			//
			// @return Whether the world changed.
			bool Restore() {
				bool changed = false;
				const LeavingCell *goes = Leaving();
				int32_t budget = Settings.ActivationsPerTick;
				Reached.assign(Activities.Cells.size(), 0);
				for (const uint32_t entry : Subtrees.Entries.Elsewhere)
					Reached[entry] = 1;
				for (const CellSpan &span : Touched)
					Mark(span, Reached);
				for (size_t entry = 0; entry < Activities.Cells.size(); entry++) {
					CellActivity &activity = Activities.Cells[entry];
					if (activity.Ring != CellRing::Stored) continue;
					if (goes != nullptr && goes->Unit == activity.Coordinate) continue;
					const bool unwritten = activity.Spilled != nullptr && activity.Spilled->Failed();
					// Nobody and nothing is near it.
					if (!unwritten && Near[entry] == 0 && Reached[entry] == 0 &&
						Subtrees.Entries.MayLeave[entry] != 0)
						continue;
					// Somebody is at the door of a group, so it does not wait its turn.
					const bool urgent = unwritten || IsTouched(activity) ||
										!MayStore(SimulationOfCell(activity.Coordinate)) ||
										(world::IsGroup(activity.Coordinate) ? activity.WantedTick == Tick
																			 : IsClose(activity));
					if (!urgent && (activity.WantedTick != Tick || budget <= 0)) continue;
					budget--;
					PutBack(activity);
					changed = true;
				}
				return changed;
			}

			// Whether somebody is near enough that the cell has to run now.
			bool IsClose(const CellActivity &activity) const {
				const CellSpan reach = ReachOf(DeclarationOf(activity.Coordinate), activity.Coordinate);
				const core::AABB all = Grid.BoundsOf(reach.Minimum).Union(Grid.BoundsOf(reach.Maximum));
				return std::any_of(Sources.begin(), Sources.end(), [&](const world::InterestSource &source) {
					return DistanceTo(all, source) <=
						   std::min(Settings.SimulationRange * LEAVE_SIMULATION, source.EnterRange);
				});
			}

			// Which sets of connected subtrees run, and puts that on their rows.
			void Apply() {
				std::vector<uint8_t> runs(Subtrees.Subtrees.size(), 0);
				for (size_t at = 0; at < Cells.size(); at++)
					if (Runs(Cells[at])) runs[Subtrees.Subtrees[at].Set] = 1;
				EachPlayedSubtree([&](size_t at, Entity) { runs[Subtrees.Subtrees[at].Set] = 1; });
				if (const auto *shard = Store.Resource<WorldShard>()) {
					Border(*shard, runs);
					HandOver();
					if (!shard->IsHome())
						for (const Entity row : Subtrees.Lasting)
							if (!Store.Has<Suspended>(row)) Store.Set(row, Suspended{});
				}
				for (SimulatedSubtree &subtree : Subtrees.Subtrees) {
					const uint8_t resting = runs[subtree.Set] == 0 ? 1 : 0;
					if (subtree.Resting == resting) continue;
					subtree.Resting = resting;
					for (uint32_t row = 0; row < subtree.Count; row++) {
						const Entity entity = Subtrees.Rows[subtree.First + row];
						if (Store.Has<Suspended>(entity) == (resting != 0)) continue;
						if (resting != 0)
							Store.Set(entity, Suspended{});
						else
							Store.Remove<Suspended>(entity);
					}
				}
			}

			// Calls `body` with the index of every player's own subtree, and the player.
			template <class Body> void EachPlayedSubtree(Body &&body) const {
				EachPlayer(Store, [&](Entity player) {
					const Entity root = StreamedRootOf(Store, CharacterOf(Store, player));
					const auto at = std::lower_bound(
						Subtrees.Subtrees.begin(),
						Subtrees.Subtrees.end(),
						root,
						[](const SimulatedSubtree &subtree, Entity id) { return subtree.Root.Id < id.Id; }
					);
					if (at != Subtrees.Subtrees.end() && at->Root == root)
						body(static_cast<size_t>(at - Subtrees.Subtrees.begin()), player);
				});
			}

			template <class Body> static void EachPlayer(const ecs::Store &store, Body &&body) {
				static const ecs::ClassId players = ecs::Classes::Find(core::Name("Players"));
				store.EachChild(ServiceOf(store, players), [&](Entity child) {
					// One in another shard is looked after there.
					if (store.IsA(child, PlayerClass()) && !store.Has<ShardGhost>(child)) body(child);
				});
			}

			// Hands a stored cell's bytes to the host's spill.
			//
			// @return False when it does not take them. They are still here then.
			bool Spill(CellActivity &activity) {
				if (Host.Spill == nullptr) return true;
				activity.Spilled = Host.Spill->Put(activity.Contents);
				if (activity.Spilled == nullptr) return false;
				activity.Contents = {};
				return true;
			}

			// Cells read back from a save are in memory until the disk has them.
			void SpillLoaded() {
				if (Host.Spill == nullptr) return;
				Host.Spill->Poll();
				for (CellActivity &activity : Activities.Cells)
					if (!activity.Contents.empty() && (!Host.Spill->Accepts() || !Spill(activity))) return;
			}

			// Takes out the cells nobody has been in range of for the grace time.
			void Keep() {
				const float delta = Store.Time().Delta > 0.0f ? Store.Time().Delta : 1.0f / 60.0f;
				const auto grace = static_cast<uint64_t>(std::ceil(Settings.GraceSeconds / delta));
				if (Host.Spill != nullptr && !Host.Spill->Accepts()) return;
				LeavingCell *goes = Leaving();
				const auto isGoing = [&](const CellActivity &activity) {
					return goes != nullptr && goes->Unit == activity.Coordinate;
				};
				std::vector<CellActivity *> leaving;
				for (size_t entry = 0; entry < Activities.Cells.size(); entry++) {
					CellActivity &activity = Activities.Cells[entry];
					if (leaving.size() >= static_cast<size_t>(Settings.ActivationsPerTick)) break;
					if (activity.Ring != CellRing::Resting) continue;
					if (isGoing(activity)) {
						goes->Held = "";
						leaving.push_back(&activity);
						continue;
					}
					if (Tick - activity.WantedTick <= grace) continue;
					if (Subtrees.Entries.MayLeave[entry] == 0) continue;
					if (IsTouched(activity)) continue;
					leaving.push_back(&activity);
				}
				if (leaving.empty()) return;

				// A set of connected subtrees goes only when all of it is here.
				std::vector<uint8_t> split(Subtrees.Subtrees.size(), 0);
				for (size_t at = 0; at < Cells.size(); at++) {
					const uint32_t set = Subtrees.Subtrees[at].Set;
					if (Cells[at] != Cells[set]) split[set] = 1;
				}
				EachPlayedSubtree([&](size_t at, Entity) { split[Subtrees.Subtrees[at].Set] = 1; });

				std::vector<std::vector<Entity>> roots(leaving.size());
				EachStreamedRoot(Store, [&](Entity root) {
					// A guest belongs to a cell another shard keeps.
					if (Store.Has<ShardGhost>(root) || Store.Has<ShardGuest>(root)) return;
					const auto *member = Store.Get<CellMember>(root);
					std::optional<CellCoordinate> cell;
					const auto at = std::lower_bound(
						Subtrees.Subtrees.begin(),
						Subtrees.Subtrees.end(),
						root,
						[](const SimulatedSubtree &other, Entity id) { return other.Root.Id < id.Id; }
					);
					if (at != Subtrees.Subtrees.end() && at->Root == root) {
						if (split[at->Set] != 0) {
							const size_t place = static_cast<size_t>(at - Subtrees.Subtrees.begin());
							if (goes != nullptr && Cells[place] == goes->Unit)
								goes->Held = "something in it is joined to another cell";
							return;
						}
						cell = Cells[static_cast<size_t>(at - Subtrees.Subtrees.begin())];
					} else if (member != nullptr) {
						cell = member->Home;
					} else {
						cell = Space.OwnerOf(StreamingPivotOf(Store, root));
					}
					if (!cell) return;
					for (size_t index = 0; index < leaving.size(); index++) {
						if (leaving[index]->Coordinate != *cell) continue;
						// What is authored in a cell that everybody has goes nowhere.
						const auto *home = member == nullptr ? nullptr : DeclarationOf(member->Home);
						if (home == nullptr || !IsStreamingException(Settings, *home))
							roots[index].push_back(root);
						else if (isGoing(*leaving[index]))
							goes->Held = "something in it is in every shard";
					}
				});

				for (size_t index = 0; index < leaving.size(); index++) {
					CellActivity &activity = *leaving[index];
					// Nothing to take, or something that may not leave: asked again
					// after the grace time.
					activity.WantedTick = Tick;
					if (roots[index].empty()) continue;
					// It moves whole or not at all.
					if (isGoing(activity) && !goes->Held.empty()) continue;
					size_t instances = roots[index].size();
					for (const Entity root : roots[index])
						Store.EachDescendant(root, [&](Entity) { instances++; });
					core::ByteWriter writer;
					if (!ShelveNamed(Store, roots[index], writer)) {
						ENGINE_WARN(
							"streaming: a cell holds something that cannot be stored and stays loaded"
						);
						if (isGoing(activity)) goes->Held = "something in it cannot be saved";
						continue;
					}
					activity.Ring = CellRing::Stored;
					activity.Instances = static_cast<uint32_t>(instances);
					const auto bytes = writer.Bytes();
					activity.Contents.assign(bytes.begin(), bytes.end());
					const world::WorldPoint origin = world::WorldPointOf(Store, {});
					activity.Origin = {origin.X, origin.Y, origin.Z};
					// One that goes to another shard is read again at once.
					if (!isGoing(activity) && !Spill(activity)) {
						// No room, so it stays. No script ran while it was out.
						(void)Unstore(Store, activity);
						activity.Ring = CellRing::Resting;
						return;
					}
					Say(activity, StreamingEventKind::Deactivated);
				}
			}
		};

		bool AnyCellMayRest(
			const StreamingSettings &settings,
			const ecs::Store &store,
			const StreamingIndex &index,
			const StreamingRegions &regions
		) {
			if (SimulationOf(settings, nullptr) != CellSimulation::AlwaysSimulate) return true;
			if (std::any_of(regions.Rows.begin(), regions.Rows.end(), [](const StreamingRegions::Row &row) {
					return row.Settings.Group && (row.Settings.Load == RegionLoad::Inside ||
												  row.Settings.Load == RegionLoad::Manual);
				}))
				return true;
			return std::any_of(index.Rows.begin(), index.Rows.end(), [&](Entity row) {
				return SimulationOf(settings, store.Get<StreamingCellDeclaration>(row)) !=
					   CellSimulation::AlwaysSimulate;
			});
		}

		void WriteActivities(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const CellActivities *>(source);
			for (size_t row = 0; row < count; row++) {
				writer.WriteUInt32(static_cast<uint32_t>(rows[row].Cells.size()));
				for (const CellActivity &cell : rows[row].Cells) {
					writer.WriteInt32(cell.Coordinate.X);
					writer.WriteInt32(cell.Coordinate.Y);
					writer.WriteInt32(cell.Coordinate.Z);
					writer.WriteUInt8(static_cast<uint8_t>(cell.Ring));
					writer.WriteUInt64(cell.SinceTick);
					writer.WriteUInt64(cell.WantedTick);
					writer.WriteUInt32(cell.Instances);
					std::vector<std::byte> read;
					if (cell.Spilled != nullptr && !cell.Spilled->Read(read))
						ENGINE_ERROR(
							"streaming: a stored cell could not be read back and is not in this save"
						);
					const std::vector<std::byte> &bytes = cell.Spilled != nullptr ? read : cell.Contents;
					writer.WriteUInt32(static_cast<uint32_t>(bytes.size()));
					writer.WriteRaw(bytes.data(), bytes.size());
					for (const double axis : cell.Origin)
						writer.WriteDouble(axis);
					writer.WriteUInt8(cell.Asked ? 1 : 0);
				}
				writer.WriteUInt32(static_cast<uint32_t>(rows[row].Groups.size()));
				for (const world::CellGroup &group : rows[row].Groups) {
					writer.WriteUInt32(group.Number);
					writer.WriteRaw(&group.Volume.Frame, sizeof(group.Volume.Frame));
					writer.WriteRaw(&group.Volume.HalfExtent, sizeof(group.Volume.HalfExtent));
					writer.WriteUInt8(group.Volume.Ball ? 1 : 0);
				}
				for (const double axis : rows[row].Origin)
					writer.WriteDouble(axis);
				writer.WriteUInt32(static_cast<uint32_t>(rows[row].Held.size()));
				for (const uint32_t number : rows[row].Held)
					writer.WriteUInt32(number);
			}
		}

		void ReadActivities(core::ByteReader &reader, void *destination, size_t count) {
			// Bytes one cell takes with nothing stored.
			constexpr size_t LEAST = 3 * 4 + 1 + 2 * 8 + 2 * 4 + 3 * 8 + 1;
			auto *rows = static_cast<CellActivities *>(destination);
			for (size_t row = 0; row < count; row++) {
				rows[row] = {};
				const uint32_t held = reader.ReadUInt32();
				if (held > reader.Remaining() / LEAST) reader.Fail();
				for (uint32_t index = 0; index < held && !reader.Failed(); index++) {
					CellActivity cell;
					cell.Coordinate.X = reader.ReadInt32();
					cell.Coordinate.Y = reader.ReadInt32();
					cell.Coordinate.Z = reader.ReadInt32();
					const uint8_t ring = reader.ReadUInt8();
					cell.Ring = static_cast<CellRing>(ring);
					cell.SinceTick = reader.ReadUInt64();
					cell.WantedTick = reader.ReadUInt64();
					cell.Instances = reader.ReadUInt32();
					const uint32_t bytes = reader.ReadUInt32();
					if (ring > static_cast<uint8_t>(CellRing::Stored) || bytes > reader.Remaining() ||
						!world::IsValid(cell.Coordinate) ||
						(!rows[row].Cells.empty() &&
						 !(rows[row].Cells.back().Coordinate < cell.Coordinate))) {
						reader.Fail();
						return;
					}
					cell.Contents.resize(bytes);
					(void)reader.ReadRaw(cell.Contents.data(), bytes);
					for (double &axis : cell.Origin) {
						axis = reader.ReadDouble();
						if (!IsOriginAxis(axis)) reader.Fail();
					}
					const uint8_t asked = reader.ReadUInt8();
					if (asked > 1) reader.Fail();
					cell.Asked = asked == 1;
					if (reader.Failed()) return;
					rows[row].Cells.push_back(std::move(cell));
				}
				const uint32_t groups = reader.ReadUInt32();
				if (groups > world::cell_limits::REGIONS) reader.Fail();
				for (uint32_t index = 0; index < groups && !reader.Failed(); index++) {
					world::CellGroup group;
					group.Number = reader.ReadUInt32();
					(void)reader.ReadRaw(&group.Volume.Frame, sizeof(group.Volume.Frame));
					(void)reader.ReadRaw(&group.Volume.HalfExtent, sizeof(group.Volume.HalfExtent));
					const uint8_t ball = reader.ReadUInt8();
					group.Volume.Ball = ball == 1;
					if (ball > 1 || !group.Volume.IsValid()) reader.Fail();
					rows[row].Groups.push_back(group);
				}
				for (double &axis : rows[row].Origin) {
					axis = reader.ReadDouble();
					if (!IsOriginAxis(axis)) reader.Fail();
				}
				const uint32_t numbers = reader.ReadUInt32();
				if (numbers > world::cell_limits::REGIONS) reader.Fail();
				for (uint32_t index = 0; index < numbers && !reader.Failed(); index++)
					rows[row].Held.push_back(reader.ReadUInt32());
				if (!std::is_sorted(rows[row].Held.begin(), rows[row].Held.end())) reader.Fail();
			}
		}
	}

	const char *Describe(CellRing ring) {
		switch (ring) {
		case CellRing::Running:
			return "running";
		case CellRing::Resting:
			return "resting";
		case CellRing::Stored:
			return "stored";
		}
		return "?";
	}

	const CellActivity *CellActivities::Find(const CellCoordinate &cell) const {
		const auto at = std::lower_bound(
			Cells.begin(), Cells.end(), cell, [](const CellActivity &activity, const CellCoordinate &wanted) {
				return activity.Coordinate < wanted;
			}
		);
		return at != Cells.end() && at->Coordinate == cell ? &*at : nullptr;
	}

	world::CellSimulation SimulationOf(
		const StreamingSettings &settings,
		const StreamingCellDeclaration *declared,
		const StreamingRegion *region
	) {
		const CellSimulation world = settings.Simulation == CellSimulation::Automatic
										 ? CellSimulation::AlwaysSimulate
										 : settings.Simulation;
		if (declared == nullptr)
			return world == CellSimulation::AlwaysSimulate ? world : CellSimulation::SuspendWhenEmpty;
		if (declared->Policy != world::CellPolicy::Streamed) return CellSimulation::AlwaysSimulate;
		if (declared->Simulation != CellSimulation::Automatic) return declared->Simulation;
		return region != nullptr && (region->Load == RegionLoad::Inside || region->Load == RegionLoad::Manual)
				   ? CellSimulation::UnloadWhenEmpty
				   : world;
	}

	bool AnythingRests(ecs::Store &store) {
		return store.HasResource<CellActivities>() && store.Query<const Suspended>().Count() != 0;
	}

	bool ReadyCellAt(ecs::Store &store, const core::Vector3 &position) {
		auto *activities = store.ResourceMutable<CellActivities>();
		const auto *subtrees = store.Resource<SimulatedSubtrees>();
		if (activities == nullptr || subtrees == nullptr) return false;
		const StreamingRegions regions = StreamingRegionsOf(store);
		const std::optional<CellCoordinate> cell = regions.Space.OwnerOf(position);
		if (!cell) return false;
		if (const StreamingRegions::Row *region = regions.Of(*cell);
			region != nullptr && region->Settings.Load == RegionLoad::Manual && !region->Settings.Loaded)
			return false;
		std::vector<StreamingEvent> events;
		for (CellActivity &activity : activities->Cells) {
			if (activity.Ring != CellRing::Stored) continue;
			const auto at = subtrees->Index.ByCoordinate.Find(activity.Coordinate);
			const auto *declared =
				at ? store.Get<StreamingCellDeclaration>(subtrees->Index.Rows[*at]) : nullptr;
			if (!ReachOf(declared, activity.Coordinate).Contains(*cell)) continue;
			std::vector<Entity> back;
			(void)Unstore(store, activity, &back);
			for (const Entity root : back)
				Rehome(store, regions.Space, root);
			activity.Ring = CellRing::Resting;
			activity.WantedTick = store.Time().Tick;
			if (declared != nullptr)
				events.push_back(
					{activity.Coordinate, StreamingEventKind::Activated, world::CellFailure::None, 0, 0}
				);
		}
		if (events.empty()) return false;
		const auto *said = store.Resource<StreamingEvents>();
		PublishStreamingEvents(store, std::move(events), said != nullptr && said->UnderPressure);
		return true;
	}

	bool MayStore(CellSimulation simulation) {
		return simulation == CellSimulation::UnloadWhenEmpty || simulation == CellSimulation::OfflineAdvance;
	}

	void AppendSimulationInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		bool viewed,
		std::vector<world::InterestSource> &out
	) {
		bool played = false;
		CellStep::EachPlayer(store, [&](Entity player) {
			played = true;
			const size_t before = out.size();
			AppendCharacterInterest(store, settings, player, out);
			if (out.size() == before) AppendSpawnInterest(store, settings, player, out);
		});
		if (viewed && !played && store.HasResource<ActiveCamera>())
			AppendViewerInterest(store, settings, true, out);
		AppendLeaseInterest(store, NULL_ENTITY, true, out);
		AppendWindowInterest(store, settings, out);
	}

	namespace {
		// Fills in all that goes with these sets of subtrees: their roots, the players
		// whose bodies they are, and their joints.
		//
		// @param sets Their leading subtrees, sorted.
		// @return Whether nothing of it is joined to what stays.
		bool GatherSet(
			ecs::Store &store,
			const SimulatedSubtrees &subtrees,
			std::span<const uint32_t> sets,
			LeavingSet &set
		) {
			const auto moves = [&](const SimulatedSubtree &subtree) {
				return std::binary_search(sets.begin(), sets.end(), subtree.Set);
			};
			for (const SimulatedSubtree &subtree : subtrees.Subtrees)
				if (moves(subtree)) set.Roots.push_back(subtree.Root);
			// A player goes with its body, with all it carries.
			store.EachChild(PlayersOf(store), [&](Entity player) {
				const Entity body = StreamedRootOf(store, CharacterOf(store, player));
				if (body != NULL_ENTITY &&
					std::find(set.Roots.begin(), set.Roots.end(), body) != set.Roots.end())
					set.Roots.push_back(player);
			});

			// A joint goes with its two parts, and holds them here when one stays.
			bool whole = true;
			const auto look = [&](Entity joint, Entity a, Entity b) {
				const auto goes = [&](Entity part) {
					const auto *row = OwnerOf(subtrees, part);
					return row != nullptr && moves(subtrees.Subtrees[row->second]);
				};
				if (goes(a) != goes(b)) whole = false;
				if (!goes(a) || !whole) return;
				const Entity root = StreamedRootOf(store, joint);
				if (std::find(set.Roots.begin(), set.Roots.end(), root) != set.Roots.end() ||
					std::find(set.Roots.begin(), set.Roots.end(), joint) != set.Roots.end())
					return;
				// One straight under Workspace is in no cell, and goes by itself. The copy
				// the other shard loaded makes way for it.
				if (root == joint || root == NULL_ENTITY)
					set.Roots.push_back(joint);
				else
					whole = false;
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
			return whole;
		}

		// The pile that goes to another shard as a guest, or nothing when some of it
		// cannot.
		std::optional<LeavingSet>
		GatherPile(ecs::Store &store, const SimulatedSubtrees &subtrees, const LeavingSet &asked) {
			std::vector<uint32_t> sets;
			for (const Entity root : asked.Roots) {
				const auto at = std::lower_bound(
					subtrees.Subtrees.begin(),
					subtrees.Subtrees.end(),
					root,
					[](const SimulatedSubtree &subtree, Entity value) { return subtree.Root.Id < value.Id; }
				);
				if (at == subtrees.Subtrees.end() || at->Root != root) return std::nullopt;
				sets.push_back(at->Set);
			}
			std::sort(sets.begin(), sets.end());
			sets.erase(std::unique(sets.begin(), sets.end()), sets.end());
			LeavingSet set{asked.To, {}, asked.Holds};
			if (sets.empty() || !GatherSet(store, subtrees, sets, set)) return std::nullopt;
			for (const Entity root : set.Roots) {
				if (!store.IsA(root, PlayerClass())) continue;
				const auto *passenger = store.Get<ShardPassenger>(root);
				if (passenger == nullptr || passenger->ReadyFor != asked.To + 1) return std::nullopt;
			}
			return set;
		}
	}

	void TakeLeavingSets(ecs::Store &store, size_t most, std::vector<LeavingSet> &out) {
		OfferedPiles offered;
		if (auto *piles = store.ResourceMutable<OfferedPiles>()) offered = std::exchange(*piles, {});
		auto *held = store.ResourceMutable<SimulatedSubtrees>();
		if (held == nullptr || (offered.Piles.empty() &&
								std::none_of(held->Leaving.begin(), held->Leaving.end(), [](const auto &set) {
									return set.To.has_value();
								})))
			return;
		SimulatedSubtrees subtrees = std::move(*held);
		RefreshSubtrees(store, subtrees);
		// Nothing goes twice in one tick.
		std::vector<Entity> gone;
		for (const LeavingSet &asked : offered.Piles) {
			if (out.size() >= most) break;
			std::optional<LeavingSet> set = GatherPile(store, subtrees, asked);
			if (!set || std::ranges::any_of(set->Roots, [&](Entity root) {
					return std::ranges::find(gone, root) != gone.end();
				}))
				continue;
			for (const Entity root : set->Roots)
				if (StreamedRootOf(store, root) == root) store.Set(root, ShardGuest{.Holds = set->Holds});
			gone.insert(gone.end(), set->Roots.begin(), set->Roots.end());
			out.push_back(std::move(*set));
		}
		std::sort(subtrees.Leaving.begin(), subtrees.Leaving.end(), [](const auto &left, const auto &right) {
			return left.Root.Id < right.Root.Id;
		});
		for (SimulatedSubtrees::Outside &outside : subtrees.Leaving) {
			if (!outside.To || out.size() >= most) continue;
			LeavingSet set{*std::exchange(outside.To, std::nullopt), {}, 0};
			const auto leader = std::lower_bound(
				subtrees.Subtrees.begin(),
				subtrees.Subtrees.end(),
				outside.Root,
				[](const SimulatedSubtree &subtree, Entity root) { return subtree.Root.Id < root.Id; }
			);
			// A script may have destroyed it since.
			if (leader == subtrees.Subtrees.end() || leader->Root != outside.Root ||
				std::ranges::find(gone, outside.Root) != gone.end())
				continue;
			if (GatherSet(store, subtrees, {&leader->Set, 1}, set)) {
				out.push_back(std::move(set));
			} else {
				KeepsBirths(store, set);
				ENGINE_WARN_EVERY(
					10.0,
					"'{}' is joined to something that stays, so it stops at the border of its shard",
					store.InstanceNameOf(outside.Root).Text()
				);
			}
		}
		*store.ResourceMutable<SimulatedSubtrees>() = std::move(subtrees);
	}

	void MeasureShardCells(ecs::Store &store, float milliseconds, world::ShardLoad &out) {
		ENGINE_PROFILE_CAT("scene.MeasureShardCells", core::ProfileCategory::ECS);
		// How much of the average the last report is.
		constexpr float LATEST = 0.2f;
		const auto *shard = store.Resource<WorldShard>();
		auto *subtrees = store.ResourceMutable<SimulatedSubtrees>();
		if (shard == nullptr || subtrees == nullptr) return;
		const world::CellSpace space = StreamingSpaceOf(store);
		std::map<CellCoordinate, world::CellLoad> cells;
		std::map<CellCoordinate, float> ran;
		float all = shard->IsHome() ? static_cast<float>(subtrees->Lasting.size()) : 0.0f;
		for (const SimulatedSubtree &subtree : subtrees->Subtrees) {
			const auto *placed = subtree.Lead == NULL_ENTITY ? nullptr : store.Get<Transform>(subtree.Lead);
			if (placed == nullptr) continue;
			const float rows = subtree.Resting == 0 ? static_cast<float>(subtree.Count) : 0.0f;
			all += rows;
			const auto cell = space.OwnerOf(placed->Frame.Position);
			if (!cell || !shard->Owns(*cell, space)) continue;
			ran[*cell] += rows;
			cells[*cell].Unit = *cell;
		}
		for (auto known = subtrees->Costs.begin(); known != subtrees->Costs.end();)
			known = cells.contains(known->first) ? std::next(known) : subtrees->Costs.erase(known);
		CellStep::EachPlayer(store, [&](Entity player) {
			const auto *placed = store.Get<Transform>(StreamedRootOf(store, CharacterOf(store, player)));
			if (placed == nullptr) placed = store.Get<Transform>(CharacterOf(store, player));
			const auto cell = placed == nullptr ? std::nullopt : space.OwnerOf(placed->Frame.Position);
			if (cell && cells.contains(*cell)) cells[*cell].Players++;
		});
		if (all <= 0.0f) return;
		for (auto &[unit, cell] : cells) {
			cell.Resting = ran[unit] == 0.0f;
			float &cost = subtrees->Costs.try_emplace(unit, ran[unit]).first->second;
			cost += (ran[unit] - cost) * LATEST;
			cell.Milliseconds = milliseconds * std::min(cost / all, 1.0f);
			const auto beside = [&](const std::optional<CellCoordinate> &next) {
				if (!next) return;
				const uint32_t owner = shard->Table.OwnerOf(*next, space).Shard;
				if (owner != shard->Shard) cell.Beside |= uint64_t{1} << owner;
			};
			const auto box = space.BoundsOf(unit);
			if (!box) continue;
			// Just past the middle of each side.
			const core::Vector3 middle = (box->Minimum + box->Maximum) * 0.5f;
			for (int axis = 0; axis < 6; axis++) {
				core::Vector3 past = middle;
				(axis / 2 == 0	 ? past.X
				 : axis / 2 == 1 ? past.Y
								 : past.Z) = axis % 2 == 0 ? (axis / 2 == 0	  ? box->Maximum.X
															  : axis / 2 == 1 ? box->Maximum.Y
																			  : box->Maximum.Z) +
																 0.5f
														   : (axis / 2 == 0	  ? box->Minimum.X
															  : axis / 2 == 1 ? box->Minimum.Y
																			  : box->Minimum.Z) -
																 0.5f;
				beside(space.OwnerOf(past));
			}
			if (cell.Beside != 0) out.Cells.push_back(cell);
		}
		std::ranges::sort(out.Cells, [](const world::CellLoad &left, const world::CellLoad &right) {
			return std::tuple(-left.Milliseconds, left.Unit) < std::tuple(-right.Milliseconds, right.Unit);
		});
		if (out.Cells.size() > world::cell_balance_limits::CELLS)
			out.Cells.resize(world::cell_balance_limits::CELLS);
	}

	bool RestsInCell(const ecs::Store &store, Entity row) {
		if (store.Has<ShardGhost>(row)) return true;
		const auto *subtrees = store.Resource<SimulatedSubtrees>();
		if (subtrees == nullptr) return false;
		if (const auto *const owner = OwnerOf(*subtrees, row))
			return subtrees->Subtrees[owner->second].Resting == 1;
		const auto *shard = store.Resource<WorldShard>();
		return shard != nullptr && !shard->IsHome() &&
			   std::ranges::find(subtrees->Lasting, row) != subtrees->Lasting.end();
	}

	void WakeEveryCell(ecs::Store &store) {
		if (auto *activities = store.ResourceMutable<CellActivities>()) {
			for (CellActivity &cell : activities->Cells) {
				if (cell.Ring == CellRing::Stored) (void)Unstore(store, cell);
			}
			store.RemoveResource<CellActivities>();
		}
		if (store.HasResource<SimulatedSubtrees>()) store.RemoveResource<SimulatedSubtrees>();
		std::vector<Entity> resting;
		store.Each<const Suspended>([&](Entity row, const Suspended &) { resting.push_back(row); });
		for (const Entity row : resting)
			store.Remove<Suspended>(row);
	}

	namespace {
		// Whether a player has a body no step has seen, so it runs or rests from its first
		// tick on.
		bool HasNewBody(const ecs::Store &store) {
			const auto *subtrees = store.Resource<SimulatedSubtrees>();
			if (subtrees == nullptr) return false;
			bool isNew = false;
			CellStep::EachPlayer(store, [&](Entity player) {
				const Entity root = StreamedRootOf(store, CharacterOf(store, player));
				isNew = isNew || (root != NULL_ENTITY &&
								  !std::ranges::binary_search(
									  subtrees->Subtrees, root.Id, {}, [](const SimulatedSubtree &subtree) {
										  return subtree.Root.Id;
									  }
								  ));
			});
			return isNew;
		}
	}

	void StepCellSimulation(ecs::Store &store, const CellSimulationHost &host) {
		const bool active = store.HasResource<CellActivities>();
		const auto *row = store.Get<StreamingSettings>(WorldStreamingServiceOf(store));
		if (!active && (row == nullptr || !row->Enabled)) return;
		if (const auto *replica = store.Resource<world::Replica>(); replica != nullptr && replica->Active)
			return;
		// A shard that was just opened closes its borders at once.
		const bool sharded = store.HasResource<WorldShard>();
		if (store.Time().Tick % CELL_SIMULATION_INTERVAL != 0 && (active || !sharded) &&
			!(sharded && HasNewBody(store)))
			return;
		ExpireStreamingLeases(store);
		ENGINE_PROFILE_CAT("scene.StepCellSimulation", core::ProfileCategory::ECS);

		if (!store.HasResource<SimulatedSubtrees>()) store.SetResource(SimulatedSubtrees{});
		SimulatedSubtrees subtrees = std::move(*store.ResourceMutable<SimulatedSubtrees>());
		RefreshIndex(store, subtrees);
		const StreamingSettings settings = StreamingSettingsOf(store);
		StreamingRegions regions = SettleRegions(store, subtrees);
		if (!sharded && (!settings.Enabled || !AnyCellMayRest(settings, store, subtrees.Index, regions))) {
			if (active) {
				WakeEveryCell(store);
			} else {
				// Only the index is kept, so the next look costs one compare.
				subtrees.Taken = {};
				*store.ResourceMutable<SimulatedSubtrees>() = std::move(subtrees);
			}
			return;
		}

		CellActivities activities;
		if (active) activities = std::move(*store.ResourceMutable<CellActivities>());
		CellStep step{store, subtrees, activities, host, settings, std::move(regions)};
		AppendSimulationInterest(store, settings, host.Viewed, step.Sources);
		AppendShardVisitors(store, step.Sources);
		step.Ask();
		(void)step.Regroup();
		RefreshSubtrees(store, subtrees);
		step.Occupy();
		step.Measure();
		step.Follow();
		if (step.Restore()) {
			RefreshSubtrees(store, subtrees);
			step.Occupy();
			step.Measure();
		}
		step.Apply();
		step.Keep();
		step.SpillLoaded();
		// Resting and waking rows moved them between tables and changed nothing
		// the lists are made from. Storing a cell did.
		if (subtrees.Taken.Parents == KeyOf(store).Parents) subtrees.Taken = KeyOf(store);
		store.SetResource(std::move(activities));
		*store.ResourceMutable<SimulatedSubtrees>() = std::move(subtrees);
		if (!step.Events.empty()) {
			const auto *said = store.Resource<StreamingEvents>();
			PublishStreamingEvents(store, std::move(step.Events), said != nullptr && said->UnderPressure);
		}
	}

	void RegisterCellSimulationSystem(ecs::Scheduler &scheduler, const CellSimulationHost &host) {
		// Every host that streams cells gets the origin too, ahead of the cells.
		RegisterWorldOriginSystem(scheduler);
		scheduler.Add(
			"scene.regions",
			ecs::Phase::PostSimulation,
			[](ecs::Store &store) { StepPlayersAtRegions(store); },
			ecs::SystemOrder{{}, {}, {}, {"physics.contacts", "wormhole.ride"}}
		);
		scheduler.Add(
			"scene.cellSimulation",
			ecs::Phase::PreSimulation,
			[host](ecs::Store &store) { StepCellSimulation(store, host); },
			ecs::SystemOrder{
				{},
				{},
				{"scene.ownership",
				 "character.tier",
				 "character.step",
				 "character.animate",
				 "character.link",
				 "character-control",
				 "animation.root-motion"},
				{}
			}
		);
	}

	void RegisterCellSimulationComponents() {
		ecs::Components::Register<Suspended>("scene.Suspended");
		ecs::Components::Register<CellActivities>("scene.CellActivities", WriteActivities, ReadActivities);
		ecs::Components::Register<SimulatedSubtrees>(
			"scene.SimulatedSubtrees",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<SimulatedSubtrees *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
	}
}

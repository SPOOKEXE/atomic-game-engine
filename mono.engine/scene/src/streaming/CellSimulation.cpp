#include <engine/core/Bytes.hpp>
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
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/streaming/WorldShard.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>

namespace engine::scene {

	namespace {
		// Puts a stored cell's instances back, moved by however far the
		// world's origin went while they were away.
		//
		// @return False when they could not be read back, which loses them.
		bool Unstore(ecs::Store &store, const CellActivity &activity) {
			core::ByteReader reader(activity.Contents);
			std::vector<ecs::Entity> roots;
			if (!store.Unshelve(reader, roots)) {
				ENGINE_ERROR("streaming: a stored cell could not be put back and is lost");
				return false;
			}
			MoveToWorldOrigin(store, roots, {activity.Origin[0], activity.Origin[1], activity.Origin[2]});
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
			// By root id.
			std::vector<SimulatedSubtree> Subtrees;
			std::vector<Entity> Rows;
			// Each row's subtree, by row id.
			std::vector<std::pair<uint64_t, uint32_t>> Owners;
			// What simulates and is always loaded, which no cell holds.
			std::vector<Entity> Lasting;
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
			out.Subtrees.clear();
			out.Rows.clear();
			out.Owners.clear();
			out.Lasting.clear();
			std::vector<std::pair<Entity, Entity>> found;
			const auto take = [&](Entity row) {
				if (store.Has<OutsideWorld>(row)) return;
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
					if (OwnerOf(out, row) == nullptr) strays.push_back(row);
				});
				for (const Entity row : strays)
					store.Remove<Suspended>(row);
			}
			if (moved || links != out.Links) ConnectSubtrees(store, out);
			out.Taken = key;
			out.Links = links;
		}

		// Distance from a cell to a source, now or at any point it is heading to.
		float DistanceTo(const core::AABB &bounds, const world::InterestSource &source) {
			const core::AABB grown{bounds.Minimum - source.HalfExtent, bounds.Maximum + source.HalfExtent};
			core::Vector3 ahead = source.Velocity * source.HorizonSeconds;
			if (!(ahead.Dot(ahead) <= world::cell_limits::RANGE * world::cell_limits::RANGE)) ahead = {};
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

		// The streamed subtrees in each of `cells`, players' own and scenery left
		// out, by where they stand now.
		std::vector<std::vector<Entity>> ContentsOf(
			const ecs::Store &store, const world::CellGrid &grid, std::span<const CellCoordinate> cells
		) {
			std::vector<std::vector<Entity>> out(cells.size());
			std::vector<StreamedSubtree> streamed;
			CollectStreamedSubtrees(store, streamed);
			std::vector<Entity> played;
			static const ecs::ClassId players = ecs::Classes::Find(core::Name("Players"));
			store.EachChild(ServiceOf(store, players), [&](Entity player) {
				if (store.IsA(player, PlayerClass())) played.push_back(CharacterOf(store, player));
			});
			for (const StreamedSubtree &subtree : streamed) {
				if (subtree.Withheld || std::find(played.begin(), played.end(), subtree.Root) != played.end())
					continue;
				const std::optional<CellCoordinate> cell = grid.CoordinateOf(subtree.Pivot);
				if (!cell) continue;
				const auto at = std::find(cells.begin(), cells.end(), *cell);
				if (at != cells.end()) out[static_cast<size_t>(at - cells.begin())].push_back(subtree.Root);
			}
			return out;
		}

		// One step over one world.
		struct CellStep {
			ecs::Store &Store;
			SimulatedSubtrees &Subtrees;
			CellActivities &Activities;
			const CellSimulationHost &Host;
			const StreamingSettings Settings;
			const world::CellGrid Grid;
			const uint64_t Tick;
			std::vector<world::InterestSource> Sources;
			std::vector<StreamingEvent> Events;
			// The cell each subtree is in, in their order.
			std::vector<CellCoordinate> Cells;
			// Cells a moving body is about to touch.
			std::vector<CellSpan> Touched;

			const StreamingCellDeclaration *DeclarationOf(const CellCoordinate &cell) const {
				const auto at = Subtrees.Index.ByCoordinate.Find(cell);
				return at ? Store.Get<StreamingCellDeclaration>(Subtrees.Index.Rows[*at]) : nullptr;
			}

			CellActivity *ActivityOf(const CellCoordinate &cell) const {
				return const_cast<CellActivity *>(Activities.Find(cell));
			}

			// Marks what is off the grid. No cell can have it.
			static constexpr CellCoordinate NOWHERE{std::numeric_limits<int32_t>::max(), 0, 0};

			// Whether another shard simulates what is in a cell. What is in no
			// cell is the home shard's.
			static bool IsForeign(const WorldShard &shard, const CellCoordinate &cell) {
				return cell == NOWHERE ? !shard.IsHome() : !shard.Owns(cell);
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
						return Grid.CoordinateOf(placed->Frame.Position);
				if (const auto *member = Store.Get<CellMember>(subtree.Root)) return member->Home;
				return Grid.CoordinateOf(StreamingPivotOf(Store, subtree.Root));
			}

			// Finds out where every subtree is, and keeps one entry for each cell
			// that may rest and is declared or has something in it.
			void Occupy() {
				Cells.clear();
				Cells.reserve(Subtrees.Subtrees.size());
				std::vector<CellCoordinate> known;
				for (const SimulatedSubtree &subtree : Subtrees.Subtrees) {
					const CellCoordinate cell = CellOf(subtree).value_or(NOWHERE);
					if (cell != NOWHERE && (known.empty() || known.back() != cell)) known.push_back(cell);
					Cells.push_back(cell);
				}
				for (const world::DeclaredCell &cell : Subtrees.Index.Cells)
					known.push_back(cell.Coordinate);
				std::sort(known.begin(), known.end());
				known.erase(std::unique(known.begin(), known.end()), known.end());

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
					if (stored ||
						SimulationOf(Settings, DeclarationOf(cell)) != CellSimulation::AlwaysSimulate) {
						if (was)
							kept.push_back(std::move(*held));
						else
							kept.push_back({cell, CellRing::Running, Tick, Tick});
					}
					if (was) ++held;
				}
				keep(nullptr);
				Activities.Cells = std::move(kept);
			}

			// Measures every cell against everybody, and starts or stops it.
			void Measure() {
				for (CellActivity &activity : Activities.Cells) {
					const StreamingCellDeclaration *declared = DeclarationOf(activity.Coordinate);
					const CellSpan reach = ReachOf(declared, activity.Coordinate);
					const core::AABB cell = Grid.BoundsOf(activity.Coordinate);
					const core::AABB all = Grid.BoundsOf(reach.Minimum).Union(Grid.BoundsOf(reach.Maximum));
					const bool running = activity.Ring == CellRing::Running;
					bool near = false;
					bool wanted = false;
					for (const world::InterestSource &source : Sources) {
						const float range = running ? std::min(
														  Settings.SimulationRange * LEAVE_SIMULATION,
														  std::max(source.EnterRange, source.LeaveRange)
													  )
													: std::min(Settings.SimulationRange, source.EnterRange);
						near = near || DistanceTo(cell, source) <= range;
						wanted = wanted ||
								 DistanceTo(all, source) <= std::max(source.EnterRange, source.LeaveRange);
						if (near && wanted) break;
					}
					if (wanted || near) activity.WantedTick = Tick;
					if (activity.Ring == CellRing::Stored || near == running) continue;
					activity.Ring = near ? CellRing::Running : CellRing::Resting;
					// Only a cell that is to be caught up is owed the time.
					const bool owed =
						near && SimulationOf(Settings, declared) == CellSimulation::OfflineAdvance;
					Say(activity,
						near ? StreamingEventKind::Resumed : StreamingEventKind::Suspended,
						owed ? Tick - activity.SinceTick : 0);
					activity.SinceTick = Tick;
				}
			}

			// Where the bodies that run can get to before the next step.
			void Follow() {
				Touched.clear();
				const bool stored = std::any_of(
					Activities.Cells.begin(), Activities.Cells.end(), [](const CellActivity &activity) {
						return activity.Ring == CellRing::Stored;
					}
				);
				if (!stored) return;
				const float ahead =
					static_cast<float>(CELL_SIMULATION_INTERVAL + 1) * std::max(Store.Time().Delta, 0.0f);
				const auto touch = [&](const core::Vector3 &from, const core::Vector3 &to, float around) {
					const core::Vector3 margin{around, around, around};
					const core::AABB swept{
						{std::min(from.X, to.X), std::min(from.Y, to.Y), std::min(from.Z, to.Z)},
						{std::max(from.X, to.X), std::max(from.Y, to.Y), std::max(from.Z, to.Z)}
					};
					if (const auto span = Grid.SpanOf({swept.Minimum - margin, swept.Maximum + margin}))
						Touched.push_back(*span);
				};
				Store.Query<const Motion, const Transform>().Without<Suspended, OutsideWorld>().Each(
					[&](Entity body, const Motion &motion, const Transform &placed) {
						const Bounds *size = Store.Get<Bounds>(body);
						const float radius = size == nullptr ? 0.0f : size->HalfExtent.Magnitude();
						const core::Vector3 &at = placed.Frame.Position;
						touch(at, at + motion.Linear * ahead, radius + STORED_MARGIN);
					}
				);
				// Something in a throat comes out at either mouth.
				Store.Each<const WormholeRider>([&](Entity, const WormholeRider &rider) {
					for (const Entity mouth : {rider.MouthA, rider.MouthB})
						if (const Transform *placed = Store.Get<Transform>(mouth))
							touch(
								placed->Frame.Position,
								placed->Frame.Position,
								rider.Size.Magnitude() + PORTAL_ARRIVAL_MARGIN * 2.0f
							);
				});
			}

			bool IsTouched(const CellActivity &activity) const {
				const CellSpan reach = ReachOf(DeclarationOf(activity.Coordinate), activity.Coordinate);
				return std::any_of(Touched.begin(), Touched.end(), [&](const CellSpan &span) {
					return reach.Minimum.X <= span.Maximum.X && reach.Maximum.X >= span.Minimum.X &&
						   reach.Minimum.Y <= span.Maximum.Y && reach.Maximum.Y >= span.Minimum.Y &&
						   reach.Minimum.Z <= span.Maximum.Z && reach.Maximum.Z >= span.Minimum.Z;
				});
			}

			void PutBack(CellActivity &activity) {
				(void)Unstore(Store, activity);
				activity.Ring = CellRing::Resting;
				activity.Instances = 0;
				activity.Contents = {};
				activity.WantedTick = Tick;
				Say(activity, StreamingEventKind::Activated);
			}

			// Puts back the stored cells somebody or something is about to reach.
			//
			// @return Whether the world changed.
			bool Restore() {
				bool changed = false;
				int32_t budget = Settings.ActivationsPerTick;
				for (CellActivity &activity : Activities.Cells) {
					if (activity.Ring != CellRing::Stored) continue;
					const bool urgent = IsTouched(activity) || IsClose(activity) ||
										!MayStore(SimulationOf(Settings, DeclarationOf(activity.Coordinate)));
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
				EachPlayedSubtree([&](size_t at) { runs[Subtrees.Subtrees[at].Set] = 1; });
				// A shard's borders are closed, so a set stops where any of it got out.
				if (const auto *shard = Store.Resource<WorldShard>()) {
					for (size_t at = 0; at < Cells.size(); at++)
						if (IsForeign(*shard, Cells[at])) runs[Subtrees.Subtrees[at].Set] = 0;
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

			// Calls `body` with the index of every player's own subtree.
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
						body(static_cast<size_t>(at - Subtrees.Subtrees.begin()));
				});
			}

			template <class Body> static void EachPlayer(const ecs::Store &store, Body &&body) {
				static const ecs::ClassId players = ecs::Classes::Find(core::Name("Players"));
				store.EachChild(ServiceOf(store, players), [&](Entity child) {
					if (store.IsA(child, PlayerClass())) body(child);
				});
			}

			// Takes out the cells nobody has been in range of for the grace time.
			void Keep() {
				const float delta = Store.Time().Delta > 0.0f ? Store.Time().Delta : 1.0f / 60.0f;
				const auto grace = static_cast<uint64_t>(std::ceil(Settings.GraceSeconds / delta));
				std::vector<CellActivity *> leaving;
				for (CellActivity &activity : Activities.Cells) {
					if (leaving.size() >= static_cast<size_t>(Settings.ActivationsPerTick)) break;
					if (activity.Ring != CellRing::Resting || Tick - activity.WantedTick <= grace) continue;
					const StreamingCellDeclaration *declared = DeclarationOf(activity.Coordinate);
					if (declared == nullptr || !MayStore(SimulationOf(Settings, declared))) continue;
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
				EachPlayedSubtree([&](size_t at) { split[Subtrees.Subtrees[at].Set] = 1; });

				std::vector<std::vector<Entity>> roots(leaving.size());
				std::vector<StreamedSubtree> streamed;
				CollectStreamedSubtrees(Store, streamed);
				for (const StreamedSubtree &subtree : streamed) {
					if (subtree.Withheld) continue;
					std::optional<CellCoordinate> cell;
					const auto at = std::lower_bound(
						Subtrees.Subtrees.begin(),
						Subtrees.Subtrees.end(),
						subtree.Root,
						[](const SimulatedSubtree &other, Entity id) { return other.Root.Id < id.Id; }
					);
					if (at != Subtrees.Subtrees.end() && at->Root == subtree.Root) {
						const auto index = static_cast<size_t>(at - Subtrees.Subtrees.begin());
						if (split[at->Set] != 0) continue;
						cell = Cells[index];
					} else if (const auto *member = Store.Get<CellMember>(subtree.Root)) {
						cell = member->Home;
					} else {
						cell = Grid.CoordinateOf(subtree.Pivot);
					}
					if (!cell) continue;
					for (size_t index = 0; index < leaving.size(); index++)
						if (leaving[index]->Coordinate == *cell) roots[index].push_back(subtree.Root);
				}

				std::vector<std::vector<Entity>> contents;
				if (Host.Record != nullptr) {
					std::vector<CellCoordinate> cells;
					for (const CellActivity *activity : leaving)
						cells.push_back(activity->Coordinate);
					contents = ContentsOf(Store, Grid, cells);
				}
				for (size_t index = 0; index < leaving.size(); index++) {
					CellActivity &activity = *leaving[index];
					// Nothing to take, or something that may not leave: asked again
					// after the grace time.
					activity.WantedTick = Tick;
					if (roots[index].empty()) continue;
					if (Host.Record != nullptr && !Host.Record(Store, activity.Coordinate, contents[index]))
						continue;
					size_t instances = roots[index].size();
					for (const Entity root : roots[index])
						Store.EachDescendant(root, [&](Entity) { instances++; });
					core::ByteWriter writer;
					if (!Store.Shelve(roots[index], writer)) {
						ENGINE_WARN(
							"streaming: a cell holds something that cannot be stored and stays loaded"
						);
						continue;
					}
					activity.Ring = CellRing::Stored;
					activity.Instances = static_cast<uint32_t>(instances);
					const auto bytes = writer.Bytes();
					activity.Contents.assign(bytes.begin(), bytes.end());
					const world::WorldPoint origin = world::WorldPointOf(Store, {});
					activity.Origin = {origin.X, origin.Y, origin.Z};
					Say(activity, StreamingEventKind::Deactivated);
				}
			}
		};

		bool AnyCellMayRest(
			const StreamingSettings &settings, const ecs::Store &store, const StreamingIndex &index
		) {
			if (SimulationOf(settings, nullptr) != CellSimulation::AlwaysSimulate) return true;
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
					writer.WriteUInt32(static_cast<uint32_t>(cell.Contents.size()));
					writer.WriteRaw(cell.Contents.data(), cell.Contents.size());
					for (const double axis : cell.Origin)
						writer.WriteDouble(axis);
				}
			}
		}

		void ReadActivities(core::ByteReader &reader, void *destination, size_t count) {
			// Bytes one cell takes with nothing stored.
			constexpr size_t LEAST = 3 * 4 + 1 + 2 * 8 + 2 * 4 + 3 * 8;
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
						if (!std::isfinite(axis)) reader.Fail();
					}
					if (reader.Failed()) return;
					rows[row].Cells.push_back(std::move(cell));
				}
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

	world::CellSimulation
	SimulationOf(const StreamingSettings &settings, const StreamingCellDeclaration *declared) {
		const CellSimulation world = settings.Simulation == CellSimulation::Automatic
										 ? CellSimulation::AlwaysSimulate
										 : settings.Simulation;
		if (declared == nullptr)
			return world == CellSimulation::AlwaysSimulate ? world : CellSimulation::SuspendWhenEmpty;
		if (declared->Policy != world::CellPolicy::Streamed) return CellSimulation::AlwaysSimulate;
		return declared->Simulation == CellSimulation::Automatic ? world : declared->Simulation;
	}

	bool AnythingRests(ecs::Store &store) {
		return store.HasResource<CellActivities>() && store.Query<const Suspended>().Count() != 0;
	}

	bool ReadyCellAt(ecs::Store &store, const core::Vector3 &position) {
		auto *activities = store.ResourceMutable<CellActivities>();
		const auto *subtrees = store.Resource<SimulatedSubtrees>();
		if (activities == nullptr || subtrees == nullptr) return false;
		const StreamingSettings settings = StreamingSettingsOf(store);
		const std::optional<CellCoordinate> cell = StreamingGridOf(store).CoordinateOf(position);
		if (!cell) return false;
		std::vector<StreamingEvent> events;
		for (CellActivity &activity : activities->Cells) {
			if (activity.Ring != CellRing::Stored) continue;
			const auto at = subtrees->Index.ByCoordinate.Find(activity.Coordinate);
			const auto *declared =
				at ? store.Get<StreamingCellDeclaration>(subtrees->Index.Rows[*at]) : nullptr;
			if (!ReachOf(declared, activity.Coordinate).Contains(*cell)) continue;
			(void)Unstore(store, activity);
			activity.Ring = CellRing::Resting;
			activity.Instances = 0;
			activity.Contents = {};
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
		return simulation == CellSimulation::PersistAndUnload || simulation == CellSimulation::OfflineAdvance;
	}

	bool RecordEveryCell(ecs::Store &store, CellRecorder record) {
		const auto *row = store.Get<StreamingSettings>(WorldStreamingServiceOf(store));
		if (record == nullptr || row == nullptr || !row->Enabled) return true;
		const StreamingSettings settings = StreamingSettingsOf(store);
		StreamingIndex index;
		BuildStreamingIndex(store, index);
		const auto *activities = store.Resource<CellActivities>();
		std::vector<CellCoordinate> cells;
		for (size_t at = 0; at < index.Rows.size(); at++) {
			const auto *declared = store.Get<StreamingCellDeclaration>(index.Rows[at]);
			const CellActivity *activity =
				activities == nullptr ? nullptr : activities->Find(declared->Coordinate);
			if (MayStore(SimulationOf(settings, declared)) &&
				(activity == nullptr || activity->Ring != CellRing::Stored))
				cells.push_back(declared->Coordinate);
		}
		std::sort(cells.begin(), cells.end());
		const std::vector<std::vector<Entity>> contents = ContentsOf(store, StreamingGridOf(store), cells);
		bool all = true;
		for (size_t at = 0; at < cells.size(); at++)
			all = record(store, cells[at], contents[at]) && all;
		return all;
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

	void StepCellSimulation(ecs::Store &store, const CellSimulationHost &host) {
		const bool active = store.HasResource<CellActivities>();
		const auto *row = store.Get<StreamingSettings>(WorldStreamingServiceOf(store));
		if (!active && (row == nullptr || !row->Enabled)) return;
		if (const auto *replica = store.Resource<world::Replica>(); replica != nullptr && replica->Active)
			return;
		// A shard that was just opened closes its borders at once.
		const bool sharded = store.HasResource<WorldShard>();
		if (store.Time().Tick % CELL_SIMULATION_INTERVAL != 0 && (active || !sharded)) return;
		ExpireStreamingLeases(store);
		ENGINE_PROFILE_CAT("scene.StepCellSimulation", core::ProfileCategory::ECS);

		if (!store.HasResource<SimulatedSubtrees>()) store.SetResource(SimulatedSubtrees{});
		SimulatedSubtrees subtrees = std::move(*store.ResourceMutable<SimulatedSubtrees>());
		if (const uint64_t version = StreamingDeclarationVersion(store); subtrees.Declarations != version) {
			BuildStreamingIndex(store, subtrees.Index);
			subtrees.Declarations = version;
		}
		const StreamingSettings settings = StreamingSettingsOf(store);
		if (!sharded && (!settings.Enabled || !AnyCellMayRest(settings, store, subtrees.Index))) {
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
		CellStep step{store, subtrees, activities, host, settings, StreamingGridOf(store), store.Time().Tick};
		RefreshSubtrees(store, subtrees);
		AppendSimulationInterest(store, settings, host.Viewed, step.Sources);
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

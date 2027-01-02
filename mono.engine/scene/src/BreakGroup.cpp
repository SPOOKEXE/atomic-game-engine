#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace engine::scene {
	namespace {
		using ecs::Entity;

		constexpr uint32_t OUTSIDE = UINT32_MAX;

		struct Piece {
			Entity Part;
			bool Anchored = false;
			// Named by the caller.
			bool Hit = false;
			// Has a path of links to a support, or stands by itself.
			bool Held = false;
			uint32_t Set = 0;
		};

		struct Link {
			Entity Weld;
			// Places in `Graph::Pieces`, or `OUTSIDE`.
			uint32_t A = OUTSIDE;
			uint32_t B = OUTSIDE;
			bool Enabled = false;
		};

		struct Graph {
			// By entity id.
			std::vector<Piece> Pieces;
			std::vector<Link> Links;
			bool Supported = false;

			uint32_t Find(Entity part) const {
				const auto at = std::lower_bound(
					Pieces.begin(), Pieces.end(), part, [](const Piece &piece, Entity wanted) {
						return piece.Part.Id < wanted.Id;
					}
				);
				return at != Pieces.end() && at->Part == part ? static_cast<uint32_t>(at - Pieces.begin())
															  : OUTSIDE;
			}
		};

		DestructionLimits LimitsOf(const ecs::Store &store) {
			const auto *limits = store.Resource<DestructionLimits>();
			return limits == nullptr ? DestructionLimits{} : *limits;
		}

		DestructionState &StateOf(ecs::Store &store) {
			if (store.Resource<DestructionState>() == nullptr) store.SetResource(DestructionState{});
			DestructionState &state = *store.ResourceMutable<DestructionState>();
			if (state.Tick != store.Time().Tick) {
				state.Tick = store.Time().Tick;
				state.TickPieces = 0;
			}
			return state;
		}

		// Writes one limit's line and starts counting again.
		void WriteRecord(ecs::Store &store, DestructionState &state, DestructionLimit limit) {
			DestructionRecord &record = state.Limits[static_cast<size_t>(limit)];
			const DestructionLimits limits = LimitsOf(store);
			const uint64_t tick = store.Time().Tick;
			const char *others = record.Others ? " and others" : "";
			switch (limit) {
			case DestructionLimit::Changed:
				ENGINE_INFO(
					"destruction: limits of world '{}' changed {} time(s) in ticks {} to {}; now "
					"PiecesPerTick {}, FallenPieces {}, GroupPieces {}, GroupLinks {}",
					store.Name(),
					record.Amount,
					record.First,
					record.Last,
					limits.PiecesPerTick,
					limits.FallenPieces,
					limits.GroupPieces,
					limits.GroupLinks
				);
				break;
			case DestructionLimit::GroupSize:
				ENGINE_WARN(
					"destruction: GroupPieces {} or GroupLinks {} refused {} break(s) of group {}{} in "
					"world '{}', ticks {} to {}",
					limits.GroupPieces,
					limits.GroupLinks,
					record.Amount,
					record.Subject.Id,
					others,
					store.Name(),
					record.First,
					record.Last
				);
				break;
			case DestructionLimit::FallenPieces:
				ENGINE_WARN(
					"destruction: FallenPieces {} removed {} piece(s) of group {}{} in world '{}', ticks "
					"{} to {}",
					limits.FallenPieces,
					record.Amount,
					record.Subject.Id,
					others,
					store.Name(),
					record.First,
					record.Last
				);
				break;
			case DestructionLimit::MaximumDebris:
				ENGINE_WARN(
					"destruction: MaximumDebris removed {} piece(s) of group {}{} in world '{}', ticks {} "
					"to {}",
					record.Amount,
					record.Subject.Id,
					others,
					store.Name(),
					record.First,
					record.Last
				);
				break;
			case DestructionLimit::PiecesPerTick:
				ENGINE_WARN(
					"destruction: PiecesPerTick {} put off {} piece(s) of group {}{} in world '{}', ticks "
					"{} to {}",
					limits.PiecesPerTick,
					record.Amount,
					record.Subject.Id,
					others,
					store.Name(),
					record.First,
					record.Last
				);
				break;
			case DestructionLimit::BreakReports:
				ENGINE_WARN(
					"destruction: the break report cap dropped {} report(s) of part {}{} in world '{}', "
					"ticks {} to {}",
					record.Amount,
					record.Subject.Id,
					others,
					store.Name(),
					record.First,
					record.Last
				);
				break;
			}
			record = DestructionRecord{};
			record.Written = tick;
			record.Told = true;
			state.Records++;
		}

		bool IsDue(const ecs::Store &store, const DestructionRecord &record) {
			if (record.Amount == 0) return false;
			const uint64_t tick = store.Time().Tick;
			// A tick before the last line is a world whose clock was set back.
			if (!record.Told || tick < record.Written) return true;
			// A step too long or too short to count with is a sixtieth.
			double step = static_cast<double>(store.Time().Delta);
			if (!(step >= 1e-4 && step <= 1.0)) step = 1.0 / 60.0;
			return static_cast<double>(tick - record.Written) * step >= DESTRUCTION_RECORD_SECONDS;
		}

		// Notices a change of the limits and writes what waited for its time.
		void SettleRecords(ecs::Store &store) {
			const auto *state = store.Resource<DestructionState>();
			const DestructionLimits limits = LimitsOf(store);
			if (limits != (state == nullptr ? DestructionLimits{} : state->Seen)) {
				StateOf(store).Seen = limits;
				RecordDestructionLimit(store, DestructionLimit::Changed, {}, 1);
				state = store.Resource<DestructionState>();
			}
			if (state == nullptr) return;
			for (size_t at = 0; at < DESTRUCTION_LIMIT_COUNT; at++)
				if (IsDue(store, state->Limits[at]))
					WriteRecord(store, StateOf(store), static_cast<DestructionLimit>(at));
		}

		// Reads the group's pieces and links, or answers false when there are too
		// many to walk.
		bool ReadGraph(const ecs::Store &store, Entity group, const DestructionLimits &limits, Graph &graph) {
			static const ecs::ClassId basePart = ecs::Classes::Find(core::Name("BasePart"));
			store.EachDescendant(group, [&](Entity descendant) {
				if (const auto *weld = store.Get<WeldConstraint>(descendant)) {
					if (graph.Links.size() <= limits.GroupLinks)
						graph.Links.push_back({descendant, OUTSIDE, OUTSIDE, weld->Enabled});
				} else if (store.IsA(descendant, basePart) && graph.Pieces.size() <= limits.GroupPieces) {
					graph.Pieces.push_back({descendant, !store.Has<Simulated>(descendant)});
				}
			});
			if (graph.Pieces.size() > limits.GroupPieces || graph.Links.size() > limits.GroupLinks)
				return false;
			std::sort(graph.Pieces.begin(), graph.Pieces.end(), [](const Piece &a, const Piece &b) {
				return a.Part.Id < b.Part.Id;
			});
			std::sort(graph.Links.begin(), graph.Links.end(), [](const Link &a, const Link &b) {
				return a.Weld.Id < b.Weld.Id;
			});
			for (Link &link : graph.Links) {
				const WeldConstraint &weld = *store.Get<WeldConstraint>(link.Weld);
				link.A = graph.Find(weld.Part0);
				link.B = graph.Find(weld.Part1);
				// A switched off weld to the outside still says this group is one
				// that was held up.
				if ((link.A == OUTSIDE) != (link.B == OUTSIDE)) graph.Supported = true;
			}
			return true;
		}

		void SwitchOff(ecs::Store &store, Link &link) {
			if (!link.Enabled) return;
			link.Enabled = false;
			WeldConstraint weld = *store.Get<WeldConstraint>(link.Weld);
			weld.Enabled = false;
			store.Set(link.Weld, weld);
		}

		// Marks the pieces that still stand, by joining linked pieces into sets
		// and asking which sets hold a support.
		void MarkHeld(const ecs::Store &store, Graph &graph) {
			std::vector<Piece> &pieces = graph.Pieces;
			for (uint32_t at = 0; at < pieces.size(); at++)
				pieces[at].Set = at;
			const auto root = [&](uint32_t at) {
				while (pieces[at].Set != at)
					at = pieces[at].Set = pieces[pieces[at].Set].Set;
				return at;
			};
			for (const Link &link : graph.Links) {
				if (!link.Enabled || link.A == OUTSIDE || link.B == OUTSIDE) continue;
				const uint32_t a = root(link.A), b = root(link.B);
				pieces[std::max(a, b)].Set = std::min(a, b);
			}
			std::vector<uint8_t> held(pieces.size(), graph.Supported ? 0 : 1);
			for (const Link &link : graph.Links) {
				if (!link.Enabled || (link.A == OUTSIDE) == (link.B == OUTSIDE)) continue;
				const WeldConstraint &weld = *store.Get<WeldConstraint>(link.Weld);
				if (store.Alive(link.A == OUTSIDE ? weld.Part0 : weld.Part1))
					held[root(link.A == OUTSIDE ? link.B : link.A)] = 1;
			}
			for (uint32_t at = 0; at < pieces.size(); at++)
				pieces[at].Held = held[root(at)] != 0;
		}

		BreakResult Break(ecs::Store &store, Entity group, std::span<const Entity> named, bool all) {
			BreakResult result;
			const BreakGroup *found = store.Get<BreakGroup>(group);
			if (found == nullptr) return result;
			BreakGroup policy = *found;
			const DestructionLimits limits = LimitsOf(store);
			Graph graph;
			if (!ReadGraph(store, group, limits, graph)) {
				StateOf(store).Refused++;
				RecordDestructionLimit(store, DestructionLimit::GroupSize, group, 1);
				result.Refused = true;
				return result;
			}

			policy.Fallen = policy.Fallen || all;
			for (const Entity part : named)
				if (const uint32_t at = graph.Find(part); at != OUTSIDE) graph.Pieces[at].Hit = true;
			for (Link &link : graph.Links) {
				const bool outside = link.A == OUTSIDE || link.B == OUTSIDE;
				const auto hit = [&](uint32_t at) { return at != OUTSIDE && graph.Pieces[at].Hit; };
				if (hit(link.A) || hit(link.B) || (policy.Fallen && outside)) SwitchOff(store, link);
			}
			MarkHeld(store, graph);

			std::vector<Entity> falling;
			for (const bool hit : {true, false})
				for (const Piece &piece : graph.Pieces)
					if (piece.Anchored && piece.Hit == hit && (hit || policy.Fallen || !piece.Held))
						falling.push_back(piece.Part);

			size_t inWorld = 0;
			size_t inGroup = 0;
			if (!falling.empty())
				store.Each<const FallenPiece>([&](Entity, const FallenPiece &piece) {
					inWorld++;
					inGroup += piece.Group == group ? 1 : 0;
				});
			const size_t groupRoom = static_cast<size_t>(std::max(policy.MaximumDebris, 0));
			const double step = static_cast<double>(store.Time().Delta);
			const uint64_t tick = store.Time().Tick;
			FallenPiece fallen{group, 0};
			if (policy.DebrisLifetime > 0.0f && step > 0.0)
				fallen.Expires =
					tick + 1 +
					static_cast<uint64_t>(std::ceil(static_cast<double>(policy.DebrisLifetime) / step));

			DestructionState &state = StateOf(store);
			size_t done = 0;
			size_t overWorld = 0;
			for (; done < falling.size() && state.TickPieces < limits.PiecesPerTick; done++) {
				state.TickPieces++;
				if (inWorld < limits.FallenPieces && inGroup < groupRoom) {
					// The same state transition `Anchored = false` performs.
					store.Set(falling[done], Simulated{});
					store.Set(falling[done], Motion{});
					store.Set(falling[done], fallen);
					inWorld++;
					inGroup++;
					result.Released++;
				} else {
					overWorld += inWorld >= limits.FallenPieces ? 1 : 0;
					for (Link &link : graph.Links) {
						const uint32_t at = graph.Find(falling[done]);
						if (link.A == at || link.B == at) SwitchOff(store, link);
					}
					store.DestroyInstance(falling[done]);
					result.Removed++;
				}
			}
			state.Released += result.Released;
			state.Removed += result.Removed;
			RecordDestructionLimit(store, DestructionLimit::FallenPieces, group, overWorld);
			RecordDestructionLimit(store, DestructionLimit::MaximumDebris, group, result.Removed - overWorld);
			// Counted when the wait starts, so a piece that waits long counts once.
			const bool waited = policy.Unsettled;
			policy.Unsettled = done < falling.size();
			if (!waited)
				RecordDestructionLimit(store, DestructionLimit::PiecesPerTick, group, falling.size() - done);
			if (policy != *store.Get<BreakGroup>(group)) store.Set(group, policy);
			return result;
		}
	}

	void RecordDestructionLimit(ecs::Store &store, DestructionLimit limit, Entity subject, uint64_t amount) {
		if (amount == 0) return;
		DestructionState &state = StateOf(store);
		DestructionRecord &record = state.Limits[static_cast<size_t>(limit)];
		const uint64_t tick = store.Time().Tick;
		if (record.Amount == 0) {
			record.Subject = subject;
			record.First = tick;
		}
		record.Others = record.Others || record.Subject != subject;
		record.Amount += amount;
		record.Last = tick;
		if (IsDue(store, record)) WriteRecord(store, state, limit);
	}

	BreakResult BreakPieces(ecs::Store &store, Entity group, std::span<const Entity> pieces) {
		return Break(store, group, pieces, false);
	}

	size_t ReleaseBreakGroup(ecs::Store &store, Entity group) {
		return Break(store, group, {}, true).Released;
	}

	void SettleBreakGroups(ecs::Store &store) {
		SettleRecords(store);
		std::vector<Entity> found;
		store.Each<const BreakGroup>([&](Entity group, const BreakGroup &policy) {
			if (policy.Unsettled) found.push_back(group);
		});
		const auto byId = [](Entity a, Entity b) { return a.Id < b.Id; };
		std::sort(found.begin(), found.end(), byId);
		for (const Entity group : found)
			(void)BreakPieces(store, group, {});

		found.clear();
		const uint64_t tick = store.Time().Tick;
		store.Each<const FallenPiece>([&](Entity part, const FallenPiece &piece) {
			if (piece.Expires != 0 && tick >= piece.Expires) found.push_back(part);
		});
		if (found.empty()) return;
		std::sort(found.begin(), found.end(), byId);
		size_t gone = 0;
		// One may stand below another.
		for (const Entity part : found)
			if (store.Alive(part)) {
				store.DestroyInstance(part);
				gone++;
			}
		StateOf(store).Expired += gone;
	}

	Entity BreakGroupOf(const ecs::Store &store, Entity part) {
		for (Entity at = store.ParentOf(part); at != ecs::NULL_ENTITY; at = store.ParentOf(at))
			if (store.Has<BreakGroup>(at)) return at;
		return {};
	}

	size_t BakePieces(
		ecs::Store &store, Entity group, Entity part, const uint32_t (&divisions)[3], Entity foundation
	) {
		const Collider *collider = store.Alive(part) ? store.Get<Collider>(part) : nullptr;
		const Transform *placed = store.Alive(part) ? store.Get<Transform>(part) : nullptr;
		if (!store.Alive(group) || !store.Has<BreakGroup>(group) || part == foundation ||
			collider == nullptr || placed == nullptr || collider->Shape != ShapeKind::Box)
			return 0;
		const Transform *ground = nullptr;
		if (foundation != ecs::NULL_ENTITY) {
			if (!store.Alive(foundation) || BreakGroupOf(store, foundation) == group) return 0;
			ground = store.Get<Transform>(foundation);
			if (ground == nullptr) return 0;
		}
		uint64_t count = 1;
		for (const uint32_t along : divisions) {
			if (along == 0 || along > MAXIMUM_BAKED_PIECES_PER_AXIS) return 0;
			count *= along;
		}
		if (count > MAXIMUM_BAKED_PIECES) return 0;

		const core::CFrame frame = placed->Frame;
		const core::Vector3 size = collider->Extent * 2.0f;
		const core::Vector3 cell{
			size.X / static_cast<float>(divisions[0]),
			size.Y / static_cast<float>(divisions[1]),
			size.Z / static_cast<float>(divisions[2])
		};
		for (const float along : {cell.X, cell.Y, cell.Z})
			if (!std::isfinite(along) || along <= 0.0f) return 0;

		// The axis and side on which the part faces the foundation: the face that
		// reaches furthest toward it, measured in half sizes.
		int axis = 1;
		bool high = false;
		if (ground != nullptr) {
			const core::Vector3 toward = frame.PointToObjectSpace(ground->Frame.Position);
			const auto *shape = store.Get<Collider>(foundation);
			const core::Vector3 reach = shape == nullptr ? core::Vector3{} : shape->Extent;
			// A large floor's centre may be far to the side, so its own size
			// counts as already reached.
			const float gaps[3] = {
				std::abs(toward.X) - size.X * 0.5f - reach.X,
				std::abs(toward.Y) - size.Y * 0.5f - reach.Y,
				std::abs(toward.Z) - size.Z * 0.5f - reach.Z
			};
			for (const int other : {0, 2})
				if (gaps[other] > gaps[axis]) axis = other;
			high = (axis == 0 ? toward.X : axis == 1 ? toward.Y : toward.Z) > 0.0f;
		}

		// One plain piece, without what hangs off the part.
		const Entity pattern = store.CloneInstance(part);
		if (pattern == ecs::NULL_ENTITY) return 0;
		std::vector<Entity> children;
		store.EachChild(pattern, [&](Entity child) {
			if (store.Has<Constraint>(child) || store.Has<JointInstance>(child) ||
				store.Has<WeldConstraint>(child) || store.Get<Transform>(child) != nullptr)
				children.push_back(child);
		});
		for (const Entity child : children)
			store.DestroyInstance(child);
		store.Remove<Simulated>(pattern);
		store.Remove<Motion>(pattern);
		if (Bounds *bounds = store.GetMutableImmediate<Bounds>(pattern)) bounds->HalfExtent = cell * 0.5f;
		store.GetMutableImmediate<Collider>(pattern)->Extent = cell * 0.5f;
		if (RigidBody *body = store.GetMutableImmediate<RigidBody>(pattern))
			body->Mass /= static_cast<float>(count);

		const ecs::ClassId weldClass = ecs::Classes::Find(core::Name("WeldConstraint"));
		const auto weld = [&](Entity first, Entity second) {
			const Entity link = store.CreateInstance(weldClass, "Link");
			store.Set(link, WeldConstraint{first, second});
			(void)store.SetParent(link, group);
		};
		std::vector<Entity> made;
		made.reserve(count);
		uint32_t at[3] = {};
		for (at[1] = 0; at[1] < divisions[1]; at[1]++)
			for (at[2] = 0; at[2] < divisions[2]; at[2]++)
				for (at[0] = 0; at[0] < divisions[0]; at[0]++) {
					const size_t index = made.size();
					const Entity piece = index + 1 == count ? pattern : store.CloneInstance(pattern);
					store.Set(
						piece,
						Transform{
							frame * core::CFrame{core::Vector3{
										(static_cast<float>(at[0]) + 0.5f) * cell.X - size.X * 0.5f,
										(static_cast<float>(at[1]) + 0.5f) * cell.Y - size.Y * 0.5f,
										(static_cast<float>(at[2]) + 0.5f) * cell.Z - size.Z * 0.5f,
									}}
						}
					);
					(void)store.SetParent(piece, group);
					made.push_back(piece);
					if (at[0] > 0) weld(made[index - 1], piece);
					if (at[2] > 0) weld(made[index - divisions[0]], piece);
					if (at[1] > 0) weld(made[index - size_t(divisions[0]) * divisions[2]], piece);
					if (ground != nullptr && at[axis] == (high ? divisions[axis] - 1 : 0))
						weld(piece, foundation);
				}
		store.DestroyInstance(part);
		return made.size();
	}

	void RegisterBreakComponents() {
		ecs::Components::Register<BreakLimits>("scene.BreakLimits");
		ecs::Components::Register<BreakGroup>("scene.BreakGroup");
		ecs::Components::Register<FallenPiece>("scene.FallenPiece");
		ecs::Components::Register<DestructionLimits>("scene.DestructionLimits");
		ecs::Components::Register<DestructionState>("scene.DestructionState");
	}
}

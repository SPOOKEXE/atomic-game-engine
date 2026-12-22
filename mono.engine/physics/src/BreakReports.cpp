#include "BreakReports.hpp"

#include "ContactResponseInternal.hpp"
#include "ImpulseCacheCursor.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>

#include <algorithm>
#include <cmath>

namespace engine::physics {

	namespace {
		constexpr const char *BREAK_STATE_COMPONENT = "physics.BreakReports";

		// Null for a world physics was never prepared in; see `WorldResource.hpp`
		// for why the name is asked first.
		const BreakReportState *StateOf(const ecs::Store &store) {
			static const core::Name name{BREAK_STATE_COMPONENT};
			if (!ecs::Components::Find(name).IsValid()) return nullptr;
			return store.Resource<BreakReportState>();
		}

		// What one pair did this step, before either side's limit is asked.
		struct Push {
			core::Vector3 Point;
			// From `A` toward `B`.
			core::Vector3 Normal;
			core::Vector3 RelativeVelocity;
			float Impulse = 0.0f;
		};

		Push MeasureManifolds(
			PhysicsWorld &world, size_t begin, size_t end, std::span<const ContactImpulse> impulses
		) {
			const std::span<const ContactManifold> manifolds = world.Manifolds();
			Push push;
			float deepest = -1.0f;
			for (size_t at = begin; at < end; at++)
				for (size_t index = 0; index < manifolds[at].PointCount; index++) {
					const ContactPoint &point = manifolds[at].Points[index];
					if (point.Penetration <= deepest) continue;
					deepest = point.Penetration;
					push.Point = point.Position;
					push.Normal = manifolds[at].Normal;
				}
			for (const ContactImpulse &impulse : impulses)
				push.Impulse += impulse.Normal;
			const ContactSurfaceState &surfaces = PipelineInternals::SurfaceState(world);
			if (begin == end || surfaces.ManifoldSides.size() != manifolds.size()) return push;
			const ContactSurfaceState::Sides sides = surfaces.ManifoldSides[begin];
			const auto velocity = [&](uint32_t side) {
				const PlacedCollider &placed = PlacedOf(world, surfaces.Loaded[side]);
				return placed.LinearVelocity +
					   placed.AngularVelocity.Cross(push.Point - placed.Shape.Frame.Position);
			};
			push.RelativeVelocity = velocity(sides.Second) - velocity(sides.First);
			return push;
		}

		// What `part` stands, or null when nothing is asked of it. A piece that fell
		// has broken already, and limits that are not finite or are below zero ask
		// for nothing.
		const scene::BreakLimits *LimitsOf(const ecs::Store &store, ecs::Entity part) {
			if (!store.Alive(part) || store.Has<scene::FallenPiece>(part)) return nullptr;
			const scene::BreakLimits *limits = store.Get<scene::BreakLimits>(part);
			if (limits == nullptr) return nullptr;
			for (const float value : {limits->Impulse, limits->Stress, limits->StressSeconds})
				if (!std::isfinite(value) || value < 0.0f) return nullptr;
			return limits;
		}

		// One over the mass a part moves with: its assembly's, and zero for
		// anything the solver may not move.
		float InverseMassOf(const PhysicsWorld &world, ecs::Entity part) {
			const std::span<const SolverBody> bodies = world.Bodies();
			const auto at = std::lower_bound(
				bodies.begin(), bodies.end(), part, [](const SolverBody &body, ecs::Entity id) {
					return body.Owner.Id < id.Id;
				}
			);
			if (at == bodies.end() || at->Owner != part) return 0.0f;
			const std::vector<uint32_t> &lead = PipelineInternals::Solver(world).Lead;
			const size_t index = static_cast<size_t>(at - bodies.begin());
			const SolverBody &body = index < lead.size() ? bodies[lead[index]] : *at;
			return body.Movable && body.Mass > 0.0f ? 1.0f / body.Mass : 0.0f;
		}
	}

	void RegisterBreakReportState() {
		ecs::Components::Register<BreakReportState>(
			BREAK_STATE_COMPONENT,
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *states = static_cast<BreakReportState *>(destination);
				for (size_t index = 0; index < count; index++)
					states[index] = BreakReportState{};
			}
		);
	}

	std::span<const BreakReport> BreakReports(const ecs::Store &store) {
		const BreakReportState *state = StateOf(store);
		if (state == nullptr || state->Tick != store.Time().Tick) return {};
		return state->Reports;
	}

	std::span<const BreakReport> LatestBreakReports(const ecs::Store &store) {
		const BreakReportState *state = StateOf(store);
		return state == nullptr ? std::span<const BreakReport>{} : state->Reports;
	}

	uint64_t DroppedBreakReports(const ecs::Store &store) {
		const BreakReportState *state = StateOf(store);
		return state == nullptr ? 0 : state->Dropped;
	}

	void ReportBreaks(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr || !scope.Primary || StateOf(store) == nullptr) return;
		BreakReportState &state = *store.ResourceMutable<BreakReportState>();
		const uint64_t tick = store.Time().Tick;
		if (state.Tick != tick) {
			state.Tick = tick;
			state.Reports.clear();
		}
		if (store.CountMatching<const scene::BreakLimits>() == 0) {
			state.Loads.clear();
			state.Struck.clear();
			return;
		}
		ENGINE_PROFILE_CAT("physics.report-breaks", core::ProfileCategory::Physics);

		PhysicsWorld &world = *scope.World;
		const PhysicsClock *clock = PhysicsClockOf(store);
		const uint32_t step =
			clock == nullptr ? 0 : static_cast<uint32_t>(std::max(clock->StepInTick - 1, 0));
		const float delta = PhysicsStepSeconds(store);
		const auto admit = [&](BreakReport report) {
			if (state.Reports.size() == MAXIMUM_BREAK_REPORTS) {
				if (state.Dropped++ == state.Recorded) state.DroppedPart = report.Part;
				return false;
			}
			report.Tick = tick;
			report.Step = step;
			state.Reports.push_back(report);
			return true;
		};

		using Load = BreakReportState::Load;
		using Strike = BreakReportState::Strike;
		std::vector<Load> &loads = state.LoadsNext;
		loads.clear();
		state.StruckNext.clear();
		const auto press =
			[&](ecs::Entity part, const scene::BreakLimits *limits, float force, bool resting) {
				if (limits != nullptr && limits->Stress > 0.0f)
					loads.push_back({part, force, 0.0f, false, resting});
			};

		const auto strike = [&](ecs::Entity part,
								ecs::Entity other,
								const scene::BreakLimits *limits,
								const Push &push,
								float way) {
			if (limits == nullptr || limits->Impulse <= 0.0f || push.Impulse < limits->Impulse) return;
			const Strike mark{part, other};
			if (!std::binary_search(state.Struck.begin(), state.Struck.end(), mark)) {
				BreakReport report;
				report.Part = part;
				report.Other = other;
				report.Point = push.Point;
				report.Normal = push.Normal * way;
				report.Impulse = push.Impulse;
				report.Speed = push.RelativeVelocity.Magnitude();
				const float inverse = InverseMassOf(world, part) + InverseMassOf(world, other);
				if (inverse > 0.0f) report.Energy = 0.5f * report.Speed * report.Speed / inverse;
				if (!admit(report)) return;
			}
			state.StruckNext.push_back(mark);
		};

		// Every pair that pushed this step, in pair order: the solver's, and what
		// the continuous step solved inside the step.
		const std::span<const ContactManifold> manifolds = world.Manifolds();
		const std::span<const SweptContact> swept = world.SweptContacts();
		const std::vector<CandidatePair> &touching = PipelineInternals::TouchingLast(world);
		ImpulseCacheCursor impulses{world.Impulses()};
		size_t at = 0, hit = 0, resting = 0;
		const auto rest = [&](const CandidatePair *limit) {
			for (; resting < touching.size() && (limit == nullptr || touching[resting] < *limit); resting++)
				for (const ecs::Entity part : {touching[resting].A, touching[resting].B})
					press(part, LimitsOf(store, part), 0.0f, true);
		};
		while (at < manifolds.size() || hit < swept.size()) {
			CandidatePair pair;
			const bool solved = at < manifolds.size();
			if (solved) pair = CandidatePair{manifolds[at].A, manifolds[at].B};
			if (hit < swept.size()) {
				const CandidatePair other{swept[hit].A, swept[hit].B};
				if (!solved || other < pair) pair = other;
			}
			const size_t first = at;
			while (at < manifolds.size() && manifolds[at].A == pair.A && manifolds[at].B == pair.B)
				at++;
			const SweptContact *inside =
				hit < swept.size() && swept[hit].A == pair.A && swept[hit].B == pair.B ? &swept[hit++]
																					   : nullptr;
			rest(&pair);
			if (resting < touching.size() && touching[resting] == pair) resting++;
			if (first < at && manifolds[first].Trigger) continue;
			// A filter that ended the pair may have taken a part with it.
			const auto *limitsA = LimitsOf(store, pair.A);
			const auto *limitsB = LimitsOf(store, pair.B);
			if (limitsA == nullptr && limitsB == nullptr) continue;
			Push push = MeasureManifolds(world, first, at, impulses.Pair(pair.A, pair.B));
			if (inside != nullptr) {
				push.Point = inside->Point;
				push.Normal = inside->Normal;
				push.RelativeVelocity = inside->RelativeVelocity;
				push.Impulse += inside->NormalImpulse;
			}
			strike(pair.A, pair.B, limitsA, push, -1.0f);
			strike(pair.B, pair.A, limitsB, push, 1.0f);
			press(pair.A, limitsA, push.Impulse / delta, false);
			press(pair.B, limitsB, push.Impulse / delta, false);
		}
		rest(nullptr);
		// And the pairs no step looks at, of the parts that were loaded.
		const PairLinks &still = PipelineInternals::Solver(world).Rest.Pairs;
		for (const Load &load : state.Loads)
			if (still.Holds(load.Part) && store.Alive(load.Part))
				press(load.Part, LimitsOf(store, load.Part), 0.0f, true);
		std::sort(state.StruckNext.begin(), state.StruckNext.end());
		state.Struck.swap(state.StruckNext);

		for (const JointRecord &joint : PipelineInternals::Solver(world).Records)
			for (const ecs::Entity part : {joint.Part0, joint.Part1})
				if (part != ecs::NULL_ENTITY && store.Alive(part))
					press(part, LimitsOf(store, part), joint.Force, false);

		// One row per part. A stable sort keeps the sums in pair order, so they
		// are the same bits every run.
		std::stable_sort(loads.begin(), loads.end(), [](const Load &a, const Load &b) {
			return a.Part.Id < b.Part.Id;
		});
		size_t kept = 0;
		size_t last = 0;
		for (size_t begin = 0; begin < loads.size();) {
			Load load = loads[begin];
			size_t end = begin + 1;
			for (; end < loads.size() && loads[end].Part == load.Part; end++) {
				load.Force += loads[end].Force;
				load.Resting = load.Resting || loads[end].Resting;
			}
			begin = end;
			while (last < state.Loads.size() && state.Loads[last].Part.Id < load.Part.Id)
				last++;
			const bool known = last < state.Loads.size() && state.Loads[last].Part == load.Part;
			if (known && load.Resting) load.Force = std::max(load.Force, state.Loads[last].Force);
			const scene::BreakLimits &limits = *store.Get<scene::BreakLimits>(load.Part);
			if (load.Force >= limits.Stress) {
				load.Seconds = delta + (known ? state.Loads[last].Seconds : 0.0f);
				load.Told = known && state.Loads[last].Told;
				// Half a step of slack, so a sum of steps reaches the time it
				// should whatever the step's rounding.
				if (!load.Told && load.Seconds >= limits.StressSeconds - delta * 0.5f) {
					BreakReport report;
					report.Part = load.Part;
					report.Kind = BreakReportKind::Stress;
					report.Force = load.Force;
					report.Seconds = load.Seconds;
					load.Told = admit(report);
				}
			}
			loads[kept++] = load;
		}
		loads.resize(kept);
		state.Loads.swap(loads);
	}

	void ApplyDestruction(ecs::Store &store) {
		if (store.AdoptOnly()) return;
		scene::SettleBreakGroups(store);
		if (const BreakReportState *state = StateOf(store);
			state != nullptr && state->Dropped != state->Recorded) {
			BreakReportState &told = *store.ResourceMutable<BreakReportState>();
			const uint64_t dropped = told.Dropped - told.Recorded;
			told.Recorded = told.Dropped;
			scene::RecordDestructionLimit(
				store, scene::DestructionLimit::BreakReports, told.DroppedPart, dropped
			);
		}
		const std::span<const BreakReport> reports = BreakReports(store);
		if (reports.empty()) return;
		ENGINE_PROFILE_CAT("physics.destruction", core::ProfileCategory::Physics);

		// Copied, because breaking a piece may run an observer.
		struct Broken {
			ecs::Entity Group;
			BreakReport Report;
			bool Standing = false;
		};
		std::vector<Broken> broken;
		for (const BreakReport &report : reports) {
			if (!store.Alive(report.Part)) continue;
			const ecs::Entity group = scene::BreakGroupOf(store, report.Part);
			if (group == ecs::NULL_ENTITY || !store.Get<scene::BreakGroup>(group)->Automatic) continue;
			broken.push_back({group, report, !store.Has<scene::Simulated>(report.Part)});
		}
		std::stable_sort(broken.begin(), broken.end(), [](const Broken &a, const Broken &b) {
			return a.Group.Id < b.Group.Id;
		});
		std::vector<ecs::Entity> parts;
		for (size_t begin = 0; begin < broken.size();) {
			size_t end = begin;
			parts.clear();
			for (; end < broken.size() && broken[end].Group == broken[begin].Group; end++)
				parts.push_back(broken[end].Report.Part);
			(void)scene::BreakPieces(store, broken[begin].Group, parts);
			begin = end;
		}
		for (const Broken &one : broken) {
			const BreakReport &report = one.Report;
			if (!one.Standing || report.Kind != BreakReportKind::Impact || !store.Alive(report.Part) ||
				!store.Has<scene::Simulated>(report.Part))
				continue;
			(void)ApplyImpulse(store, report.Part, report.Normal * report.Impulse);
			const core::Vector3 left = LinearVelocity(store, report.Part);
			if (const float speed = left.Magnitude(); speed > report.Speed && speed > 0.0f)
				(void)SetLinearVelocity(store, report.Part, left * (report.Speed / speed));
		}
	}
}

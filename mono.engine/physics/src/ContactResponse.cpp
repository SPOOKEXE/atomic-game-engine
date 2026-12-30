#include "ContactResponseInternal.hpp"
#include "PipelineInternals.hpp"
#include "RootScope.hpp"
#include "WorldResource.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <tuple>

namespace engine::physics {

	namespace {
		using scene::CombineMode;

		// Colliders and manifolds per worker. A collider costs three component
		// reads and a manifold two square roots and a search.
		constexpr size_t SURFACE_GRAIN = 512;

		// Manifolds per worker of the walks that find their colliders.
		constexpr size_t SOURCE_GRAIN = 1024;

		// How close to a platform's up axis a contact must point to land on it:
		// sixty degrees, so a capsule's round foot on an edge still lands.
		constexpr float ONE_WAY_FACING = 0.5f;

		// A mover rising no faster than this counts as standing.
		constexpr float ONE_WAY_RISE = 0.05f;

		// Overlap allowed beyond what one step's fall explains, in metres.
		constexpr float ONE_WAY_DEPTH = 0.05f;

		float Combined(CombineMode mode, float a, float b) {
			switch (mode) {
			case CombineMode::GeometricMean:
				return std::sqrt(std::max(a * b, 0.0f));
			case CombineMode::Average:
				return (a + b) * 0.5f;
			case CombineMode::Minimum:
				return std::min(a, b);
			case CombineMode::Maximum:
				return std::max(a, b);
			case CombineMode::Multiply:
				return a * b;
			}
			return std::max(a, b);
		}

		// The mode two surfaces' claims on one coefficient settle on.
		CombineMode Claimed(
			const ContactSurface &a,
			const ContactSurface &b,
			scene::CombineRule ContactSurface::*claim,
			CombineMode fallback
		) {
			const bool claimsA = a.TextOrder != ContactSurface::NO_CLAIM;
			const bool claimsB = b.TextOrder != ContactSurface::NO_CLAIM;
			if (!claimsA && !claimsB) return fallback;
			if (!claimsA) return (b.*claim).Mode;
			if (!claimsB) return (a.*claim).Mode;
			const scene::CombineRule ruleA = a.*claim;
			const scene::CombineRule ruleB = b.*claim;
			if (ruleA.Priority != ruleB.Priority)
				return ruleA.Priority > ruleB.Priority ? ruleA.Mode : ruleB.Mode;
			return a.TextOrder <= b.TextOrder ? ruleA.Mode : ruleB.Mode;
		}

		// Whether a rule's `Second` is the second of two surfaces. When both
		// answer to it, the collider that cannot move is the platform.
		bool PlatformIsSecond(
			const scene::ContactRule &rule,
			const ContactSurface &first,
			const ContactSurface &second,
			bool firstFixed
		) {
			const bool groups = rule.Match == scene::ContactMatch::Group;
			const bool firstAnswers = (groups ? first.Group : first.Material) == rule.Second;
			const bool secondAnswers = (groups ? second.Group : second.Material) == rule.Second;
			if (firstAnswers && secondAnswers) return !firstFixed;
			return secondAnswers;
		}

		core::Vector3 VelocityAt(const PlacedCollider &placed, const core::Vector3 &point) {
			return placed.LinearVelocity + placed.AngularVelocity.Cross(point - placed.Shape.Frame.Position);
		}

		// Whether a pair arriving at a one-way platform lands on it.
		//
		// @param towardMover The contact's normal, turned to leave the platform.
		bool LandsOn(
			const PlacedCollider &platform,
			const PlacedCollider &mover,
			const core::Vector3 &towardMover,
			const core::Vector3 &point,
			float penetration,
			float deltaSeconds
		) {
			const core::Vector3 up = platform.Shape.Frame.UpVector();
			if (towardMover.Dot(up) < ONE_WAY_FACING) return false;
			const float rise = (VelocityAt(mover, point) - VelocityAt(platform, point)).Dot(up);
			if (rise > ONE_WAY_RISE) return false;
			return penetration <= ONE_WAY_DEPTH + std::max(-rise, 0.0f) * deltaSeconds;
		}

		const OneWayPair *FindOneWay(const std::vector<OneWayPair> &pairs, ecs::Entity a, ecs::Entity b) {
			const auto found = std::lower_bound(
				pairs.begin(), pairs.end(), CandidatePair{a, b}, [](const auto &row, auto &pair) {
					return CandidatePair{row.A, row.B} < pair;
				}
			);
			return found != pairs.end() && found->A == a && found->B == b ? &*found : nullptr;
		}

		const ColliderRecord &RecordOf(const PhysicsWorld &world, uint32_t source) {
			return (source & CandidateSource::STATIC) != 0
					   ? PipelineInternals::StaticRecords(world)[source & ~CandidateSource::STATIC]
					   : PipelineInternals::DynamicRecords(world)[source];
		}

		// Walks manifolds and the broad phase's pairs together, both in pair
		// order, and calls `visit(manifold index, source)` on workers.
		template <class Visit>
		void EachSource(PhysicsWorld &world, const std::vector<ContactManifold> &manifolds, Visit &&visit) {
			const std::vector<CandidatePair> &pairs = PipelineInternals::Pairs(world);
			const std::vector<CandidateSource> &sources = PipelineInternals::PairSources(world);
			parallel::Jobs::For(
				manifolds.size(),
				SOURCE_GRAIN,
				[&](size_t begin, size_t end) {
					const CandidatePair first{manifolds[begin].A, manifolds[begin].B};
					auto pair = static_cast<size_t>(
						std::lower_bound(pairs.begin(), pairs.end(), first) - pairs.begin()
					);
					for (size_t at = begin; at < end; at++) {
						while (pairs[pair].A != manifolds[at].A || pairs[pair].B != manifolds[at].B)
							pair++;
						visit(at, sources[pair]);
					}
				},
				SOURCE_GRAIN * 2
			);
		}

		// Takes out the rows `passing` marks from a list parallel to it.
		template <class Row> void Compact(std::vector<Row> &rows, const std::vector<uint8_t> &passing) {
			size_t kept = 0;
			for (size_t at = 0; at < rows.size(); at++)
				if (passing[at] == 0) rows[kept++] = rows[at];
			rows.resize(kept);
		}
	}

	ContactResponse
	CombineSurfaces(const ContactSurface &a, const ContactSurface &b, const core::Vector3 &normal) {
		const CombineMode friction =
			Claimed(a, b, &ContactSurface::FrictionCombine, CombineMode::GeometricMean);
		const CombineMode restitution =
			Claimed(a, b, &ContactSurface::RestitutionCombine, CombineMode::Maximum);
		const CombineMode rolling = Claimed(a, b, &ContactSurface::RollingCombine, CombineMode::Maximum);

		ContactResponse response;
		response.DynamicFriction = Combined(friction, a.DynamicFriction, b.DynamicFriction);
		response.StaticFriction =
			std::max(Combined(friction, a.StaticFriction, b.StaticFriction), response.DynamicFriction);
		response.Restitution = Combined(restitution, a.Restitution, b.Restitution);
		response.RollingResistance = Combined(rolling, a.RollingResistance, b.RollingResistance);
		const core::Vector3 slide = a.Velocity - b.Velocity;
		response.TangentVelocity = slide - normal * slide.Dot(normal);
		return response;
	}

	void CompiledContactRules::Compile(const scene::SurfaceTable &table) {
		Source = table;
		Rows.clear();
		Rules.clear();
		NamesGroups = false;
		CanPass = false;

		for (const scene::SurfaceRow &row : table.Rows)
			Rows.push_back(Row{row.Material.Id(), 0, row.Properties});
		std::vector<uint32_t> byText(table.Rows.size());
		for (uint32_t at = 0; at < byText.size(); at++)
			byText[at] = at;
		std::sort(byText.begin(), byText.end(), [&](uint32_t left, uint32_t right) {
			return table.Rows[left].Material.Text() < table.Rows[right].Material.Text();
		});
		for (uint32_t order = 0; order < byText.size(); order++)
			Rows[byText[order]].TextOrder = order;
		std::sort(Rows.begin(), Rows.end(), [](const Row &left, const Row &right) {
			return left.Material < right.Material;
		});

		for (uint32_t order = 0; order < table.Rules.size(); order++) {
			const scene::ContactRule &rule = table.Rules[order];
			// An invalid `First` has the id `ANYTHING`.
			const uint32_t first = rule.First.Id();
			const uint32_t second = rule.Second.Id();
			Rules.push_back(Rule{rule.Match, std::min(first, second), std::max(first, second), order});
			NamesGroups = NamesGroups || rule.Match == scene::ContactMatch::Group;
			CanPass = CanPass || !rule.Enabled || rule.OneWay;
		}
		std::sort(Rules.begin(), Rules.end(), [](const Rule &left, const Rule &right) {
			return std::tie(left.Match, left.Low, left.High) < std::tie(right.Match, right.Low, right.High);
		});
	}

	const CompiledContactRules::Row *CompiledContactRules::FindRow(core::Name material) const {
		if (!material.IsValid()) return nullptr;
		const auto found =
			std::lower_bound(Rows.begin(), Rows.end(), material.Id(), [](const Row &row, uint32_t wanted) {
				return row.Material < wanted;
			});
		return found != Rows.end() && found->Material == material.Id() ? &*found : nullptr;
	}

	const scene::ContactRule *
	CompiledContactRules::Find(const ContactSurface &a, const ContactSurface &b) const {
		if (Rules.empty()) return nullptr;
		const auto find = [&](scene::ContactMatch match, uint32_t low, uint32_t high) -> const Rule * {
			const auto key = std::tuple{match, low, high};
			const auto found =
				std::lower_bound(Rules.begin(), Rules.end(), key, [](const Rule &rule, const auto &wanted) {
					return std::tie(rule.Match, rule.Low, rule.High) < wanted;
				});
			const bool here = found != Rules.end() && std::tie(found->Match, found->Low, found->High) == key;
			return here ? &*found : nullptr;
		};
		const auto among = [&](scene::ContactMatch match, core::Name first, core::Name second) {
			const Rule *best = nullptr;
			if (first.IsValid() && second.IsValid())
				best = find(match, std::min(first.Id(), second.Id()), std::max(first.Id(), second.Id()));
			if (best != nullptr) return best;
			for (const core::Name name : {first, second}) {
				const Rule *one = name.IsValid() ? find(match, name.Id(), Rule::ANYTHING) : nullptr;
				if (one != nullptr && (best == nullptr || one->Order < best->Order)) best = one;
			}
			return best;
		};
		const Rule *rule = among(scene::ContactMatch::Material, a.Material, b.Material);
		if (rule == nullptr && NamesGroups) rule = among(scene::ContactMatch::Group, a.Group, b.Group);
		return rule == nullptr ? nullptr : &Source.Rules[rule->Order];
	}

	ContactResponse ResponseOf(
		const CompiledContactRules &rules,
		const ContactSurface &a,
		const ContactSurface &b,
		const core::Vector3 &normal
	) {
		ContactResponse response = CombineSurfaces(a, b, normal);
		if (const scene::ContactRule *rule = rules.Find(a, b)) {
			if (rule->Friction.has_value()) {
				response.StaticFriction = *rule->Friction;
				response.DynamicFriction = *rule->Friction;
			}
			response.Restitution = rule->Restitution.value_or(response.Restitution);
		}
		return response;
	}

	void RefreshContactRules(ecs::Store &store, const PhysicsScope &scope) {
		static const scene::SurfaceTable NOTHING;
		const scene::SurfaceTable *authored = store.Resource<scene::SurfaceTable>();
		const scene::SurfaceTable &surfaces = authored == nullptr ? NOTHING : *authored;
		CompiledContactRules &rules = PipelineInternals::SurfaceState(*scope.World).Rules;
		if (surfaces == rules.Source) return;
		ENGINE_DELTA("physics.contacts.rules");
		rules.Compile(surfaces);
		std::vector<ecs::Entity> asleep;
		for (const RestingBody &body : scope.World->Sleepers())
			if (body.Owner != ecs::NULL_ENTITY) asleep.push_back(body.Owner);
		std::sort(asleep.begin(), asleep.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
		for (const ecs::Entity body : asleep)
			if (store.Alive(body)) SetSleeping(store, body, false);
	}

	const PlacedCollider &PlacedOf(PhysicsWorld &world, uint32_t source) {
		return (source & CandidateSource::STATIC) != 0
				   ? PipelineInternals::StaticShapes(world)[source & ~CandidateSource::STATIC]
				   : PipelineInternals::DynamicShapes(world)[source];
	}

	ContactSurface SurfaceOf(
		const ecs::Store &store,
		const CompiledContactRules &rules,
		const ColliderRecord &record,
		const PlacedCollider &placed
	) {
		ContactSurface surface;
		// A row destroyed after the index was built keeps the defaults.
		if (!store.Alive(record.Owner)) return surface;
		if (const auto *named = store.Get<scene::Surface>(record.Owner)) surface.Material = named->Material;
		if (const CompiledContactRules::Row *row = rules.FindRow(surface.Material)) {
			const scene::SurfaceProperties &properties = row->Properties;
			surface.TextOrder = row->TextOrder;
			surface.DynamicFriction = properties.Friction;
			surface.StaticFriction = properties.StaticFriction.value_or(properties.Friction);
			surface.Restitution = properties.Restitution;
			surface.RollingResistance = properties.RollingResistance;
			surface.FrictionCombine = properties.FrictionCombine;
			surface.RestitutionCombine = properties.RestitutionCombine;
			surface.RollingCombine = properties.RollingCombine;
			if (properties.SurfaceVelocity != core::Vector3::Zero)
				surface.Velocity = placed.Shape.Frame.VectorToWorldSpace(properties.SurfaceVelocity);
		}
		if (const auto *physical = store.Get<scene::PhysicsProperties>(record.Owner);
			physical != nullptr && physical->Custom) {
			surface.StaticFriction = physical->Friction;
			surface.DynamicFriction = physical->Friction;
			surface.Restitution = physical->Elasticity;
		}
		if (rules.NamesGroups) {
			scene::Collider collider;
			collider.Layer = record.Layer;
			surface.Group = scene::CollisionGroupOf(store, collider);
		}
		return surface;
	}

	ContactSurface SurfaceOfCollider(const ecs::Store &store, ecs::Entity collider, ecs::Entity root) {
		static const CompiledContactRules NONE;
		const PhysicsWorld *world =
			root == ecs::NULL_ENTITY ? PreparedWorld(store) : WorldOfRoot(store, root);
		const auto *placed = store.Get<scene::Transform>(collider);
		const auto *shape = store.Get<scene::Collider>(collider);
		if (placed == nullptr || shape == nullptr) return {};
		ColliderRecord record;
		record.Owner = collider;
		record.Layer = shape->Layer;
		PlacedCollider at;
		at.Shape = ShapeInstance{placed->Frame, shape->Extent, scene::ShapeKind::Box};
		ContactSurface surface = SurfaceOf(
			store, world == nullptr ? NONE : PipelineInternals::SurfaceState(*world).Rules, record, at
		);
		surface.Group = scene::CollisionGroupOf(store, *shape);
		return surface;
	}

	bool SweepPasses(
		const ecs::Store &store,
		const PhysicsWorld &world,
		const ColliderRecord &a,
		const PlacedCollider &placedA,
		const ColliderRecord &b,
		const PlacedCollider &placedB
	) {
		const ContactSurfaceState &state = PipelineInternals::SurfaceState(world);
		const ContactSurface surfaceA = SurfaceOf(store, state.Rules, a, placedA);
		const ContactSurface surfaceB = SurfaceOf(store, state.Rules, b, placedB);
		const scene::ContactRule *rule = state.Rules.Find(surfaceA, surfaceB);
		if (rule == nullptr) return false;
		if (!rule->Enabled) return true;
		if (!rule->OneWay) return false;
		const bool ordered = a.Owner.Id < b.Owner.Id;
		if (const OneWayPair *decided =
				FindOneWay(state.OneWay, ordered ? a.Owner : b.Owner, ordered ? b.Owner : a.Owner))
			return decided->Passing;
		const bool second = PlatformIsSecond(*rule, surfaceA, surfaceB, !store.Has<scene::Motion>(a.Owner));
		const PlacedCollider &platform = second ? placedB : placedA;
		const PlacedCollider &mover = second ? placedA : placedB;
		const core::Vector3 up = platform.Shape.Frame.UpVector();
		const core::Vector3 &extent = platform.Shape.Extent;
		const float top = platform.Shape.Shape == scene::ShapeKind::Sphere ? extent.X : extent.Y;
		return (mover.LinearVelocity - platform.LinearVelocity).Dot(up) >= 0.0f ||
			   (mover.Shape.Frame.Position - platform.Shape.Frame.Position).Dot(up) < top;
	}

	void ResolveContactResponses(const ecs::Store &store, PhysicsWorld &world, float deltaSeconds) {
		ENGINE_PROFILE_CAT("physics.contact-surfaces", core::ProfileCategory::Physics);
		std::vector<ContactManifold> &manifolds = PipelineInternals::Manifolds(world);
		std::vector<ContactManifold> &speculative = PipelineInternals::SpeculativeManifolds(world);
		ContactSurfaceState &state = PipelineInternals::SurfaceState(world);
		const CompiledContactRules &rules = state.Rules;

		// Each collider a pair names once, in proxy order: the pairs mark the ones
		// they name and keep the proxies, the marked ones are numbered, and then the
		// proxies become those numbers.
		const auto slotOf = [&](uint32_t source) -> uint32_t & {
			const bool fixed = (source & CandidateSource::STATIC) != 0;
			return (fixed ? state.StaticSlots : state.DynamicSlots)[source & ~CandidateSource::STATIC];
		};
		const auto name = [&](const std::vector<ContactManifold> &list,
							  std::vector<ContactSurfaceState::Sides> &sides) {
			sides.resize(list.size());
			EachSource(world, list, [&](size_t at, const CandidateSource &source) {
				sides[at] = {source.First, source.Second};
				for (const uint32_t side : {source.First, source.Second}) {
					const std::atomic_ref<uint32_t> mark(slotOf(side));
					if (mark.load(std::memory_order_relaxed) == 0) mark.store(1, std::memory_order_relaxed);
				}
			});
		};
		const auto number = [&](std::vector<uint32_t> &slots, uint32_t fixed) {
			for (uint32_t at = 0; at < slots.size(); at++) {
				if (slots[at] == 0) continue;
				state.Loaded.push_back(at | fixed);
				slots[at] = static_cast<uint32_t>(state.Loaded.size());
			}
		};
		const auto place = [&](std::vector<ContactSurfaceState::Sides> &sides) {
			parallel::Jobs::For(
				sides.size(),
				SOURCE_GRAIN,
				[&](size_t begin, size_t end) {
					for (size_t at = begin; at < end; at++)
						sides[at] = {slotOf(sides[at].First) - 1, slotOf(sides[at].Second) - 1};
				},
				SOURCE_GRAIN * 2
			);
		};
		state.DynamicSlots.resize(PipelineInternals::DynamicRecords(world).size(), 0);
		state.StaticSlots.resize(PipelineInternals::StaticRecords(world).size(), 0);
		state.Loaded.clear();
		// A speculative contact has no friction, so its surfaces matter only to
		// a rule that may let it pass.
		std::vector<ContactSurfaceState::Sides> speculativeSides;
		name(manifolds, state.ManifoldSides);
		if (rules.CanPass) name(speculative, speculativeSides);
		number(state.DynamicSlots, 0);
		number(state.StaticSlots, CandidateSource::STATIC);
		place(state.ManifoldSides);
		place(speculativeSides);

		state.Surfaces.resize(state.Loaded.size());
		parallel::Jobs::For(
			state.Loaded.size(),
			SURFACE_GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++)
					state.Surfaces[at] = SurfaceOf(
						store, rules, RecordOf(world, state.Loaded[at]), PlacedOf(world, state.Loaded[at])
					);
			},
			SURFACE_GRAIN
		);

		if (rules.CanPass) {
			state.OneWayNext.clear();
			// Whether a pair passes, decided from its whole run of manifolds.
			const auto passes = [&](const std::vector<ContactManifold> &list,
									size_t begin,
									size_t end,
									const ContactSurfaceState::Sides &sides,
									bool touching) {
				const ContactSurface &first = state.Surfaces[sides.First];
				const ContactSurface &second = state.Surfaces[sides.Second];
				const scene::ContactRule *rule = rules.Find(first, second);
				if (rule == nullptr) return false;
				if (!rule->Enabled) return true;
				if (!rule->OneWay) return false;
				bool passing = true;
				const OneWayPair *decided =
					touching ? FindOneWay(state.OneWay, list[begin].A, list[begin].B) : nullptr;
				if (decided != nullptr) {
					passing = decided->Passing;
				} else {
					const uint32_t firstSource = state.Loaded[sides.First];
					const bool platformSecond =
						PlatformIsSecond(*rule, first, second, (firstSource & CandidateSource::STATIC) != 0);
					const PlacedCollider &placedFirst = PlacedOf(world, firstSource);
					const PlacedCollider &placedSecond = PlacedOf(world, state.Loaded[sides.Second]);
					for (size_t at = begin; at < end && passing; at++) {
						const ContactManifold &manifold = list[at];
						float depth = 0.0f;
						for (size_t point = 0; point < manifold.PointCount; point++)
							depth = std::max(depth, manifold.Points[point].Penetration);
						passing = !LandsOn(
							platformSecond ? placedSecond : placedFirst,
							platformSecond ? placedFirst : placedSecond,
							platformSecond ? -manifold.Normal : manifold.Normal,
							manifold.Points[0].Position,
							depth,
							deltaSeconds
						);
					}
				}
				if (touching) state.OneWayNext.push_back(OneWayPair{list[begin].A, list[begin].B, passing});
				return passing;
			};
			const auto mark = [&](std::vector<ContactManifold> &list,
								  std::vector<ContactSurfaceState::Sides> &sides,
								  bool touching) {
				state.Passing.assign(list.size(), 0);
				bool any = false;
				for (size_t begin = 0; begin < list.size();) {
					size_t end = begin + 1;
					while (end < list.size() && list[end].A == list[begin].A && list[end].B == list[begin].B)
						end++;
					if (passes(list, begin, end, sides[begin], touching)) {
						std::fill(state.Passing.begin() + begin, state.Passing.begin() + end, uint8_t{1});
						any = true;
					}
					begin = end;
				}
				if (!any) return;
				Compact(list, state.Passing);
				Compact(sides, state.Passing);
			};
			mark(manifolds, state.ManifoldSides, true);
			mark(speculative, speculativeSides, false);
			std::swap(state.OneWay, state.OneWayNext);
		} else {
			state.OneWay.clear();
		}

		state.Responses.resize(manifolds.size());
		parallel::Jobs::For(
			manifolds.size(),
			SURFACE_GRAIN,
			[&](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					const ContactSurface &first = state.Surfaces[state.ManifoldSides[at].First];
					const ContactSurface &second = state.Surfaces[state.ManifoldSides[at].Second];
					state.Responses[at] = ResponseOf(rules, first, second, manifolds[at].Normal);
				}
			},
			SURFACE_GRAIN
		);

		for (const uint32_t source : state.Loaded)
			slotOf(source) = 0;
	}
}

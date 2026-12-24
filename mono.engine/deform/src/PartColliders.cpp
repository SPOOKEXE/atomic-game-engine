// See `PartColliders.hpp`.

#include "PartColliders.hpp"

#include "DeformColliders.hpp"

#include <engine/core/types/AABB.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/FittedShapes.hpp>

#include <algorithm>
#include <cmath>

namespace engine::deform::detail {

	namespace {
		// How far from the particles a part's frame is remembered: as far as a
		// collider may move in a step and still be swept (Settings::SweepLimit).
		constexpr float PART_SWEEP_REACH = 20.0f;

		// A box round some particles, a margin out.
		struct Box {
			Vector3 Low, High;
		};

		// The parts that may be in reach or be remembered, by ascending id:
		// the still parts the physics index finds in a box, the moving ones
		// within a sweep's reach of one, what was in reach last step, and every
		// part written since the index was built. That last is a script's
		// move in the heartbeat, which runs after `SyncBroadphase`, or a push
		// from a cloth finished this tick. A still part further out than the
		// box is not remembered: it can only move by being written, and is
		// met where it lands on the tick it is.
		void Candidates(
			ecs::Store &store,
			const physics::PhysicsWorld *world,
			std::span<const Box> boxes,
			const std::map<uint64_t, CFrame> &last,
			std::vector<ecs::Entity> &into
		) {
			into.clear();
			// A world with no physics, or one never indexed (a test stepping
			// deform alone), has every part as a candidate.
			if (world == nullptr || world->BroadphaseChangeVersion() == 0) {
				store.Query<const scene::Transform, const scene::Collider, const scene::Bounds>().Each(
					[&](ecs::Entity entity,
						const scene::Transform &,
						const scene::Collider &,
						const scene::Bounds &) { into.push_back(entity); }
				);
			} else {
				static thread_local std::vector<ecs::Entity> found(256);
				const Vector3 sweep(PART_SWEEP_REACH, PART_SWEEP_REACH, PART_SWEEP_REACH);
				for (const Box &box : boxes) {
					const core::AABB still{box.Low, box.High}, moving{box.Low - sweep, box.High + sweep};
					spatial::QueryResult reached;
					while ((reached = physics::CollidersInBox(store, still, moving, found)).Overflowed)
						found.resize(found.size() * 2);
					into.insert(into.end(), found.begin(), found.begin() + reached.Written);
				}
				for (const auto &[id, frame] : last)
					into.push_back(ecs::Entity{id});
				if (store.ChangeVersion() != world->BroadphaseChangeVersion()) {
					for (const ecs::Entity moved : store.ChangedEntitiesOf<scene::Transform>())
						into.push_back(moved);
					for (const ecs::Entity resized : store.ChangedEntitiesOf<scene::Collider>())
						into.push_back(resized);
				}
			}
			std::sort(into.begin(), into.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
			into.erase(std::unique(into.begin(), into.end()), into.end());
		}

		bool Outside(const Vector3 &lo, const Vector3 &hi, float r, const Vector3 &low, const Vector3 &high) {
			return hi.X + r < low.X || lo.X - r > high.X || hi.Y + r < low.Y || lo.Y - r > high.Y ||
				   hi.Z + r < low.Z || lo.Z - r > high.Z;
		}

		// Whether the box from `lo` to `hi`, `r` out, meets any of `boxes`.
		bool Meets(const Vector3 &lo, const Vector3 &hi, float r, std::span<const Box> boxes) {
			for (const Box &box : boxes)
				if (!Outside(lo, hi, r, box.Low, box.High)) return true;
			return false;
		}

		// One box round all of `positions`, or with `pieces` one a piece in
		// the order of its lowest particle, each `margin` out, and none round
		// a dropped particle (`NO_PIECE`). A piece's label is its lowest
		// particle, so its box is made at that particle and every later one
		// finds it already made. A lattice's particles come in runs of one
		// piece, so the box being grown stays in locals until the label
		// changes: with each particle's box looked up, the gather ran 8 to 14%
		// more instructions on ClothBench than one box.
		void BoxesOf(
			std::span<const Vector3> positions,
			std::span<const uint32_t> pieces,
			float margin,
			std::vector<Box> &boxes
		) {
			boxes.clear();
			const Vector3 out(margin, margin, margin);
			Vector3 low = positions[0], high = low;
			auto grow = [&](const Vector3 &p) {
				low = Vector3(std::min(low.X, p.X), std::min(low.Y, p.Y), std::min(low.Z, p.Z));
				high = Vector3(std::max(high.X, p.X), std::max(high.Y, p.Y), std::max(high.Z, p.Z));
			};
			if (pieces.size() != positions.size()) {
				for (const Vector3 &p : positions)
					grow(p);
				boxes.push_back(Box{low - out, high + out});
				return;
			}
			static thread_local std::vector<uint32_t> slots;
			slots.resize(positions.size());
			// No box is open until the first particle in a piece.
			uint32_t label = NO_PIECE, open = 0;
			for (uint32_t i = 0; i < positions.size(); ++i) {
				if (pieces[i] == NO_PIECE) [[unlikely]]
					continue;
				if (pieces[i] != label) [[unlikely]] {
					if (label != NO_PIECE) boxes[open] = Box{low, high};
					label = pieces[i];
					if (label == i) {
						slots[i] = uint32_t(boxes.size());
						boxes.push_back(Box{positions[i], positions[i]});
					}
					open = slots[label];
					low = boxes[open].Low;
					high = boxes[open].High;
				}
				grow(positions[i]);
			}
			if (label != NO_PIECE) boxes[open] = Box{low, high};
			for (Box &box : boxes) {
				box.Low = box.Low - out;
				box.High = box.High + out;
			}
		}
	}

	void CollectPartColliders(
		ecs::Store &store,
		std::span<const Vector3> positions,
		const PartReach &reach,
		std::map<uint64_t, CFrame> &last,
		std::vector<Collider> &out,
		std::vector<ecs::Entity> &parts,
		float dt,
		std::span<const uint32_t> pieces
	) {
		std::map<uint64_t, CFrame> seen;
		GatherPartColliders(store, positions, reach, last, seen, out, parts, dt, pieces);
		last = std::move(seen);
	}

	void GatherPartColliders(
		ecs::Store &store,
		std::span<const Vector3> positions,
		const PartReach &reach,
		const std::map<uint64_t, CFrame> &last,
		std::map<uint64_t, CFrame> &seen,
		std::vector<Collider> &out,
		std::vector<ecs::Entity> &parts,
		float dt,
		std::span<const uint32_t> pieces,
		std::vector<uint64_t> *moving
	) {
		out.clear();
		parts.clear();
		seen.clear();
		if (positions.empty()) return;
		static thread_local std::vector<Box> boxes;
		BoxesOf(positions, pieces, reach.Margin, boxes);
		const physics::PhysicsWorld *world =
			physics::HasPhysicsWorld(store) ? physics::PhysicsWorldOfRoot(store, ecs::NULL_ENTITY) : nullptr;
		static thread_local std::vector<ecs::Entity> candidates;
		Candidates(store, world, boxes, last, candidates);
		for (const ecs::Entity entity : candidates) {
			// Most candidates are only near: where it is and how big, first.
			const scene::Transform *transform = store.Get<scene::Transform>(entity);
			const scene::Bounds *bounds = transform != nullptr ? store.Get<scene::Bounds>(entity) : nullptr;
			if (bounds == nullptr || entity == reach.Skip) continue;
			const Vector3 &c = transform->Frame.Position;
			const float r = std::sqrt(bounds->HalfExtent.MagnitudeSquared());
			const bool remembered = Meets(c, c, r + PART_SWEEP_REACH, boxes);
			// A part that was in reach last step is still swept from there.
			const auto was = last.find(entity.Id);
			const bool wasNear = was != last.end();
			// Tested over the box of where it was and where it is, so a part
			// that crossed the particles this step is not missed.
			Vector3 lo = c, hi = c;
			if (wasNear) {
				const Vector3 &p = was->second.Position;
				lo = Vector3(std::min(lo.X, p.X), std::min(lo.Y, p.Y), std::min(lo.Z, p.Z));
				hi = Vector3(std::max(hi.X, p.X), std::max(hi.Y, p.Y), std::max(hi.Z, p.Z));
			}
			const bool near = Meets(lo, hi, r, boxes);
			const bool ties = moving != nullptr && Meets(lo, hi, r + reach.Ties, boxes);
			if (!remembered && !near && !ties) continue;
			const scene::Collider *collider = store.Get<scene::Collider>(entity);
			if (collider == nullptr || collider->Trigger || store.Has<scene::OutsideWorld>(entity)) continue;
			// Remembered within a sweep's reach, so a fast part arriving next
			// step is swept from here.
			if (remembered) seen.emplace_hint(seen.end(), entity.Id, transform->Frame);
			if (ties) {
				const scene::RigidBody *body = store.Get<scene::RigidBody>(entity);
				if (body != nullptr && body->Kind == scene::BodyKind::Dynamic &&
					store.Has<scene::Simulated>(entity))
					moving->push_back(entity.Id);
			}
			if (!near) continue;
			Collider shape;
			shape.Frame = transform->Frame;
			if (wasNear && !SameFrame(was->second, transform->Frame) &&
				!Jumped(store, entity, was->second, transform->Frame, dt))
				shape.From = was->second;
			switch (collider->Shape) {
			case scene::ShapeKind::Sphere:
				shape.Shape = ColliderShape::Sphere;
				shape.Size = Vector3(collider->Extent.X, 0, 0);
				break;
			case scene::ShapeKind::Cylinder:
				// A capsule as wide as the cylinder, its caps inside the ends.
				shape.Shape = ColliderShape::Capsule;
				shape.Size =
					Vector3(collider->Extent.X, std::max(0.0f, collider->Extent.Y - collider->Extent.X), 0);
				break;
			default:
				// A hull, mesh or compound meets particles as its box.
				// `physics::ClosestPointOn` on a 6 point hull took 2.3 us a call
				// on `dev` (cloth-remake.md U6), over the 0.2 us a particle's
				// substep can spend on one shape.
				shape.Shape = ColliderShape::Box;
				shape.Size = collider->Extent;
				break;
			}
			if (const scene::RigidBody *body = reach.Push ? store.Get<scene::RigidBody>(entity) : nullptr;
				body != nullptr && body->Kind == scene::BodyKind::Dynamic &&
				store.Has<scene::Simulated>(entity)) {
				// The mass the physics moves it with, which an impulse is
				// divided by. An anchored part (no `Simulated`) keeps its
				// authored kind but never moves, so it has none.
				shape.Mass = std::max(
					scene::MassOf(
						*collider,
						*body,
						store.Get<scene::PhysicsProperties>(entity),
						scene::ColliderShapes(store),
						entity
					),
					1e-6f
				);
				// One joined to others turns with them, about a centre that is
				// not its own: left to the joints.
				shape.Turns = reach.Turns &&
							  (collider->Shape == scene::ShapeKind::Box ||
							   collider->Shape == scene::ShapeKind::Sphere) &&
							  (world == nullptr || world->RigidAssemblyRoot(entity) == ecs::NULL_ENTITY);
			}
			// A part with its own friction meets the particles with the mean of
			// the two (a slippery table, a grippy cup).
			if (const scene::PhysicsProperties *props = store.Get<scene::PhysicsProperties>(entity);
				reach.Friction && props != nullptr && props->Custom)
				shape.Friction = std::sqrt(std::max(*reach.Friction, 0.0f) * std::max(props->Friction, 0.0f));
			out.push_back(shape);
			parts.push_back(entity);
		}
	}

	bool Jumped(const ecs::Store &store, ecs::Entity part, const CFrame &from, const CFrame &to, float dt) {
		const scene::RigidBody *body = store.Get<scene::RigidBody>(part);
		if (body == nullptr || body->Kind != scene::BodyKind::Dynamic || !store.Has<scene::Simulated>(part))
			return false;
		const float carried = std::sqrt(physics::LinearVelocity(store, part).MagnitudeSquared()) * dt;
		const Vector3 moved = to.Position - from.Position;
		return std::sqrt(moved.MagnitudeSquared()) > std::max(0.5f, carried * 3.0f);
	}
}

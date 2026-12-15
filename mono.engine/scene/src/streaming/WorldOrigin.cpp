#include "../deform/SpringBones.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::scene {

	using world::WorldOrigin;
	using world::WorldPoint;

	namespace {
		using core::Vector3;
		using ecs::Entity;

		void Move(Vector3 &position, const Vector3 &delta) {
			position = position + delta;
		}
		void Move(core::CFrame &frame, const Vector3 &delta) {
			Move(frame.Position, delta);
		}

		// One row's own world-space state, by component.
		//@{
		void Move(PreviousTransform &row, const Vector3 &delta) {
			Move(row.Frame, delta);
		}
		void Move(PortalTransit &row, const Vector3 &delta) {
			row.Frame = world::ShiftedMap(row.Frame, row.Scale, delta);
		}
		void Move(ClothLattice &row, const Vector3 &delta) {
			Move(row.Origin, delta);
		}
		void Move(RagdollPose &row, const Vector3 &delta) {
			Move(row.World, delta);
		}
		void Move(WheelState &row, const Vector3 &delta) {
			Move(row.ContactPoint, delta);
		}
		void Move(SurfaceWetnessStrokes &row, const Vector3 &delta) {
			for (WetnessStroke &stroke : row.Recent)
				Move(stroke.Point, delta);
		}
		void Move(WormholeRider &row, const Vector3 &delta) {
			Move(row.Entry, delta);
		}
		void Move(WormholeTraveller &row, const Vector3 &delta) {
			// `Chart` only turns.
			Move(row.Written, delta);
			Move(row.Intended, delta);
		}
		void Move(DeformReadback &row, const Vector3 &delta) {
			for (Vector3 &position : row.Positions)
				Move(position, delta);
		}
		void Move(SkinContactState &row, const Vector3 &delta) {
			for (ContactReport &contact : row.Contacts)
				Move(contact.Point, delta);
		}
		//@}

		// `ViewportFrame` is registered by `gui`, which `scene` does not link,
		// so it is found by name.
		ecs::ClassId ViewportFrameClass() {
			return ecs::Classes::Find(core::Name("ViewportFrame"));
		}

		// `HasOwnSpace` for many rows, with each parent's answer kept.
		class OwnSpaces {
		  public:
			explicit OwnSpaces(const ecs::Store &store) : Store(store), Frame(ViewportFrameClass()) {}

			bool Holds(Entity instance) {
				if (!Frame.IsValid()) return false;
				const Entity parent = Store.ParentOf(instance);
				if (parent == ecs::NULL_ENTITY) return false;
				const auto known = Known.find(parent.Id);
				if (known != Known.end()) return known->second;
				const bool held = Store.IsA(parent, Frame) || Holds(parent);
				Known.emplace(parent.Id, held);
				return held;
			}

		  private:
			const ecs::Store &Store;
			ecs::ClassId Frame;
			std::unordered_map<uint64_t, bool> Known;
		};

		template <class Row> void MoveEach(ecs::Store &store, OwnSpaces &spaces, const Vector3 &delta) {
			size_t moved = 0;
			store.Each<Row>([&](Entity entity, Row &row) {
				if (spaces.Holds(entity)) return;
				Move(row, delta);
				moved++;
			});
			if (moved > 0) store.MarkAllChanged<Row>();
		}

		// Attachments are set rather than written in place, since the world
		// frame's readers watch for the change.
		Attachment
		Moved(const ecs::Store &store, Entity entity, const Attachment &point, const Vector3 &delta) {
			Attachment moved = point;
			Move(moved.WorldFrame, delta);
			// On nothing, its own frame is in world space.
			const Entity parent = store.ParentOf(entity);
			if (parent == ecs::NULL_ENTITY || !store.Has<Transform>(parent)) Move(moved.Frame, delta);
			return moved;
		}

		// Calls `visit` with each component above, by a value of its type.
		template <class Visitor> void EachRowType(Visitor &&visit) {
			const auto one = [&]<class Row>() { visit.template operator()<Row>(); };
			one.template operator()<PreviousTransform>();
			one.template operator()<PortalTransit>();
			one.template operator()<ClothLattice>();
			one.template operator()<RagdollPose>();
			one.template operator()<WheelState>();
			one.template operator()<SurfaceWetnessStrokes>();
			one.template operator()<WormholeRider>();
			one.template operator()<WormholeTraveller>();
			one.template operator()<DeformReadback>();
			one.template operator()<SkinContactState>();
		}

		// Where a placement goes when the origin moves the other way by `delta`,
		// and what to keep of it in double if that leaves it far behind.
		struct MovedPlacement {
			Vector3 After;
			std::optional<world::FarPlace> Far;
		};

		// @param origin The origin after the move.
		MovedPlacement MovedFrom(
			const WorldOrigin &origin,
			const world::FarPlace *kept,
			const Vector3 &position,
			const Vector3 &delta
		) {
			const WorldPoint zero = world::WorldPointOf(origin, {});
			const bool same = kept != nullptr && kept->Written == position;
			const WorldPoint at = same ? WorldPoint{kept->At[0], kept->At[1], kept->At[2]}
									   : WorldPoint{
											 zero.X + double{position.X} + double{delta.X},
											 zero.Y + double{position.Y} + double{delta.Y},
											 zero.Z + double{position.Z} + double{delta.Z},
										 };
			MovedPlacement moved{same ? world::LocalPositionOf(origin, at) : position + delta, std::nullopt};
			const float reach =
				std::max({std::abs(moved.After.X), std::abs(moved.After.Y), std::abs(moved.After.Z)});
			if (reach > world::EXACT_REACH) moved.Far = world::FarPlace{{at.X, at.Y, at.Z}, moved.After};
			return moved;
		}

		// Every placement. One the origin leaves far behind keeps where it was
		// in double, and gets it back when the origin returns, so a trip out
		// and home moves nothing.
		void MovePlacements(ecs::Store &store, OwnSpaces &spaces, const Vector3 &delta) {
			const WorldOrigin origin = world::WorldOriginOf(store);
			std::vector<std::pair<Entity, world::FarPlace>> far;
			std::vector<Entity> near;
			// Placements that did not go by exactly `delta`: where that would
			// have put them, and where they are.
			struct Restored {
				Entity Row;
				Vector3 Rounded;
				Vector3 Exact;
			};
			std::vector<Restored> restored;
			store.Each<Transform>([&](Entity entity, Transform &placement) {
				if (spaces.Holds(entity)) return;
				Vector3 &position = placement.Frame.Position;
				const auto *kept = store.Get<world::FarPlace>(entity);
				const MovedPlacement moved = MovedFrom(origin, kept, position, delta);
				const Vector3 rounded = position + delta;
				if (!(moved.After == rounded)) restored.push_back({entity, rounded, moved.After});
				position = moved.After;
				if (moved.Far)
					far.emplace_back(entity, *moved.Far);
				else if (kept != nullptr)
					near.push_back(entity);
			});
			store.MarkAllChanged<Transform>();
			for (const auto &[entity, place] : far)
				store.Set(entity, place);
			for (const Entity entity : near)
				store.Remove<world::FarPlace>(entity);
			// Copies of a placement are compared with it, so they take the
			// same bits.
			for (const Restored &row : restored) {
				const auto follow = [&](core::CFrame &copy) {
					copy.Position =
						copy.Position == row.Rounded ? row.Exact : copy.Position + (row.Exact - row.Rounded);
				};
				if (auto *previous = store.GetMutable<PreviousTransform>(row.Row)) follow(previous->Frame);
				if (auto *traveller = store.GetMutable<WormholeTraveller>(row.Row)) {
					follow(traveller->Written);
					follow(traveller->Intended);
				}
			}
		}

		// Live particles, in fixed point: a shift is whole metres, so exact.
		void MovePhysicalParticles(ecs::Store &store, const Vector3 &delta) {
			constexpr int64_t ONE = int64_t{1} << 16;
			if (auto *particles = store.ResourceMutable<PhysicalParticleWorld>()) {
				const std::array<int64_t, 3> whole{
					static_cast<int64_t>(delta.X) * ONE,
					static_cast<int64_t>(delta.Y) * ONE,
					static_cast<int64_t>(delta.Z) * ONE
				};
				for (PhysicalParticleRecord &record : particles->Records) {
					Move(record.Origin, delta);
					for (PhysicalParticle &particle : record.Particles)
						for (size_t axis = 0; axis < 3; axis++) {
							particle.Position[axis] += whole[axis];
							particle.Previous[axis] += whole[axis];
						}
				}
			}
			if (auto *log = store.ResourceMutable<ParticleCollisionLog>())
				for (ParticleCollision &collision : log->Records)
					Move(collision.Position, delta);
		}

		// Everything the scene holds in world space.
		void ShiftScene(ecs::Store &store, const Vector3 &delta) {
			OwnSpaces spaces(store);
			EachRowType([&]<class Row>() { MoveEach<Row>(store, spaces, delta); });
			MovePlacements(store, spaces, delta);
			std::vector<std::pair<Entity, Attachment>> attachments;
			store.Each<const Attachment>([&](Entity entity, const Attachment &point) {
				if (!spaces.Holds(entity))
					attachments.emplace_back(entity, Moved(store, entity, point, delta));
			});
			for (const auto &[entity, point] : attachments)
				store.Set(entity, point);

			if (auto *leases = store.ResourceMutable<StreamingLeases>())
				for (StreamingLease &lease : leases->Leases)
					Move(lease.Centre, delta);
			if (auto *intent = store.ResourceMutable<LocalMoveIntent>();
				intent != nullptr && intent->HasTransit)
				intent->TransitFrame = world::ShiftedMap(intent->TransitFrame, 1.0f, delta);
			if (auto *drawn = store.ResourceMutable<RenderPose>()) {
				Move(drawn->Frame, delta);
				drawn->TransitFrame = world::ShiftedMap(drawn->TransitFrame, drawn->TransitScale, delta);
			}
			if (auto *view = store.ResourceMutable<PresentedView>()) Move(view->Frame, delta);
			if (auto *eye = store.ResourceMutable<ViewEye>()) Move(eye->Frame, delta);
			if (auto *body = store.ResourceMutable<CameraBodyPose>()) {
				Move(body->RootFrame, delta);
				for (DrawInstance &row : body->Rows)
					Move(row.Frame, delta);
				for (core::CFrame &joint : body->Joints)
					Move(joint, delta);
			}
			MoveSpringBones(store, delta);
			MovePhysicalParticles(store, delta);
		}

		template <class Row> bool HasRow(ecs::Store &store) {
			return store.CountMatching<Row>() > 0;
		}

		// Whether a model outside the world lies so far off that its parts no
		// longer fit each other to the millimetre. A script that clones it
		// into the world would carry that along, so the origin goes no
		// further.
		bool StoredModelIsFar(ecs::Store &store) {
			OwnSpaces spaces(store);
			const ecs::ClassId model = ModelClass();
			bool found = false;
			store.Query<const world::FarPlace>().With<OutsideWorld>().Each([&](Entity entity,
																			   const world::FarPlace &) {
				const Entity parent = store.ParentOf(entity);
				if (found || parent == ecs::NULL_ENTITY) return;
				found = (store.IsA(parent, model) || store.Has<Transform>(parent)) && !spaces.Holds(entity);
			});
			return found;
		}

		// Whether a mouth leads to another world. Each world holds where the
		// other's mouth is in the other's coordinates, so neither may move.
		bool HasMouthToAnotherWorld(ecs::Store &store) {
			bool found = false;
			store.Each<const Wormhole>([&](Entity, const Wormhole &mouth) {
				found = found || mouth.DestinationWorld.IsValid();
			});
			return found;
		}

		// Where the origin should follow, and how far apart the points it
		// follows are. Nothing when there is nothing to follow.
		std::optional<std::pair<WorldPoint, double>>
		ReferenceOf(const ecs::Store &store, const WorldOrigin &origin) {
			std::vector<WorldPoint> points;
			if (const auto *leases = store.Resource<StreamingLeases>())
				for (const StreamingLease &lease : leases->Leases)
					points.push_back(world::WorldPointOf(origin, lease.Centre));
			if (points.empty())
				if (const auto *active = store.Resource<ActiveCamera>())
					if (const auto *placement = store.Get<Transform>(active->Entity))
						points.push_back(world::WorldPointOf(origin, placement->Frame.Position));
			if (points.empty()) return std::nullopt;
			WorldPoint centre;
			for (const WorldPoint &point : points) {
				centre.X += point.X;
				centre.Y += point.Y;
				centre.Z += point.Z;
			}
			const double count = static_cast<double>(points.size());
			centre = {centre.X / count, centre.Y / count, centre.Z / count};
			double spread = 0.0;
			for (const WorldPoint &point : points)
				spread = std::max(
					spread,
					std::max(
						{std::abs(point.X - centre.X),
						 std::abs(point.Y - centre.Y),
						 std::abs(point.Z - centre.Z)}
					)
				);
			return std::pair{centre, spread};
		}
	}

	bool HasOwnSpace(const ecs::Store &store, ecs::Entity instance) {
		return OwnSpaces(store).Holds(instance);
	}

	void MoveToWorldOrigin(ecs::Store &store, std::span<const ecs::Entity> roots, const WorldPoint &from) {
		const WorldOrigin origin = world::WorldOriginOf(store);
		const WorldPoint now = world::WorldPointOf(origin, {});
		const Vector3 delta{
			static_cast<float>(from.X - now.X),
			static_cast<float>(from.Y - now.Y),
			static_cast<float>(from.Z - now.Z)
		};
		if (delta == Vector3{}) return;
		OwnSpaces spaces(store);
		const auto move = [&](Entity entity) {
			if (spaces.Holds(entity)) return;
			EachRowType([&]<class Row>() {
				if (auto *row = store.GetMutable<Row>(entity)) Move(*row, delta);
			});
			if (auto *placement = store.GetMutable<Transform>(entity)) {
				const auto *kept = store.Get<world::FarPlace>(entity);
				const MovedPlacement moved = MovedFrom(origin, kept, placement->Frame.Position, delta);
				placement->Frame.Position = moved.After;
				if (moved.Far)
					store.Set(entity, *moved.Far);
				else if (kept != nullptr)
					store.Remove<world::FarPlace>(entity);
			}
			if (const auto *point = store.Get<Attachment>(entity))
				store.Set(entity, Moved(store, entity, *point, delta));
		};
		for (const Entity root : roots) {
			move(root);
			store.EachDescendant(root, move);
		}
	}

	bool FollowWorldOrigin(ecs::Store &store) {
		if (const auto *replica = store.Resource<world::Replica>(); replica != nullptr && replica->Active)
			return false;
		auto *held = store.ResourceMutable<WorldOrigin>();
		if (held == nullptr || held->RebaseDistance == 0.0f || !world::IsValid(*held)) return false;
		const auto reference = ReferenceOf(store, *held);
		if (!reference) return false;
		const auto &[centre, spread] = *reference;
		if (static_cast<float>(spread) != held->Spread) held->Spread = static_cast<float>(spread);
		if (spread > held->RebaseDistance) return false;

		const WorldPoint at = world::WorldPointOf(*held, {});
		const double distance =
			std::max({std::abs(centre.X - at.X), std::abs(centre.Y - at.Y), std::abs(centre.Z - at.Z)});
		if (!std::isfinite(distance) || distance <= held->RebaseDistance) return false;

		// To the step nearest the reference, one bounded move at a time.
		const auto stepsTo = [&](double metres, int64_t from) {
			const double nearest = std::round(metres / static_cast<double>(held->Step));
			const double bounded = std::clamp(
				nearest - static_cast<double>(from),
				static_cast<double>(-world::MAXIMUM_SHIFT_STEPS),
				static_cast<double>(world::MAXIMUM_SHIFT_STEPS)
			);
			return static_cast<int64_t>(bounded);
		};
		const std::array<int64_t, 3> steps{
			stepsTo(centre.X, held->Steps[0]),
			stepsTo(centre.Y, held->Steps[1]),
			stepsTo(centre.Z, held->Steps[2])
		};
		return world::ShiftWorldOrigin(store, steps) && steps != std::array<int64_t, 3>{};
	}

	void RegisterWorldOriginSystem(ecs::Scheduler &scheduler) {
		// Ahead of the cells and of physics, so the whole tick reads one origin.
		scheduler.Add(
			"scene.world-origin",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) { (void)FollowWorldOrigin(store); },
			ecs::SystemOrder{{}, {}, {"scene.cellSimulation", "scene.world-membership"}, {}}
		);
	}

	void RegisterWorldOriginComponents() {
		world::RegisterWorldOriginTypes();
		(void)world::RegisterOriginShift("scene", ShiftScene);
		(void)world::RegisterOriginPlace(
			core::Name("scene.Transform"),
			[](void *value, const Vector3 &delta) { Move(static_cast<Transform *>(value)->Frame, delta); }
		);
		// Clouds and rain are a function of the place, so moving the numbers
		// would move the weather.
		(void)world::RegisterOriginHold("weather", HasRow<WeatherCompute>);
		// Their state is on the device, where no shift reaches.
		(void)world::RegisterOriginHold("a device body field", HasRow<GpuBodyField>);
		(void)world::RegisterOriginHold("a device particle field", HasRow<GpuParticleField>);
		(void)world::RegisterOriginHold("a far model outside the world", StoredModelIsFar);
		(void)world::RegisterOriginHold("a wormhole to another world", HasMouthToAnotherWorld);
	}
}

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/OwnedStep.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <algorithm>

namespace engine::physics {

	namespace {
		using ecs::Entity;

		bool OlderBody(Entity a, Entity b) {
			return a.Id < b.Id;
		}

		bool Same(const scene::Transform &a, const scene::Transform &b) {
			return a.Frame.Position == b.Frame.Position && a.Frame.QuaternionX == b.Frame.QuaternionX &&
				   a.Frame.QuaternionY == b.Frame.QuaternionY && a.Frame.QuaternionZ == b.Frame.QuaternionZ &&
				   a.Frame.QuaternionW == b.Frame.QuaternionW;
		}

		bool Same(const scene::Motion &a, const scene::Motion &b) {
			return a.Linear == b.Linear && a.Angular == b.Angular;
		}

		// The bodies `player` owns, whole assemblies in id order, at most
		// `MAXIMUM_OWNED_BODIES`. Not one a platform standing character is part of,
		// which the server moves and the character's prediction follows, and not one near a planet
		// whose map is not here yet: it follows the server until there is ground to step it on.
		std::vector<Entity> OwnedBy(ecs::Store &store, Entity player, bool &full) {
			std::vector<Entity> owned;
			full = false;
			if (player == ecs::NULL_ENTITY) return owned;
			// Beside a player whose ground is still on its way there may be none, or another one.
			const auto *const rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
			if (rig != nullptr && !scene::HasEditsAround(store, rig->Root)) return owned;
			const scene::PlanetSet awaited = scene::LocalAwaitedPlanetsOf(store);
			for (const scene::OwnedAssembly &assembly : scene::OwnedAssemblies(store)) {
				if (assembly.Player != player) continue;
				const bool whole =
					std::all_of(assembly.Parts.begin(), assembly.Parts.end(), [&](Entity part) {
						const auto *hold = store.Get<scene::CharacterHold>(part);
						const auto *placed = store.Get<scene::Transform>(part);
						if (placed == nullptr) return false;
						const core::Vector3 &at = placed->Frame.Position;
						return !store.Has<scene::OutsideWorld>(part) &&
							   (hold == nullptr || hold->Kind != scene::HoldKind::Platform) &&
							   !scene::AwaitsGroundAt(awaited, {at.X, at.Y, at.Z});
					});
				if (!whole) continue;
				if (owned.size() + assembly.Parts.size() > MAXIMUM_OWNED_BODIES) {
					full = true;
					continue;
				}
				owned.insert(owned.end(), assembly.Parts.begin(), assembly.Parts.end());
			}
			// A character held in an owned seat moves with its player's intent,
			// never with a claim, so it is the server's to place.
			std::erase_if(owned, [&](Entity part) { return store.Has<scene::CharacterRoot>(part); });
			std::sort(owned.begin(), owned.end(), OlderBody);
			owned.erase(std::unique(owned.begin(), owned.end()), owned.end());
			// A body the server put to sleep arrives without `Motion`; the owner
			// may wake it.
			for (const Entity part : owned)
				if (!store.Has<scene::Motion>(part)) store.Set(part, scene::Motion{});
			return owned;
		}

		bool Holds(const std::vector<Entity> &bodies, Entity body) {
			return std::binary_search(bodies.begin(), bodies.end(), body, OlderBody);
		}

		// Whether `at` is near anywhere `state` had body `slot` lately.
		bool Remembered(const OwnedStep &state, size_t slot, const core::Vector3 &at) {
			const size_t kept = std::min(state.Filled, OWNED_HISTORY);
			for (size_t back = 1; back <= kept; back++) {
				const size_t step = (state.Steps - back) % OWNED_HISTORY;
				if ((state.History[slot * OWNED_HISTORY + step] - at).Magnitude() <= OWNED_AGREEMENT)
					return true;
			}
			return false;
		}

		// Puts the rows the last step left back over what arrived since, unless
		// what arrived is the server overruling them.
		void Reconcile(ecs::Store &store, OwnedStep &state, const std::vector<Entity> &owned) {
			bool overruled = false;
			std::vector<size_t> arrived;
			for (size_t slot = 0; slot < state.Bodies.size(); slot++) {
				const Entity body = state.Bodies[slot];
				if (!Holds(owned, body)) continue;
				const scene::Transform *placed = store.Get<scene::Transform>(body);
				const scene::Motion *moving = store.Get<scene::Motion>(body);
				if (Same(*placed, state.Placed[slot]) && Same(*moving, state.Moving[slot])) continue;
				arrived.push_back(slot);
				if (!Remembered(state, slot, placed->Frame.Position)) overruled = true;
			}
			if (overruled) {
				state.Corrections++;
				state.Filled = 0;
				return;
			}
			for (const size_t slot : arrived) {
				store.Set(state.Bodies[slot], state.Placed[slot]);
				store.Set(state.Bodies[slot], state.Moving[slot]);
			}
		}

		// Drives each owned vehicle: with the walk of `player` when they sit in
		// one of its seats, and with nobody at the wheel otherwise.
		void DriveOwned(
			ecs::Store &store, Entity player, const std::vector<Entity> &owned, const core::Vector3 &move
		) {
			Entity driven;
			if (const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player)))
				if (const auto *seat = store.Get<scene::Seat>(scene::SeatOf(store, rig->Humanoid)))
					driven = seat->Vehicle;
			std::vector<Entity> vehicles;
			store.Each<const scene::VehicleController>([&](Entity controller,
														   const scene::VehicleController &row) {
				if (Holds(owned, row.Chassis)) vehicles.push_back(controller);
			});
			// `WheelState` does not cross the wire, and a wheel without one is
			// not driven.
			std::vector<Entity> bare;
			store.Query<const scene::Constraint, const scene::VehicleWheel>()
				.Without<scene::WheelState>()
				.Each([&](Entity wheel, const scene::Constraint &joint, const scene::VehicleWheel &) {
					Entity chassis, body;
					if (scene::JointBodies(store, joint, chassis, body) && Holds(owned, chassis))
						bare.push_back(wheel);
				});
			for (const Entity wheel : bare)
				store.Set(wheel, scene::WheelState{});
			for (const Entity controller : vehicles) {
				const scene::VehicleController &row = *store.Get<scene::VehicleController>(controller);
				if (controller != driven) {
					store.Remove<scene::VehicleIntent>(controller);
					continue;
				}
				const scene::VehicleCommand command =
					scene::DriveTowards(store.Get<scene::Transform>(row.Chassis)->Frame, move);
				scene::VehicleIntent intent;
				if (const auto *held = store.Get<scene::VehicleIntent>(controller)) intent = *held;
				intent.Holder = player;
				intent.Kind = scene::DriverKind::Player;
				intent.Generation = std::max<uint32_t>(intent.Generation, 1);
				intent.Sequence++;
				intent.WrittenTick = store.Time().Tick;
				intent.Steering = command.Steering;
				intent.Throttle = command.Throttle;
				intent.Brake = command.Brake;
				intent.Handbrake = command.Handbrake;
				store.Set(controller, intent);
			}
		}

		// Gives the dynamic bodies of `owned` one tick of the world's gravity, as
		// `scene.gravity` does on the server.
		void Fall(ecs::Store &store, const std::vector<Entity> &owned) {
			scene::SyncGravityControllers(store);
			const scene::WorldGravity world = scene::WorldGravityOf(store);
			for (const Entity part : owned) {
				const scene::RigidBody *body = store.Get<scene::RigidBody>(part);
				const scene::Transform *placed = store.Get<scene::Transform>(part);
				scene::Motion *motion = store.GetMutable<scene::Motion>(part);
				if (body != nullptr && placed != nullptr && motion != nullptr &&
					body->Kind == scene::BodyKind::Dynamic)
					motion->Linear =
						motion->Linear +
						scene::WeightOf(store, world, part, placed->Frame.Position).Pull * store.Time().Delta;
			}
		}

		// Remembers the rows the step left and where each body now is.
		void Remember(ecs::Store &store, OwnedStep &state, std::vector<Entity> owned) {
			if (owned != state.Bodies) {
				state.Filled = 0;
				state.Steps = 0;
				state.History.assign(owned.size() * OWNED_HISTORY, {});
			}
			state.Bodies = std::move(owned);
			state.Placed.resize(state.Bodies.size());
			state.Moving.resize(state.Bodies.size());
			const size_t step = state.Steps % OWNED_HISTORY;
			for (size_t slot = 0; slot < state.Bodies.size(); slot++) {
				state.Placed[slot] = *store.Get<scene::Transform>(state.Bodies[slot]);
				state.Moving[slot] = *store.Get<scene::Motion>(state.Bodies[slot]);
				state.History[slot * OWNED_HISTORY + step] = state.Placed[slot].Frame.Position;
			}
			state.Steps++;
			state.Filled++;
		}
	}

	std::span<const ecs::Entity>
	StepOwned(ecs::Store &store, OwnedStep &state, ecs::Entity player, const core::Vector3 &move) {
		if (player != state.Player) state = OwnedStep{.Player = player};
		bool full = false;
		std::vector<Entity> owned = OwnedBy(store, player, full);
		if (full && !state.Overflowed)
			ENGINE_WARN(
				"physics: a player owns more than {} bodies; the rest follow the server", MAXIMUM_OWNED_BODIES
			);
		state.Overflowed = full;
		if (!owned.empty()) Reconcile(store, state, owned);
		DriveOwned(store, player, owned, move);
		Fall(store, owned);
		if (owned.empty() || !StepOnly(store, owned)) {
			state.Bodies.clear();
			state.Placed.clear();
			state.Moving.clear();
			state.Filled = 0;
			return {};
		}
		Remember(store, state, std::move(owned));
		return state.Bodies;
	}
}

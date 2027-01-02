#include "ConvexQuery.hpp"
#include "HeldCharacters.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/RigChecks.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <algorithm>

namespace engine::physics {

	namespace {
		using ecs::Entity;

		bool ByEntity(Entity a, Entity b) {
			return a.Id < b.Id;
		}

		std::string NameOf(const ecs::Store &store, Entity instance) {
			const core::Name name = store.InstanceNameOf(instance);
			return name.IsValid() ? std::string(name.Text()) : std::string("(unnamed)");
		}

		// The chassis-side part of a wheel joint, or nothing.
		Entity WheelChassis(const ecs::Store &store, Entity joint) {
			const scene::Constraint *row = store.Get<scene::Constraint>(joint);
			Entity chassis, wheel;
			if (row == nullptr || !scene::JointBodies(store, *row, chassis, wheel)) return ecs::NULL_ENTITY;
			return chassis;
		}

		// Each vehicle and the parts its chassis is joined to, by controller.
		std::vector<std::pair<Entity, std::vector<Entity>>> Vehicles(ecs::Store &store) {
			std::vector<std::pair<Entity, Entity>> controllers;
			store.Each<const scene::VehicleController>([&](Entity controller,
														   const scene::VehicleController &row) {
				controllers.emplace_back(controller, row.Chassis);
			});
			std::sort(controllers.begin(), controllers.end(), [](const auto &a, const auto &b) {
				return ByEntity(a.first, b.first);
			});
			std::vector<std::pair<Entity, std::vector<Entity>>> found;
			for (const auto &[controller, chassis] : controllers) {
				std::vector<Entity> parts;
				if (store.Alive(chassis) && store.Has<scene::Collider>(chassis))
					parts = scene::ConstrainedAssembly(store, chassis);
				if (parts.empty() && store.Alive(chassis)) parts.push_back(chassis);
				std::sort(parts.begin(), parts.end(), ByEntity);
				found.emplace_back(controller, std::move(parts));
			}
			return found;
		}

		std::vector<Entity> Wheels(ecs::Store &store) {
			std::vector<Entity> wheels;
			store.Each<const scene::Constraint, const scene::VehicleWheel>(
				[&](Entity joint, const scene::Constraint &, const scene::VehicleWheel &) {
					wheels.push_back(joint);
				}
			);
			std::sort(wheels.begin(), wheels.end(), ByEntity);
			return wheels;
		}

		Entity
		VehicleOf(const std::vector<std::pair<Entity, std::vector<Entity>>> &vehicles, Entity chassis) {
			for (const auto &[controller, parts] : vehicles)
				if (std::binary_search(parts.begin(), parts.end(), chassis, ByEntity)) return controller;
			return ecs::NULL_ENTITY;
		}

		ShapeInstance Placed(const LimbPreview &limb) {
			return ShapeInstance(limb.Frame, limb.Size * 0.5f, limb.Shape);
		}
	}

	std::vector<RigProblem> CheckVehicles(ecs::Store &store) {
		std::vector<RigProblem> problems;
		const auto vehicles = Vehicles(store);
		const std::vector<Entity> wheels = Wheels(store);
		for (const auto &[controller, parts] : vehicles) {
			const Entity chassis = store.Get<scene::VehicleController>(controller)->Chassis;
			if (!store.Alive(chassis) || !store.Has<scene::Collider>(chassis)) {
				problems.push_back({controller, NameOf(store, controller) + " has no chassis part"});
				continue;
			}
			if (!store.Has<scene::Simulated>(chassis))
				problems.push_back(
					{controller, NameOf(store, controller) + "'s chassis is anchored, so it cannot move"}
				);
			size_t joined = 0;
			float drive = 0.0f;
			for (const Entity wheel : wheels)
				if (VehicleOf(vehicles, WheelChassis(store, wheel)) == controller) {
					joined++;
					drive += std::max(store.Get<scene::VehicleWheel>(wheel)->DriveShare, 0.0f);
				}
			if (joined == 0)
				problems.push_back(
					{controller, NameOf(store, controller) + " has no wheel joined to its chassis"}
				);
			else if (drive <= 0.0f)
				problems.push_back(
					{controller, NameOf(store, controller) + " has no wheel with a drive share"}
				);
		}
		for (const Entity wheel : wheels)
			if (VehicleOf(vehicles, WheelChassis(store, wheel)) == ecs::NULL_ENTITY)
				problems.push_back({wheel, NameOf(store, wheel) + " joins no vehicle's chassis"});
		return problems;
	}

	std::vector<WheelRow> InspectWheels(ecs::Store &store) {
		const auto vehicles = Vehicles(store);
		std::vector<WheelRow> rows;
		for (const Entity wheel : Wheels(store)) {
			WheelRow row;
			row.Joint = wheel;
			row.Vehicle = VehicleOf(vehicles, WheelChassis(store, wheel));
			if (const scene::WheelState *state = store.Get<scene::WheelState>(wheel)) {
				row.Ground = state->Ground;
				row.Compression = state->Compression;
				row.Load = state->Load;
				row.SlipRatio = state->SlipRatio;
				row.SlipAngle = state->SlipAngle;
				row.SteerAngle = state->SteerAngle;
				row.SpinSpeed = state->SpinSpeed;
			}
			rows.push_back(row);
		}
		return rows;
	}

	std::vector<LimbPreview> PreviewRagdoll(const ecs::Store &store, ecs::Entity controller) {
		std::vector<LimbPreview> limbs;
		for (const scene::RagdollLimbUse &use : scene::RagdollLimbs(store, controller)) {
			LimbPreview limb;
			limb.Bone = use.Bone;
			limb.Joint = scene::ResolveBone(store, use.Bone);
			limb.Frame = limb.Joint * use.Limb.Offset;
			limb.Size = use.Limb.Size;
			limb.Shape = use.Limb.Shape;
			limb.Parent = limbs.empty() ? 0 : use.Parent;
			if (!limbs.empty()) {
				limb.LowerAngles = use.Limb.LowerAngles;
				limb.UpperAngles = use.Limb.UpperAngles;
			}
			limbs.push_back(limb);
		}
		return limbs;
	}

	std::vector<RigProblem> CheckRagdolls(ecs::Store &store) {
		std::vector<Entity> controllers;
		store.Each<const scene::RagdollController>([&](Entity controller, const scene::RagdollController &) {
			controllers.push_back(controller);
		});
		std::sort(controllers.begin(), controllers.end(), ByEntity);
		std::vector<RigProblem> problems;
		for (const Entity controller : controllers) {
			const std::string name = NameOf(store, controller);
			const Entity humanoid = scene::RagdollHumanoid(store, controller);
			if (humanoid == ecs::NULL_ENTITY) {
				problems.push_back({controller, name + " is not on a character"});
				continue;
			}
			const std::vector<scene::RagdollLimbUse> used = scene::RagdollLimbs(store, controller);
			std::vector<Entity> authored;
			store.EachChild(controller, [&](Entity child) {
				if (store.Has<scene::RagdollLimb>(child)) authored.push_back(child);
			});
			for (const Entity child : authored) {
				const scene::RagdollLimb &limb = *store.Get<scene::RagdollLimb>(child);
				const bool taken = std::any_of(used.begin(), used.end(), [&](const auto &use) {
					return use.Limb.Bone == limb.Bone;
				});
				if (!taken)
					problems.push_back(
						{child,
						 NameOf(store, child) +
							 " is left out: its bone is not on the rig, or it hangs from a "
							 "limb that is not"}
					);
				const core::Vector3 &low = limb.LowerAngles, &high = limb.UpperAngles;
				if (low.X > high.X || low.Y > high.Y || low.Z > high.Z)
					problems.push_back({child, NameOf(store, child) + " has a lower limit above its upper"});
			}
			if (used.empty()) {
				problems.push_back(
					{controller, name + " makes no limbs: the character has no rig to hang them on"}
				);
				continue;
			}

			const std::vector<LimbPreview> limbs = PreviewRagdoll(store, controller);
			for (size_t first = 0; first < limbs.size(); first++)
				for (size_t second = first + 1; second < limbs.size(); second++) {
					if (limbs[second].Parent == first || limbs[first].Parent == second) continue;
					const core::Name &a = used[first].Limb.Group, &b = used[second].Limb.Group;
					if (a.IsValid() && a == b) continue;
					if (!ClosestPoints(Placed(limbs[first]), Placed(limbs[second])).Overlapping) continue;
					problems.push_back(
						{controller,
						 name + ": limbs " + std::string(used[first].Limb.Bone.Text()) + " and " +
							 std::string(used[second].Limb.Bone.Text()) +
							 " overlap where it stands, and push apart when it goes limp; give them one "
							 "Group"}
					);
				}

			const Entity root = scene::RootOfHumanoid(store, humanoid);
			const scene::Transform *placed = store.Get<scene::Transform>(root);
			if (placed == nullptr || scene::HoldOf(store, humanoid) != nullptr || !HasPhysicsWorld(store))
				continue;
			std::vector<Entity> ignored = scene::RagdollBodies(store, controller);
			ignored.push_back(root);
			std::sort(ignored.begin(), ignored.end(), ByEntity);
			StandingSearch search;
			search.From = placed->Frame;
			search.Ignore = ignored;
			search.Up = scene::WeightOf(store, scene::WorldGravityOf(store), root, placed->Frame.Position).Up;
			if (!FindStandingFrame(store, root, search))
				problems.push_back(
					{controller, name + ": there is no room to get up where the character is"}
				);
		}
		return problems;
	}
}

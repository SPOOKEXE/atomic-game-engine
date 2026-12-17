#include "HeldCharacters.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/PlatformStand.hpp>
#include <engine/physics/Ragdolls.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/MotorRigs.hpp>
#include <engine/scene/vehicles/Seats.hpp>

namespace engine::physics {

	namespace {
		// Keep the two relations distinguishable in the frame graph. Walking the
		// cached plans is cheaper than counting them first when a populated world
		// would otherwise traverse each relation twice.
		void LinkCharacters(ecs::Store &store) {
			{
				ENGINE_PROFILE_CAT("character.link.players", core::ProfileCategory::Physics);
				(void)scene::LinkPlayerCharacters(store);
			}
			{
				ENGINE_PROFILE_CAT("character.link.orphans", core::ProfileCategory::Physics);
				(void)scene::ReclaimOrphanedCharacters(store);
			}
		}
	}

	void RegisterCharacterSystems(ecs::Scheduler &scheduler) {
		// **Before everything else in the phase, because everything else needs
		// the link it makes.** `Player.Character = model` is the assignment a
		// game writes; on the machine that ran it the setter has already done
		// the work and this costs two reads, and on a machine that only
		// *received* the assignment over the wire this is what builds the same
		// rig locally. Without it a client holds a `PlayerCharacters` naming a
		// model with no `Character` on it, and `client::SubmitMove` refuses to
		// send a single key press because it cannot find one.
		scheduler.Add("character.link", ecs::Phase::PreSimulation, [](ecs::Store &store) {
			// **And the reverse, which is the same concern and was nobody's
			// job.** `LinkPlayerCharacters` releases a player whose model was
			// destroyed; this destroys a model whose player was. A character is
			// a `Model` under Workspace rather than a child of the `Player`, so
			// nothing collects it - and the two places that remembered to call
			// `RemoveCharacter` by hand were the only reason it ever happened.
			LinkCharacters(store);
		});

		// Before the link, which looks for the root part a rig is steered by.
		scene::RegisterMotorRigSystems(scheduler, ecs::Phase::PreSimulation);

		// Who is limp and who is in which seat is settled before anybody walks or any
		// wheel is driven: up first, so that a character back on its feet steps this
		// tick. Ragdolls before seats, since going limp takes a character out of one.
		scheduler.Add(
			"character.ragdolls",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) {
				if (!IsPhysicsPaused(store)) (void)StepRagdolls(store);
			},
			ecs::SystemOrder{{"character.seats"}, {"character.link"}, {"character.step"}}
		);
		scheduler.SetCategory("character.ragdolls", core::ProfileCategory::Bones);
		scheduler.Add(
			"character.ragdolls.carry",
			ecs::Phase::PostSimulation,
			[](ecs::Store &store) {
				if (!IsPhysicsPaused(store)) (void)CarryRagdolls(store);
			},
			ecs::SystemOrder{{}, {}, {"wormhole.ride"}, {"physics.contacts"}}
		);
		scheduler.SetCategory("character.ragdolls.carry", core::ProfileCategory::Bones);
		scheduler.Add(
			"character.seats",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) {
				ENGINE_PROFILE_CAT("character.seats", core::ProfileCategory::Physics);
				if (IsPhysicsPaused(store)) return;
				(void)scene::DriveSeats(store);
				(void)ReleaseHeldCharacters(store);
			},
			ecs::SystemOrder{{}, {"character.link"}, {"character.step"}, {"character-control"}}
		);
		scheduler.Add(
			"character.seats.carry",
			ecs::Phase::PostSimulation,
			[](ecs::Store &store) {
				if (!IsPhysicsPaused(store)) (void)CarrySeated(store);
			},
			ecs::SystemOrder{{}, {}, {"wormhole.ride"}, {"physics.contacts"}}
		);

		// A platform standing character is loose for the whole step, and is seen in
		// that state after it.
		scheduler.Add(
			"character.platform",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) {
				if (!IsPhysicsPaused(store)) (void)StepPlatformStands(store);
			},
			ecs::SystemOrder{{}, {"character.seats"}, {"character.step", "scene.gravity"}}
		);
		scheduler.Add(
			"character.platform.carry",
			ecs::Phase::PostSimulation,
			[](ecs::Store &store) {
				if (!IsPhysicsPaused(store)) (void)CarryPlatformStands(store);
			},
			ecs::SystemOrder{{}, {}, {"wormhole.ride"}, {"physics.contacts"}}
		);

		// Wormhole riders, doorway frames and the eye through a throat.
		RegisterWormholeSystems(scheduler);

		// **In `PreRender`, beside `ResolveAttachments`, and on whatever machine
		// draws.** A limb's place is derived from a root the solver moved this
		// tick on a server and that interpolation moved this *frame* on a
		// client - posing in the simulation would leave a client's limbs a frame
		// behind their own body, which reads as a character sliding out of its
		// own arms. After the sampler and IK where a host draws, so limbs follow
		// this frame's bones; a server without them poses the rest pose.
		scheduler.Add(
			"character.pose",
			ecs::Phase::PreRender,
			[](ecs::Store &store) {
				if (IsPhysicsPaused(store)) return;
				(void)scene::PoseCharacters(store);
			},
			ecs::SystemOrder{{}, {}, {}, {"evaluate-animations", "scene.ik"}}
		);
		scheduler.SetCategory("character.pose", core::ProfileCategory::Bones);
	}
}

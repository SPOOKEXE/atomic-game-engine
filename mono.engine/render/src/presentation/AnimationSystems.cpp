#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/meshes/Skinning.hpp>

namespace engine::render {
	void RegisterAnimationPresentationSystems(ecs::Scheduler &scheduler) {
		if (!scheduler.HasSystem("evaluate-animations", ecs::Phase::PreRender)) {
			scheduler.Add("evaluate-animations", ecs::Phase::PreRender, [](ecs::Store &store) {
				(void)EvaluateAnimations(store);
			});
			scheduler.SetCategory("evaluate-animations", core::ProfileCategory::Animation);
		}
		scene::RegisterFaceSystem(scheduler);
		// Limp bones over whatever animation wrote, before anything reads a bone.
		if (!scheduler.HasSystem("pose-ragdolls", ecs::Phase::PreRender)) {
			scheduler.Add(
				"pose-ragdolls",
				ecs::Phase::PreRender,
				[](ecs::Store &store) { (void)scene::PoseRagdolls(store); },
				ecs::SystemOrder{
					{}, {"evaluate-animations"}, {"character.pose", "pose-characters"}, {"scene.ik"}
				}
			);
			scheduler.SetCategory("pose-ragdolls", core::ProfileCategory::Bones);
		}
		if (!scheduler.HasSystem("resolve-bones", ecs::Phase::PreRender)) {
			scheduler.Add(
				"resolve-bones",
				ecs::Phase::PreRender,
				[](ecs::Store &store) { (void)scene::ResolveBones(store); },
				ecs::SystemOrder{{}, {"evaluate-animations", "pose-ragdolls"}}
			);
			scheduler.SetCategory("resolve-bones", core::ProfileCategory::Bones);
		}
	}
}

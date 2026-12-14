#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/Animation.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/characters/Skinning.hpp>

namespace engine::render {
	void RegisterAnimationPresentationSystems(ecs::Scheduler &scheduler) {
		if (!scheduler.HasSystem("evaluate-animations", ecs::Phase::PreRender)) {
			scheduler.Add("evaluate-animations", ecs::Phase::PreRender, [](ecs::Store &store) {
				(void)EvaluateAnimations(store);
			});
		}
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
		}
		if (!scheduler.HasSystem("resolve-bones", ecs::Phase::PreRender)) {
			scheduler.Add(
				"resolve-bones",
				ecs::Phase::PreRender,
				[](ecs::Store &store) { (void)scene::ResolveBones(store); },
				ecs::SystemOrder{{}, {"evaluate-animations", "pose-ragdolls"}}
			);
		}
	}
}

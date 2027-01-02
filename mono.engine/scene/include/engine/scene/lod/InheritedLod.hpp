#pragma once

// Which LOD policy reaches a drawable: its own row or its nearest ancestor's.
//
// `LODAuto`, `LODSettings`, `LODHider` and `LODImpostor` may sit on any instance. A row on a
// `Model`, `Folder` or part applies to every drawable under it until a nearer
// instance carries its own row of the same type. Each type resolves on its own,
// so a part can take a model's ratios and keep its own distance floors.
// `LODCustom` names meshes for one base mesh and is never inherited.
//
// The draw-list build resolves once per rebuild rather than per frame, and the
// automatic-LOD bake walks only below the instances that hold a policy.
//
// @tier L7 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>

#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	struct Visual;

	// The LOD rows that apply to one instance after inheritance.
	//
	// @since v0.26
	struct InheritedLod {
		// The automatic policy. An inherited copy carries no artifact names or
		// billboard, because those belong to the holder's own mesh.
		std::optional<LODAuto> Automatic;
		// The nearest per-item distance floors, or null.
		const LODSettings *Settings = nullptr;
		// The nearest hider thresholds, or null.
		const LODHider *Hider = nullptr;
		// The nearest impostor distance, or null.
		const LODImpostor *Impostor = nullptr;
	};

	// Whether the world holds any row of the four inheritable types, which is when the instance tree becomes
	// an input to drawn rows.
	bool AnyInheritedLod(ecs::Store &store);

	// Finds the nearest self-or-ancestor row of each inheritable LOD type.
	//
	// @param store  The world holding the instance.
	// @param entity The instance to resolve for.
	// @return The rows that apply. Pointers stay valid until the store changes.
	InheritedLod ResolveInheritedLod(const ecs::Store &store, ecs::Entity entity);

	// `ResolveInheritedLod` for many instances of a store that nothing writes in between.
	//
	// Asks only for the row types the world has, and what a parent hands down is found once
	// for all the children that come after each other. For whoever resolves every drawable.
	//
	// @since v0.28
	class InheritedLodWalk {
	  public:
		explicit InheritedLodWalk(ecs::Store &store);

		// What `ResolveInheritedLod` gives for `entity`.
		InheritedLod Resolve(ecs::Entity entity);

	  private:
		// The nearest row of each type on an instance and above it.
		struct Nearest {
			const LODAuto *Automatic = nullptr;
			const LODSettings *Settings = nullptr;
			const LODHider *Hider = nullptr;
			const LODImpostor *Impostor = nullptr;
		};
		struct Known {
			ecs::Entity Instance = ecs::NULL_ENTITY;
			Nearest Found;
		};

		// The rows of `instance` itself, and those of `above` where it has none.
		Nearest Over(ecs::Entity instance, const Nearest &above) const;
		const Nearest &FromAbove(ecs::Entity parent);

		const ecs::Store *From;
		bool Automatics, Floors, Hiders, Impostors;
		// By the instance's id. Two that share a place are found again in turn.
		std::array<Known, 64> Parents;
		std::vector<ecs::Entity> Path;
	};

	// The part of an automatic policy a descendant inherits.
	//
	// Strategy, level count, ratios and quad-area target carry over. Published
	// artifact names and the billboard are cleared, so each descendant derives
	// artifacts for its own base mesh.
	LODAuto InheritedAutoPolicy(LODAuto policy);

	// Visits every drawable whose automatic policy resolves to some row,
	// handing it the policy `ResolveInheritedLod` would.
	//
	// Starts from the policy holders, so a world without `LODAuto` costs one
	// empty query and a holder's subtree is walked once per call.
	//
	// @param store The world to visit.
	// @param body  Called as `body(entity, visual, policy)`.
	void EachAutomaticLod(
		ecs::Store &store, const std::function<void(ecs::Entity, const Visual &, const LODAuto &)> &body
	);
}

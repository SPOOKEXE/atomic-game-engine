#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Controls.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {

	bool CutCamera(ecs::Store &store, ecs::Entity camera, const core::CFrame &frame) {
		const auto &rotation = frame.Rotation();
		const float norm = glm::dot(rotation, rotation);
		if (!std::isfinite(frame.Position.X) || !std::isfinite(frame.Position.Y) ||
			!std::isfinite(frame.Position.Z) || !std::isfinite(norm) || std::abs(norm - 1.0f) > .001f)
			return false;
		if (!store.Has<Camera>(camera) || !store.Has<Transform>(camera) ||
			!store.Has<PreviousTransform>(camera))
			return false;

		store.GetMutable<Transform>(camera)->Frame = frame;
		store.GetMutable<PreviousTransform>(camera)->Frame = frame;
		return true;
	}

	ecs::Entity CameraSubjectRoot(const ecs::Store &store, ecs::Entity camera) {
		const CameraSubject *selection = store.Get<CameraSubject>(camera);
		if (selection == nullptr) {
			return ecs::NULL_ENTITY;
		}
		ecs::Entity root = selection->Target;
		if (const Humanoid *humanoid = store.Get<Humanoid>(root); humanoid != nullptr) {
			// Single-part characters carry Humanoid on the body itself. A Humanoid
			// instance instead requires its explicit root, even if it has a transform.
			if (humanoid->RootPart != ecs::NULL_ENTITY || store.IsA(root, HumanoidClass())) {
				root = humanoid->RootPart;
			}
		}
		return store.Has<Transform>(root) ? root : ecs::NULL_ENTITY;
	}

	bool IsDead(const Humanoid &humanoid) {
		// **"Not alive" rather than "at or below zero", which is the same test
		// for every number except one.** `TakeDamage` clamps at zero and the
		// `Health` property clamps at zero, but a component written straight
		// through `Store::Set` or read out of an older file has been through
		// neither - so this has to answer for a negative, and it has to answer
		// for a NaN. Written the other way round a NaN compares false against
		// everything and the character is immortal, which is the one failure
		// nothing downstream could explain.
		return !(humanoid.Health > 0.0f);
	}

	bool ClampHealth(Humanoid &humanoid) {
		const float ceiling = humanoid.MaxHealth > 0.0f ? humanoid.MaxHealth : 0.0f;
		const float health = humanoid.Health > 0.0f ? std::min(humanoid.Health, ceiling) : 0.0f;
		const bool changed = !(ceiling == humanoid.MaxHealth) || !(health == humanoid.Health);
		humanoid.MaxHealth = ceiling;
		humanoid.Health = health;
		return changed;
	}

	ecs::ClassId HumanoidClass() {
		// The shape every class accessor in this module shares; `Part.hpp`
		// carries the argument for both halves. A humanoid derives from the
		// instance root rather than from a part - what it shares with
		// `PartClass` is the registration, which is why that is what is called.
		static const ecs::ClassId humanoid = (EnsureClassTree(), ecs::Classes::Find(core::Name("Humanoid")));
		return humanoid;
	}
}

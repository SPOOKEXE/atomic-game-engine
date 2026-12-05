// See `engine/scene/deform/DeformCollider.hpp`.

#include "../PropertyTags.hpp"
#include "EnumField.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/DeformCollider.hpp>

#include <array>

namespace engine::scene {

	const core::Name &DeformColliderShapeEnum() {
		static const core::Name name("DeformColliderShape");
		return name;
	}

	const core::Name &DeformTeleportModeEnum() {
		static const core::Name name("DeformTeleportMode");
		return name;
	}

	ecs::ClassId DeformColliderClass() {
		return ecs::Classes::Find(core::Name("DeformCollider"));
	}

	std::optional<core::CFrame> DeformColliderFrame(const ecs::Store &store, ecs::Entity collider) {
		const DeformCollider *row = store.Get<DeformCollider>(collider);
		if (row == nullptr) return std::nullopt;
		const std::optional<core::CFrame> parent = TargetFrameOf(store, store.ParentOf(collider));
		if (!parent) return std::nullopt;
		return *parent * row->Offset;
	}

	ecs::Entity DeformModelOf(const ecs::Store &store, ecs::Entity entity) {
		ecs::Entity at = entity;
		while (true) {
			const ecs::Entity parent = store.ParentOf(at);
			if (parent == ecs::NULL_ENTITY || store.ParentOf(parent) == ecs::NULL_ENTITY) return at;
			at = parent;
		}
	}

	void RegisterDeformColliderComponents() {
		// Values and a name id, each struct padding itself, so the object
		// representation is the format.
		ecs::Components::Register<DeformCollider>("scene.DeformCollider");
		ecs::Components::Register<DeformColliderGroup>("scene.DeformColliderGroup");
		ecs::Components::Register<DeformInertia>("scene.DeformInertia");
		ecs::Components::Register<ClothLimits>("scene.ClothLimits");
		// The enums here are read by classes registered before this file's own.
		ecs::EnumTable::Register(
			DeformColliderShapeEnum().Text(),
			std::array<std::string_view, 4>{"Sphere", "Capsule", "Box", "Plane"}
		);
		ecs::EnumTable::Register(
			DeformTeleportModeEnum().Text(), std::array<std::string_view, 3>{"None", "Keep", "Reset"}
		);
	}

	void RegisterColliderGroupProperty(ecs::ClassId owner) {
		ecs::Classes::Property<&DeformColliderGroup::Group>(owner, "ColliderGroup");
	}

	void RegisterInertiaProperties(ecs::ClassId owner) {
		ecs::Classes::ClampedProperty<&DeformInertia::WorldInertia, 0.0f, 1.0f>(owner, "WorldInertia");
		ecs::Classes::ClampedProperty<&DeformInertia::WorldSpeedLimit, 0.0f, 100000.0f>(
			owner, "WorldSpeedLimit"
		);
		ecs::Classes::ClampedProperty<&DeformInertia::WorldRotationLimit, 0.0f, 100000.0f>(
			owner, "WorldRotationLimit"
		);
		ecs::Classes::ClampedProperty<&DeformInertia::LocalInertia, 0.0f, 1.0f>(owner, "LocalInertia");
		ecs::Classes::ClampedProperty<&DeformInertia::CentrifugalScale, 0.0f, 10.0f>(
			owner, "CentrifugalScale"
		);
		ecs::Classes::ClampedProperty<&DeformInertia::ParticleSpeedLimit, 0.0f, 100000.0f>(
			owner, "ParticleSpeedLimit"
		);
		ecs::Classes::ClampedProperty<&DeformInertia::TeleportDistance, 0.0f, 100000.0f>(
			owner, "TeleportDistance"
		);
		ecs::Classes::ClampedProperty<&DeformInertia::TeleportRotation, 0.0f, 360.0f>(
			owner, "TeleportRotation"
		);
		ecs::Classes::Computed(
			owner,
			deform_detail::EnumField<DeformInertia, &DeformInertia::TeleportMode, DeformTeleportModeEnum>(
				"TeleportMode"
			)
		);
	}

	void RegisterClothLimitProperties(ecs::ClassId owner) {
		ecs::Classes::ClampedProperty<&ClothLimits::MaxDistance, 0.0f, 100000.0f>(owner, "MaxDistance");
		ecs::Classes::ClampedProperty<&ClothLimits::BackstopDistance, 0.0f, 100000.0f>(
			owner, "BackstopDistance"
		);
		ecs::Classes::ClampedProperty<&ClothLimits::BackstopRadius, 0.0f, 100000.0f>(owner, "BackstopRadius");
		ecs::Classes::Property<&ClothLimits::WeightAttribute>(owner, "WeightAttribute");
		ecs::Classes::Property<&ClothLimits::Layer>(owner, "Layer");
		ecs::Classes::ClampedProperty<&ClothLimits::LayerCoupling, 0.0f, 1.0f>(owner, "LayerCoupling");
		ecs::Classes::ClampedProperty<&ClothLimits::ProxyEdge, 0.0f, 100000.0f>(owner, "ProxyEdge");
	}

	void RegisterDeformColliderClasses(ecs::ClassId instance) {
		const ecs::ClassId collider = ecs::Classes::Register(
			"DeformCollider", instance, std::array{ecs::Components::Of<DeformCollider>()}
		);
		ecs::Classes::Computed(
			collider,
			deform_detail::EnumField<DeformCollider, &DeformCollider::Shape, DeformColliderShapeEnum>("Shape")
		);
		ecs::Classes::Property<&DeformCollider::Offset>(collider, "Offset");
		ecs::Classes::Property<&DeformCollider::Size>(collider, "Size");
		ecs::Classes::ClampedProperty<&DeformCollider::Radius, 0.0f, 100000.0f>(collider, "Radius");
		ecs::Classes::ClampedProperty<&DeformCollider::Length, 0.0f, 100000.0f>(collider, "Length");
		ecs::Classes::Property<&DeformCollider::Group>(collider, "Group");
		ecs::Classes::Property<&DeformCollider::Enabled>(collider, "Enabled");
		TagDeclaredProperties(collider, core::Name("Physics"));
	}
}

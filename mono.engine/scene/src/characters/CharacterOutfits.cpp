#include "CharacterDressing.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/CharacterOutfits.hpp>
#include <engine/scene/characters/Characters.hpp>

#include <array>

namespace engine::scene {

	namespace {
		using core::CFrame;
		using core::Color3;
		using core::Vector3;

		// Original presets. Default is the look `CharacterDesc` builds with no
		// outfit, so naming it changes nothing but the saved row.
		constexpr std::array<OutfitPreset, 8> PRESETS{{
			{"Default",
			 {0.96f, 0.80f, 0.19f},
			 {0.13f, 0.33f, 0.60f},
			 {0.96f, 0.80f, 0.19f},
			 {0.11f, 0.18f, 0.30f},
			 OutfitAccessory::None,
			 {}},
			{"Explorer",
			 {0.89f, 0.72f, 0.55f},
			 {0.76f, 0.69f, 0.50f},
			 {0.89f, 0.72f, 0.55f},
			 {0.40f, 0.30f, 0.20f},
			 OutfitAccessory::Backpack,
			 {0.45f, 0.33f, 0.18f}},
			{"Engineer",
			 {0.80f, 0.60f, 0.45f},
			 {0.93f, 0.48f, 0.13f},
			 {0.80f, 0.60f, 0.45f},
			 {0.15f, 0.18f, 0.30f},
			 OutfitAccessory::Helmet,
			 {0.98f, 0.80f, 0.10f}},
			{"Medic",
			 {0.95f, 0.82f, 0.70f},
			 {0.94f, 0.94f, 0.94f},
			 {0.95f, 0.82f, 0.70f},
			 {0.20f, 0.50f, 0.50f},
			 OutfitAccessory::Cap,
			 {0.85f, 0.20f, 0.20f}},
			{"Ranger",
			 {0.55f, 0.38f, 0.26f},
			 {0.20f, 0.40f, 0.22f},
			 {0.55f, 0.38f, 0.26f},
			 {0.33f, 0.36f, 0.20f},
			 OutfitAccessory::Scarf,
			 {0.55f, 0.27f, 0.07f}},
			{"Courier",
			 {0.98f, 0.85f, 0.73f},
			 {0.80f, 0.15f, 0.15f},
			 {0.98f, 0.85f, 0.73f},
			 {0.20f, 0.20f, 0.22f},
			 OutfitAccessory::Backpack,
			 {0.95f, 0.75f, 0.15f}},
			{"Pilot",
			 {0.70f, 0.50f, 0.35f},
			 {0.10f, 0.16f, 0.35f},
			 {0.70f, 0.50f, 0.35f},
			 {0.35f, 0.37f, 0.40f},
			 OutfitAccessory::Visor,
			 {0.15f, 0.15f, 0.18f}},
			{"Gardener",
			 {0.92f, 0.74f, 0.60f},
			 {0.55f, 0.75f, 0.35f},
			 {0.92f, 0.74f, 0.60f},
			 {0.25f, 0.35f, 0.55f},
			 OutfitAccessory::Cap,
			 {0.85f, 0.75f, 0.45f}},
		}};

		// Where one accessory sits: the limb it hangs off, the matched point on
		// that limb and on the handle, and the handle's size. Offsets are in the
		// limb's frame; the rig faces -Z, so the back is +Z.
		struct AccessoryShape {
			std::string_view Name;
			std::string_view Limb;
			std::string_view Point;
			CFrame LimbPoint;
			CFrame HandlePoint;
			Vector3 Size;
		};

		// Head 1.5 x 1 x 1.5 and torso 2 x 2 x 1, as `Characters.cpp` builds them.
		const AccessoryShape *ShapeOf(OutfitAccessory accessory) {
			static const std::array<AccessoryShape, 5> SHAPES{{
				{"Cap",
				 "Head",
				 "HatAttachment",
				 CFrame({0, 0.5f, 0}),
				 CFrame({0, -0.15f, 0}),
				 {1.6f, 0.3f, 1.6f}},
				{"Helmet",
				 "Head",
				 "HatAttachment",
				 CFrame({0, 0.5f, 0}),
				 CFrame({0, -0.2f, 0}),
				 {1.7f, 0.7f, 1.7f}},
				{"Backpack",
				 "Torso",
				 "BodyBackAttachment",
				 CFrame({0, 0, 0.5f}),
				 CFrame({0, 0, -0.3f}),
				 {1.4f, 1.6f, 0.6f}},
				{"Visor",
				 "Head",
				 "FaceFrontAttachment",
				 CFrame({0, 0.15f, -0.75f}),
				 CFrame({0, 0, 0.1f}),
				 {1.6f, 0.3f, 0.2f}},
				{"Scarf",
				 "Torso",
				 "NeckAttachment",
				 CFrame({0, 1.0f, 0}),
				 CFrame({0, 0.15f, 0}),
				 {2.1f, 0.35f, 1.1f}},
			}};
			switch (accessory) {
			case OutfitAccessory::None:
				return nullptr;
			case OutfitAccessory::Cap:
				return &SHAPES[0];
			case OutfitAccessory::Helmet:
				return &SHAPES[1];
			case OutfitAccessory::Backpack:
				return &SHAPES[2];
			case OutfitAccessory::Visor:
				return &SHAPES[3];
			case OutfitAccessory::Scarf:
				return &SHAPES[4];
			}
			return nullptr;
		}

		void Tint(ecs::Store &store, ecs::Entity part, const Color3 &colour) {
			if (Visual *visual = store.GetMutableImmediate<Visual>(part)) {
				visual->Tint = colour;
			}
		}

		ecs::Entity
		MakePoint(ecs::Store &store, ecs::Entity parent, std::string_view name, const CFrame &frame) {
			const ecs::Entity point = store.CreateInstance(AttachmentClass(), name);
			store.SetParent(point, parent);
			store.Set(point, Attachment{frame, {}});
			return point;
		}

		// Builds the accessory and equips it. A rig that has lost the limb, or
		// an attachment already named like ours there, keeps its colours and
		// goes without: an outfit is appearance and never stops a spawn.
		void AddAccessory(ecs::Store &store, ecs::Entity model, const OutfitPreset &preset) {
			const AccessoryShape *shape = ShapeOf(preset.Accessory);
			if (shape == nullptr) return;
			const ecs::Entity limb = store.FindFirstChild(model, shape->Limb);
			if (limb == ecs::NULL_ENTITY || store.FindFirstChild(limb, shape->Point) != ecs::NULL_ENTITY) {
				ENGINE_WARN("outfit {} could not place its {}", preset.Name, shape->Name);
				return;
			}

			const ecs::Entity accessory = store.CreateInstance(AccessoryClass(), shape->Name);
			PartDesc handleDesc;
			handleDesc.Size = shape->Size;
			if (const Transform *at = store.Get<Transform>(limb)) {
				handleDesc.Frame = at->Frame * shape->LimbPoint * shape->HandlePoint.Inverse();
			}
			const ecs::Entity handle = MakePart(store, handleDesc);
			store.SetInstanceName(handle, "Handle");
			store.SetParent(handle, accessory);
			Tint(store, handle, preset.AccessoryColour);
			// Out of the broad phase, for the reason the rig's limbs are.
			if (Collider *collider = store.GetMutableImmediate<Collider>(handle)) {
				collider->Layer = spatial::LayerMask::None();
				collider->Mask = spatial::LayerMask::None();
			}

			(void)MakePoint(store, handle, shape->Point, shape->HandlePoint);
			(void)MakePoint(store, limb, shape->Point, shape->LimbPoint);
			if (!EquipAccessory(store, model, accessory)) {
				ENGINE_WARN("outfit {} could not equip its {}", preset.Name, shape->Name);
				store.DestroyInstance(accessory);
			}
		}
	}

	std::span<const OutfitPreset> OutfitPresets() {
		return PRESETS;
	}

	const OutfitPreset *FindOutfit(std::string_view name) {
		for (const OutfitPreset &preset : PRESETS) {
			if (preset.Name == name) return &preset;
		}
		return nullptr;
	}

	void DressCharacter(ecs::Store &store, ecs::Entity model, const OutfitPreset &preset) {
		const std::array<std::pair<std::string_view, Color3>, 6> limbs{{
			{"Head", preset.Head},
			{"Torso", preset.Torso},
			{"Left Arm", preset.Arms},
			{RIGHT_ARM_NAME, preset.Arms},
			{"Left Leg", preset.Legs},
			{"Right Leg", preset.Legs},
		}};
		for (const auto &[name, colour] : limbs) {
			Tint(store, store.FindFirstChild(model, name), colour);
		}
		AddAccessory(store, model, preset);
		store.Set(model, CharacterOutfit{core::Name(preset.Name)});
	}
}

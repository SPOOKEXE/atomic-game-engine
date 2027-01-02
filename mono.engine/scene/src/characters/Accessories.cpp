#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/Characters.hpp>

#include <cmath>
#include <cstring>
#include <vector>

namespace engine::scene {
	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		bool Valid(const core::CFrame &frame) {
			const auto q = frame.Rotation();
			const float norm = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
			return std::isfinite(frame.Position.X) && std::isfinite(frame.Position.Y) &&
				   std::isfinite(frame.Position.Z) && std::isfinite(norm) && std::abs(norm - 1) < .001f;
		}
		// The accessory's first child named "Handle", when it is a part. Asked
		// for every accessory every frame, so the names are interned once.
		Entity Handle(const ecs::Store &store, Entity accessory) {
			static const core::Name HANDLE("Handle");
			static const core::Name BASE_PART("BasePart");
			Entity handle = NULL_ENTITY;
			const ecs::Hierarchy *node = store.Get<ecs::Hierarchy>(accessory);
			for (Entity child = node != nullptr ? node->FirstChild : NULL_ENTITY; child != NULL_ENTITY;) {
				if (store.InstanceNameOf(child) == HANDLE) {
					handle = child;
					break;
				}
				const ecs::Hierarchy *link = store.Get<ecs::Hierarchy>(child);
				child = link != nullptr ? link->NextSibling : NULL_ENTITY;
			}
			return store.IsA(handle, ecs::Classes::Find(BASE_PART)) ? handle : NULL_ENTITY;
		}
		// The limb row a character attachment sits at: on the root itself, or on
		// a limb's part, following that limb's bone.
		bool TargetOffset(const ecs::Store &store, Entity character, Entity point, CharacterLimb &target) {
			const auto *rig = store.Get<Character>(character);
			const auto *attachment = store.Get<Attachment>(point);
			if (!rig || !attachment || !Valid(attachment->Frame) || !store.Has<Transform>(rig->Root))
				return false;
			const Entity parent = store.ParentOf(point);
			if (parent == rig->Root) {
				target = CharacterLimb{rig->Root, NULL_ENTITY, attachment->Frame, 0};
				return true;
			}
			const auto *limb = store.Get<CharacterLimb>(parent);
			if (store.ParentOf(parent) != character || !limb || limb->Root != rig->Root ||
				!Valid(limb->Offset))
				return false;
			target = CharacterLimb{rig->Root, limb->Bone, limb->Offset * attachment->Frame, 0};
			return true;
		}
		bool Bound(
			const ecs::Store &store,
			Entity character,
			Entity accessory,
			const Accessory &points,
			CharacterLimb &limb
		) {
			const Entity handle = Handle(store, accessory);
			const auto *point = store.Get<Attachment>(points.HandleAttachment);
			CharacterLimb target;
			if (handle == NULL_ENTITY || store.ParentOf(points.HandleAttachment) != handle || !point ||
				!Valid(point->Frame) || !TargetOffset(store, character, points.CharacterAttachment, target) ||
				store.InstanceNameOf(points.HandleAttachment) !=
					store.InstanceNameOf(points.CharacterAttachment))
				return false;
			limb = target;
			limb.Offset = target.Offset * point->Frame.Inverse();
			return Valid(limb.Offset);
		}
		bool Match(
			const ecs::Store &store,
			Entity character,
			Entity accessory,
			Accessory &points,
			CharacterLimb &limb
		) {
			const Entity handle = Handle(store, accessory);
			if (handle == NULL_ENTITY || !store.Get<Character>(character)) return false;
			size_t matches = 0;
			store.EachChild(handle, [&](Entity point) {
				if (!store.Has<Attachment>(point)) return;
				store.EachChild(character, [&](Entity part) {
					if (!store.Has<Transform>(part) || store.Has<Accessory>(part)) return;
					store.EachChild(part, [&](Entity target) {
						if (store.InstanceNameOf(point) != store.InstanceNameOf(target)) return;
						CharacterLimb candidate;
						const Accessory pair{point, target};
						if (Bound(store, character, accessory, pair, candidate)) {
							++matches;
							points = pair;
							limb = candidate;
						}
					});
				});
			});
			return matches == 1;
		}
		void Carry(ecs::Store &store, Entity accessory, const Accessory &points, const CharacterLimb &limb) {
			// The binding names its handle's attachment, so its parent is the
			// handle `Bound` checked.
			const Entity handle = store.ParentOf(points.HandleAttachment);
			const auto *old = store.Get<Accessory>(accessory);
			if (!old || old->HandleAttachment != points.HandleAttachment ||
				old->CharacterAttachment != points.CharacterAttachment)
				store.Set(accessory, points);
			const auto *carried = store.Get<CharacterLimb>(handle);
			if (!carried || std::memcmp(carried, &limb, sizeof(limb)) != 0) store.Set(handle, limb);
			if (store.Has<Motion>(handle)) store.Remove<Motion>(handle);
		}
		void Release(ecs::Store &store, Entity accessory, const Accessory &points) {
			// A clone retains source refs until rebound. Never release a handle
			// owned by another accessory; moved or renamed owned handles still detach.
			Entity handle = store.ParentOf(points.HandleAttachment);
			if (!store.Has<Transform>(handle) ||
				(store.ParentOf(handle) != accessory && store.Has<Accessory>(store.ParentOf(handle))))
				handle = Handle(store, accessory);
			if (handle != NULL_ENTITY && store.Has<CharacterLimb>(handle)) {
				store.Remove<CharacterLimb>(handle);
				if (store.Has<Simulated>(handle) && !store.Has<Motion>(handle)) store.Set(handle, Motion{});
			}
			if (points.HandleAttachment != NULL_ENTITY || points.CharacterAttachment != NULL_ENTITY)
				store.Set(accessory, Accessory{});
		}
	}

	ecs::ClassId AccessoryClass() {
		static const ecs::ClassId value = (EnsureClassTree(), ecs::Classes::Find(core::Name("Accessory")));
		return value;
	}

	bool EquipAccessory(ecs::Store &store, ecs::Entity character, ecs::Entity accessory) {
		ENGINE_PROFILE("equip accessory");
		if (store.AdoptOnly() || !store.IsA(accessory, AccessoryClass()) || !store.Get<Character>(character))
			return false;
		Accessory points;
		CharacterLimb limb;
		if (!Match(store, character, accessory, points, limb) || !store.SetParent(accessory, character))
			return false;
		Carry(store, accessory, points, limb);
		return true;
	}

	size_t UpdateAccessoryAttachments(ecs::Store &store) {
		ENGINE_PROFILE("update accessory attachments");
		// Most accessories of an imported place are worn by nobody. One without points, under
		// something that is no character, stays so until a row moves, so it is asked once.
		struct Asked {
			uint64_t Identity = 0;
			uint64_t Layout = 0;
			// By row, for those looked at since the layout moved.
			std::vector<bool> Unworn;
		};
		static thread_local Asked asked;
		const auto unpointed = [](const Accessory &points) {
			return points.HandleAttachment == NULL_ENTITY && points.CharacterAttachment == NULL_ENTITY;
		};
		const uint64_t layout = store.LayoutRevision();
		if (asked.Identity != store.Identity() || asked.Layout != layout) asked.Unworn.clear();
		asked.Identity = store.Identity();
		asked.Layout = layout;
		static thread_local std::vector<Entity> accessories;
		accessories.clear();
		size_t row = 0;
		store.Each<const Accessory>([&](Entity entity, const Accessory &points) {
			const bool looked = row < asked.Unworn.size();
			if (!looked) asked.Unworn.push_back(store.Get<Character>(store.ParentOf(entity)) == nullptr);
			if (!looked || !asked.Unworn[row] || !unpointed(points)) accessories.push_back(entity);
			row++;
		});
		size_t equipped = 0;
		for (const Entity entity : accessories) {
			const Accessory points = *store.Get<Accessory>(entity);
			const Entity character = store.ParentOf(entity);
			CharacterLimb limb;
			Accessory matched = points;
			const bool bound = Bound(store, character, entity, points, limb);
			// Established references stay exact. A destroyed target must not attach
			// to a coincident replacement in the same update.
			if (bound || (unpointed(points) && Match(store, character, entity, matched, limb))) {
				Carry(store, entity, matched, limb);
				++equipped;
			} else
				Release(store, entity, points);
		}
		if (!accessories.empty()) ENGINE_DELTA("scene.accessories.points.match");
		return equipped;
	}
}

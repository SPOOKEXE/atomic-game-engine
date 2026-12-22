#include "PropertyWidgets.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/scene/Tagging.hpp>

#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <new>
#include <optional>
#include <studio/Commands.hpp>
#include <studio/Widgets.hpp>
#include <vector>

namespace studio {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::FieldDescriptor;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::PropertyType;
	using engine::ecs::Store;
	using engine::game::FormatValue;
	using engine::game::ParseValue;
	using engine::game::PropertyValue;

	bool CanApplyCollectionTagEdit(
		Store &store, std::span<const Entity> selection, const CollectionTagEdit &edit
	) {
		if (!edit.Wanted || (!edit.Before.IsValid() && !edit.After.IsValid()) || edit.Before == edit.After)
			return false;
		const bool applies = std::any_of(selection.begin(), selection.end(), [&](Entity entity) {
			return store.Alive(entity) && store.ClassOf(entity).IsValid() &&
				   (!edit.Before.IsValid() || engine::scene::HasTag(store, entity, edit.Before));
		});
		if (!applies) return false;
		// Reserve the destination before removing anything. A full tag table refuses the whole edit.
		return !edit.After.IsValid() || engine::scene::RegisterTag(store, edit.After) != 0;
	}

	bool ApplyCollectionTagEdit(
		Store &store,
		engine::world::WorldId world,
		std::span<const Entity> selection,
		const CollectionTagEdit &edit,
		CommandLog *commands
	) {
		if (!CanApplyCollectionTagEdit(store, selection, edit)) return false;
		bool changed = false;
		const auto &type =
			engine::ecs::Components::Describe(engine::ecs::Components::Of<engine::scene::Tags>());
		for (const Entity entity : selection) {
			if (!store.Alive(entity) || !store.ClassOf(entity).IsValid() ||
				(edit.Before.IsValid() && !engine::scene::HasTag(store, entity, edit.Before)))
				continue;
			// An instance never tagged has no component yet; an empty set is its before state.
			const engine::scene::Tags untagged{};
			const auto *tags = store.Get<engine::scene::Tags>(entity);
			engine::core::ByteWriter before;
			type.Write(before, tags != nullptr ? tags : &untagged, 1);
			if (edit.After.IsValid()) engine::scene::AddTag(store, entity, edit.After);
			if (edit.Before.IsValid()) engine::scene::RemoveTag(store, entity, edit.Before);
			engine::core::ByteWriter after;
			type.Write(after, store.Get<engine::scene::Tags>(entity), 1);
			auto beforeBytes = before.TakeBytes();
			auto afterBytes = after.TakeBytes();
			if (beforeBytes == afterBytes) continue;
			changed = true;
			if (commands != nullptr)
				commands->RecordComponent(
					world, entity, type.Name, std::move(beforeBytes), std::move(afterBytes), "Collection Tags"
				);
		}
		return changed;
	}

	std::vector<engine::ecs::ComponentId>
	AttachableComponents(const engine::ecs::Store &store, engine::ecs::Entity instance) {
		using engine::ecs::ComponentId;
		std::vector<ComponentId> attachable;
		for (const engine::ecs::PropertyDescriptor &property : store.PropertiesOf(instance)) {
			if (property.Kind != engine::ecs::PropertyKind::Structural || !property.Writable ||
				property.Writes == nullptr)
				continue;
			for (const ComponentId component : property.Writes->Ids()) {
				if (store.HasComponent(instance, component) ||
					std::find(attachable.begin(), attachable.end(), component) != attachable.end())
					continue;
				const engine::ecs::TypeDescriptor &type = engine::ecs::Components::Describe(component);
				if (type.Kind == engine::ecs::ComponentKind::Tag || !type.Serialisable || type.Size == 0 ||
					type.DefaultConstruct == nullptr || type.Destruct == nullptr || type.Write == nullptr)
					continue;
				attachable.push_back(component);
			}
		}
		return attachable;
	}

	bool AttachComponent(
		Store &store,
		engine::world::WorldId world,
		std::span<const Entity> selection,
		engine::ecs::ComponentId component,
		CommandLog *commands
	) {
		const engine::ecs::TypeDescriptor &type = engine::ecs::Components::Describe(component);
		bool changed = false;
		for (const Entity instance : selection) {
			if (!store.Alive(instance)) continue;
			const std::vector<engine::ecs::ComponentId> offered = AttachableComponents(store, instance);
			if (std::find(offered.begin(), offered.end(), component) == offered.end()) continue;
			void *value = ::operator new(type.Size, std::align_val_t(type.Alignment));
			type.DefaultConstruct(value, 1);
			engine::core::ByteWriter after;
			type.Write(after, value, 1);
			store.SetComponent(instance, component, value);
			type.Destruct(value, 1);
			::operator delete(value, std::align_val_t(type.Alignment));
			if (commands != nullptr)
				commands->RecordComponent(
					world, instance, type.Name, {}, after.TakeBytes(), "Add " + std::string(type.Name.Text())
				);
			changed = true;
		}
		return changed;
	}

	bool IsAutomaticLodRatioProperty(std::string_view spelling) {
		return spelling == "Lod1Ratio" || spelling == "Lod2Ratio" || spelling == "Lod3Ratio" ||
			   spelling == "AutoLod1Ratio" || spelling == "AutoLod2Ratio" || spelling == "AutoLod3Ratio";
	}

	// Drags at a rate that suits how big the number already is.
	//
	// A fixed step makes a part's `Transparency` unusable at 0.01 per pixel
	// and its `Position` unusable at 1.0 per pixel. Roblox solves this with
	// per-property increments in the API dump; scaling with the value is the
	// version of that which needs no table.
	float StepFor(float value) {
		const float magnitude = std::abs(value);
		if (magnitude < 1.0f) {
			return 0.005f;
		}
		if (magnitude < 100.0f) {
			return 0.05f;
		}
		return 0.5f;
	}

	bool DrawReference(const Store &store, Entity &reference, Name referenceClass) {
		const std::string preview = reference == NULL_ENTITY ? "(none)" : store.GetFullName(reference);
		if (!ImGui::BeginCombo("##value", preview.empty() ? "(missing)" : preview.c_str())) return false;
		bool changed = false;
		if (ImGui::Selectable("(none)", reference == NULL_ENTITY)) {
			reference = NULL_ENTITY;
			changed = true;
		}
		const engine::ecs::ClassId wanted =
			referenceClass.IsValid() ? engine::ecs::Classes::Find(referenceClass) : engine::ecs::ClassId{};
		std::vector<Entity> candidates;
		store.EachRoot([&](Entity root) { candidates.push_back(root); });
		for (size_t index = 0; index < candidates.size(); ++index) {
			const Entity candidate = candidates[index];
			store.EachChild(candidate, [&](Entity child) { candidates.push_back(child); });
			if (wanted.IsValid() && !engine::ecs::Classes::IsA(store.ClassOf(candidate), wanted)) continue;
			ImGui::PushID(std::to_string(candidate.Id).c_str());
			if (ImGui::Selectable(store.GetFullName(candidate).c_str(), candidate == reference)) {
				reference = candidate;
				changed = true;
			}
			ImGui::PopID();
		}
		ImGui::EndCombo();
		return changed;
	}

	bool DrawTransform(engine::core::CFrame &frame) {
		float position[]{frame.Position.X, frame.Position.Y, frame.Position.Z};
		bool changed = ImGui::DragFloat3("##position", position, StepFor(position[0]));
		if (changed) frame.Position = {position[0], position[1], position[2]};
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("position");
		const auto angles = frame.ToAngles();
		float degrees[]{glm::degrees(angles.X), glm::degrees(angles.Y), glm::degrees(angles.Z)};
		ImGui::SetNextItemWidth(-1.0f);
		if (ImGui::DragFloat3("##orientation", degrees, 0.5f)) {
			const auto rotated = engine::core::CFrame::Angles(
				glm::radians(degrees[0]), glm::radians(degrees[1]), glm::radians(degrees[2])
			);
			frame = engine::core::CFrame(frame.Position, rotated.Rotation());
			changed = true;
		}
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("orientation in degrees (X, Y, Z)");
		return changed;
	}
	bool DrawSchemaValue(
		const Store &store, const FieldDescriptor &field, PropertyValue &value, std::string &draft
	) {
		switch (field.Type) {
		case PropertyType::Bool:
			return ImGui::Checkbox("##value", &value.Bool);
		case PropertyType::Int32:
			return ImGui::DragInt("##value", &value.Int32);
		case PropertyType::Int64:
			return ImGui::InputScalar("##value", ImGuiDataType_S64, &value.Int64);
		case PropertyType::Float:
			return ImGui::DragFloat("##value", &value.Float, StepFor(value.Float));
		case PropertyType::Double: {
			const double step = static_cast<double>(StepFor(static_cast<float>(value.Double)));
			return ImGui::DragScalar(
				"##value", ImGuiDataType_Double, &value.Double, step, nullptr, nullptr, "%.17g"
			);
		}
		case PropertyType::Vector3: {
			float parts[]{value.Vector3.X, value.Vector3.Y, value.Vector3.Z};
			if (!ImGui::DragFloat3("##value", parts, StepFor(parts[0]))) {
				return false;
			}
			value.Vector3 = engine::core::Vector3{parts[0], parts[1], parts[2]};
			return true;
		}
		case PropertyType::CFrame:
			return DrawTransform(value.CFrame);
		case PropertyType::Color3: {
			float parts[]{value.Color3.R, value.Color3.G, value.Color3.B};
			if (!ImGui::ColorEdit3("##value", parts, ImGuiColorEditFlags_Float)) {
				return false;
			}
			value.Color3 = engine::core::Color3{parts[0], parts[1], parts[2]};
			return true;
		}
		case PropertyType::Vector2: {
			float parts[]{value.Vector2.X, value.Vector2.Y};
			if (!ImGui::DragFloat2("##value", parts, StepFor(parts[0]))) {
				return false;
			}
			value.Vector2 = engine::core::Vector2{parts[0], parts[1]};
			return true;
		}
		case PropertyType::Enum: {
			const char *current = value.Name.IsValid() ? Label(value.Name) : "";
			if (!ImGui::BeginCombo("##value", current)) {
				return false;
			}
			bool changed = false;
			for (const Name member : engine::ecs::EnumTable::MembersOf(field.Enum)) {
				if (ImGui::Selectable(Label(member), member == value.Name)) {
					value.Name = member;
					changed = true;
				}
			}
			ImGui::EndCombo();
			return changed;
		}
		case PropertyType::Name: {
			std::string text = value.Name.IsValid() ? std::string(Label(value.Name)) : std::string{};
			if (!TextField("##value", text)) {
				return false;
			}
			value.Name = text.empty() ? Name{} : Name(text);
			return true;
		}
		case PropertyType::String:
			return TextField("##value", value.String);
		case PropertyType::UDim:
		case PropertyType::UDim2:
		case PropertyType::Rect:
		case PropertyType::NumberRange:
		case PropertyType::NumberSequence:
		case PropertyType::ColorSequence:
		case PropertyType::Ray: {
			draft = FormatValue(value);
			TextField("##value", draft);
			if (!ImGui::IsItemDeactivatedAfterEdit()) return false;
			PropertyValue parsed;
			std::string reason;
			if (!ParseValue(field.Type, draft, parsed, reason)) {
				ImGui::SetTooltip("%s", reason.c_str());
				return false;
			}
			value = std::move(parsed);
			draft.clear();
			return true;
		}
		case PropertyType::Reference:
			return DrawReference(store, value.Reference);
		case PropertyType::Opaque:
			ImGui::TextDisabled("read only");
			return false;
		}
		return false;
	}

}

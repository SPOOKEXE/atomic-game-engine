#include "PhysicsDocument.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>

#include <optional>
#include <string>

namespace engine::game {
	namespace {
		using core::Name;
		using ecs::PropertyType;

		constexpr std::string_view GROUP = "CollisionGroup";
		constexpr std::string_view SEPARATE = "SeparateGroups";
		constexpr std::string_view SURFACE = "Surface";
		constexpr std::string_view RULE = "ContactRule";
		constexpr std::string_view MATCH_GROUP = "Group";
		constexpr std::string_view MATCH_MATERIAL = "Material";

		void WriteFloat(XmlWriter &writer, std::string_view name, float value) {
			PropertyValue holder;
			holder.Type = PropertyType::Float;
			holder.Float = value;
			writer.Attribute(name, FormatValue(holder));
		}

		void WriteCombine(XmlWriter &writer, std::string_view name, const scene::CombineRule &rule) {
			writer.Attribute(name, Describe(rule.Mode));
			if (rule.Priority != 0)
				writer.Attribute(std::string(name) + "Priority", std::to_string(rule.Priority));
		}

		// One element's attributes, read into typed fields. `Failed` is set by
		// the first one that does not parse.
		struct Fields {
			const XmlElement &Element;
			bool Failed = false;

			bool Read(std::string_view name, PropertyType type, PropertyValue &out) {
				if (!Element.HasAttribute(name)) return false;
				std::string reason;
				if (ParseValue(type, Element.Attribute(name), out, reason)) return true;
				Failed = true;
				return false;
			}

			void Number(std::string_view name, float &out) {
				PropertyValue value;
				if (Read(name, PropertyType::Float, value)) out = value.Float;
			}

			void Number(std::string_view name, std::optional<float> &out) {
				PropertyValue value;
				if (Read(name, PropertyType::Float, value)) out = value.Float;
			}

			void Flag(std::string_view name, bool &out) {
				PropertyValue value;
				if (Read(name, PropertyType::Bool, value)) out = value.Bool;
			}

			void Combine(std::string_view name, scene::CombineRule &out) {
				if (Element.HasAttribute(name)) {
					const auto mode = scene::CombineModeNamed(Element.Attribute(name));
					Failed = Failed || !mode;
					if (mode) out.Mode = *mode;
				}
				PropertyValue priority;
				if (!Read(std::string(name) + "Priority", PropertyType::Int32, priority)) return;
				Failed = Failed || priority.Int32 < 0 || priority.Int32 > 255;
				out.Priority = static_cast<uint8_t>(priority.Int32);
			}
		};

		bool ReadSurface(const XmlElement &element, scene::SurfaceTable &table) {
			Fields fields{element};
			scene::SurfaceProperties properties;
			fields.Number("Friction", properties.Friction);
			fields.Number("Restitution", properties.Restitution);
			fields.Number("StaticFriction", properties.StaticFriction);
			fields.Number("RollingResistance", properties.RollingResistance);
			fields.Combine("FrictionCombine", properties.FrictionCombine);
			fields.Combine("RestitutionCombine", properties.RestitutionCombine);
			fields.Combine("RollingCombine", properties.RollingCombine);
			PropertyValue velocity;
			if (fields.Read("SurfaceVelocity", PropertyType::Vector3, velocity))
				properties.SurfaceVelocity = velocity.Vector3;
			return !fields.Failed && table.Set(Name(element.Attribute("Name")), properties);
		}

		bool ReadRule(const XmlElement &element, scene::SurfaceTable &table) {
			Fields fields{element};
			scene::ContactRule rule;
			const std::string_view match = element.Attribute("Match", MATCH_MATERIAL);
			if (match == MATCH_GROUP)
				rule.Match = scene::ContactMatch::Group;
			else if (match != MATCH_MATERIAL)
				return false;
			if (element.HasAttribute("First")) rule.First = Name(element.Attribute("First"));
			rule.Second = Name(element.Attribute("Second"));
			fields.Number("Friction", rule.Friction);
			fields.Number("Restitution", rule.Restitution);
			fields.Flag("Enabled", rule.Enabled);
			fields.Flag("OneWay", rule.OneWay);
			return !fields.Failed && table.SetRule(rule);
		}
	}

	void WritePhysicsDocument(XmlWriter &writer, const ecs::Store &store) {
		const spatial::CollisionGroups &groups = scene::CollisionGroupsOf(store);
		const auto *surfaces = store.Resource<scene::SurfaceTable>();
		const bool surfaced = surfaces != nullptr && *surfaces != scene::SurfaceTable{};
		if (groups == spatial::CollisionGroups{} && !surfaced) return;

		writer.Open(PHYSICS_DOCUMENT);
		const std::vector<Name> names = groups.Names();
		for (size_t index = 1; index < names.size(); index++) {
			writer.Open(GROUP);
			writer.Attribute("Name", names[index].Text());
			writer.Close();
		}
		for (size_t first = 0; first < names.size(); first++) {
			for (size_t second = first; second < names.size(); second++) {
				if (groups.Collidable(names[first], names[second])) continue;
				writer.Open(SEPARATE);
				writer.Attribute("First", names[first].Text());
				writer.Attribute("Second", names[second].Text());
				writer.Close();
			}
		}
		if (surfaced) {
			for (const scene::SurfaceRow &row : surfaces->Rows) {
				const scene::SurfaceProperties &properties = row.Properties;
				writer.Open(SURFACE);
				writer.Attribute("Name", row.Material.Text());
				WriteFloat(writer, "Friction", properties.Friction);
				WriteFloat(writer, "Restitution", properties.Restitution);
				if (properties.StaticFriction)
					WriteFloat(writer, "StaticFriction", *properties.StaticFriction);
				WriteFloat(writer, "RollingResistance", properties.RollingResistance);
				WriteCombine(writer, "FrictionCombine", properties.FrictionCombine);
				WriteCombine(writer, "RestitutionCombine", properties.RestitutionCombine);
				WriteCombine(writer, "RollingCombine", properties.RollingCombine);
				if (properties.SurfaceVelocity != core::Vector3::Zero) {
					PropertyValue velocity;
					velocity.Type = PropertyType::Vector3;
					velocity.Vector3 = properties.SurfaceVelocity;
					writer.Attribute("SurfaceVelocity", FormatValue(velocity));
				}
				writer.Close();
			}
			for (const scene::ContactRule &rule : surfaces->Rules) {
				writer.Open(RULE);
				writer.Attribute(
					"Match", rule.Match == scene::ContactMatch::Group ? MATCH_GROUP : MATCH_MATERIAL
				);
				if (rule.First.IsValid()) writer.Attribute("First", rule.First.Text());
				writer.Attribute("Second", rule.Second.Text());
				if (rule.Friction) WriteFloat(writer, "Friction", *rule.Friction);
				if (rule.Restitution) WriteFloat(writer, "Restitution", *rule.Restitution);
				if (!rule.Enabled) writer.Attribute("Enabled", "false");
				if (rule.OneWay) writer.Attribute("OneWay", "true");
				writer.Close();
			}
		}
		writer.Close();
	}

	void ReadPhysicsDocument(const XmlDocument &document, const XmlElement &element, ecs::Store &store) {
		scene::SurfaceTable surfaces;
		for (const uint32_t index : element.Children) {
			const XmlElement *child = document.At(index);
			if (child == nullptr) continue;
			bool read = true;
			if (child->Name == GROUP) {
				read = scene::RegisterCollisionGroup(store, child->Attribute("Name")) ==
					   scene::CollisionGroupStatus::Ok;
			} else if (child->Name == SEPARATE) {
				read = scene::SetCollisionGroupsCollidable(
						   store, child->Attribute("First"), child->Attribute("Second"), false
					   ) == scene::CollisionGroupStatus::Ok;
			} else if (child->Name == SURFACE) {
				read = ReadSurface(*child, surfaces);
			} else if (child->Name == RULE) {
				read = ReadRule(*child, surfaces);
			}
			if (!read)
				ENGINE_WARN(
					"world physics: skipped a <{}> row that is out of range or names nothing", child->Name
				);
		}
		if (surfaces != scene::SurfaceTable{}) store.SetResource(surfaces);
	}
}

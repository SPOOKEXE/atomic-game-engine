// The rows of `PhysicsService` about contacts: what materials feel like, the
// rules between them, pairs kept apart, and which contact news a part asks for.
//
// Surfaces and rules are records in both directions, with the names
// `scene/materials/SurfaceTable.hpp` gives them. A record names only what it
// changes; the rest keeps the engine's defaults, not what was there before.
//
// @tier L9 · shared

#include "PhysicsServiceRows.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/PairFilter.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/ContactReporting.hpp>
#include <engine/scene/QueryPassThrough.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/script/ShardCopies.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

namespace engine::script {
	namespace {
		using scene::CombineMode;
		using scene::ContactMatch;
		using scene::ContactRule;
		using scene::SurfaceProperties;

		ScriptValue ContactText(std::string_view text) {
			ScriptValue value{ValueTag::String};
			value.Text = std::string(text);
			return value;
		}

		ScriptValue ContactNumber(double number) {
			ScriptValue value{ValueTag::Number};
			value.Number = number;
			return value;
		}

		ScriptValue ContactBoolean(bool on) {
			ScriptValue value{on ? ValueTag::True : ValueTag::False};
			value.Boolean = on;
			return value;
		}

		// A record argument read field by field. `Finish` refuses a field nothing
		// asked for, so a misspelt one is an error instead of a default.
		class Record {
		  public:
			Record(ScriptCall &call, size_t index, const char *what) : Call(call), What(what) {
				CodecStatus why = CodecStatus::Ok;
				// Enough for every field with room to spare, and no more.
				constexpr size_t LARGEST = 16 * 1024;
				const bool read = call.ReadBoundedValue(index, Value, why, LARGEST);
				// An empty table has no keys to say it is a map.
				const bool empty = Value.Tag == ValueTag::Array && Value.Items.empty();
				if (!read || (Value.Tag != ValueTag::Map && !empty))
					Refuse("must be a table of named fields");
			}

			const ScriptValue *Take(std::string_view field) {
				for (size_t at = 0; at < Value.Entries.size(); at++) {
					if (Value.Entries[at].first != field) continue;
					Taken |= uint64_t{1} << std::min<size_t>(at, 63);
					return &Value.Entries[at].second;
				}
				return nullptr;
			}

			void Read(std::string_view field, float &out) {
				const ScriptValue *value = Take(field);
				if (value == nullptr) return;
				if (value->Tag != ValueTag::Number) Refuse(std::string(field) + " must be a number");
				out = static_cast<float>(value->Number);
			}

			void Read(std::string_view field, std::optional<float> &out) {
				float number = 0.0f;
				if (Take(field) == nullptr) return;
				Read(field, number);
				out = number;
			}

			void Read(std::string_view field, bool &out) {
				const ScriptValue *value = Take(field);
				if (value == nullptr) return;
				if (value->Tag != ValueTag::True && value->Tag != ValueTag::False)
					Refuse(std::string(field) + " must be a boolean");
				out = value->Tag == ValueTag::True;
			}

			void Read(std::string_view field, core::Vector3 &out) {
				const ScriptValue *value = Take(field);
				if (value == nullptr) return;
				if (value->Tag != ValueTag::Vector3) Refuse(std::string(field) + " must be a Vector3");
				out = value->Vector;
			}

			// A mode and its priority, such as `FrictionCombine` beside
			// `FrictionPriority`.
			void Read(const std::string &coefficient, scene::CombineRule &out) {
				if (const ScriptValue *mode = Take(coefficient + "Combine")) {
					const auto named =
						mode->Tag == ValueTag::String ? scene::CombineModeNamed(mode->Text) : std::nullopt;
					if (!named)
						Refuse(
							coefficient + "Combine must be one of 'GeometricMean', 'Average', 'Minimum', "
										  "'Maximum', 'Multiply'"
						);
					out.Mode = *named;
				}
				if (const ScriptValue *priority = Take(coefficient + "Priority")) {
					const double value = priority->Tag == ValueTag::Number ? priority->Number : -1.0;
					if (!(value >= 0.0 && value <= 255.0) || value != std::floor(value))
						Refuse(coefficient + "Priority must be a whole number from 0 to 255");
					out.Priority = static_cast<uint8_t>(value);
				}
			}

			// Absent reads as an invalid name.
			core::Name Name(std::string_view field) {
				const ScriptValue *value = Take(field);
				if (value == nullptr) return {};
				if (value->Tag != ValueTag::String || value->Text.empty() ||
					value->Text.size() > scene::MAXIMUM_COLLISION_GROUP_NAME)
					Refuse(std::string(field) + " must be a name of 1 to 100 characters");
				return core::Name(value->Text);
			}

			void Finish() {
				for (size_t at = 0; at < Value.Entries.size(); at++)
					if (at >= 63 || (Taken & (uint64_t{1} << at)) == 0)
						Refuse("has no field '" + Value.Entries[at].first.substr(0, 64) + "'");
			}

			[[noreturn]] void Refuse(const std::string &why) {
				Call.Raise((std::string(What) + " " + why).c_str());
				std::abort();
			}

		  private:
			ScriptCall &Call;
			const char *What;
			ScriptValue Value;
			uint64_t Taken = 0;
		};

		std::string NameAt(ScriptCall &call, size_t index, const char *what) {
			std::string name = call.AsString(index);
			if (name.empty() || name.size() > scene::MAXIMUM_COLLISION_GROUP_NAME)
				call.Raise((std::string(what) + " must be a name of 1 to 100 characters").c_str());
			return name;
		}

		const scene::SurfaceTable &TableOf(const ecs::Store &store) {
			static const scene::SurfaceTable NONE;
			const auto *table = store.Resource<scene::SurfaceTable>();
			return table == nullptr ? NONE : *table;
		}

		// Hands `change` the table, for a world whose contacts are its own.
		template <class Change> bool ChangeTable(ScriptCall &call, Change &&change) {
			ecs::Store &store = call.World();
			if (store.AdoptOnly()) call.Raise("surfaces and contact rules are set by the server");
			RaiseUnlessHome(call, "surfaces and contact rules are");
			scene::SurfaceTable table = TableOf(store);
			if (!change(table)) return false;
			if (table != TableOf(store)) store.SetResource(std::move(table));
			return true;
		}

		ScriptValue SurfaceRecord(core::Name material, const SurfaceProperties &properties) {
			ScriptValue record{ValueTag::Map};
			const auto add = [&record](std::string name, ScriptValue value) {
				record.Entries.emplace_back(std::move(name), std::move(value));
			};
			const auto combine = [&add](const std::string &coefficient, const scene::CombineRule &rule) {
				add(coefficient + "Combine", ContactText(Describe(rule.Mode)));
				add(coefficient + "Priority", ContactNumber(rule.Priority));
			};
			add("Name", ContactText(material.Text()));
			add("Friction", ContactNumber(properties.Friction));
			add("StaticFriction", ContactNumber(properties.StaticFriction.value_or(properties.Friction)));
			add("Restitution", ContactNumber(properties.Restitution));
			add("RollingResistance", ContactNumber(properties.RollingResistance));
			combine("Friction", properties.FrictionCombine);
			combine("Restitution", properties.RestitutionCombine);
			combine("RollingResistance", properties.RollingCombine);
			ScriptValue velocity{ValueTag::Vector3};
			velocity.Vector = properties.SurfaceVelocity;
			add("SurfaceVelocity", velocity);
			return record;
		}

		// `PhysicsService:SetSurface(name, properties)`.
		void SetSurface(ScriptCall &call) {
			const core::Name name(NameAt(call, 0, "a surface's name"));
			SurfaceProperties properties;
			Record record(call, 1, "a surface");
			record.Read("Friction", properties.Friction);
			record.Read("StaticFriction", properties.StaticFriction);
			record.Read("Restitution", properties.Restitution);
			record.Read("RollingResistance", properties.RollingResistance);
			record.Read("Friction", properties.FrictionCombine);
			record.Read("Restitution", properties.RestitutionCombine);
			record.Read("RollingResistance", properties.RollingCombine);
			record.Read("SurfaceVelocity", properties.SurfaceVelocity);
			// What `GetSurface` hands out can be handed back.
			(void)record.Take("Name");
			record.Finish();
			if (!scene::Valid(properties))
				call.Raise(
					"a surface needs Friction and StaticFriction from 0 to 100, Restitution from 0 to 1, "
					"RollingResistance from 0 to 10 and a SurfaceVelocity of at most 1000"
				);
			if (!ChangeTable(call, [&](scene::SurfaceTable &table) { return table.Set(name, properties); }))
				call.Raise("this world already holds the 1024 surfaces it can");
		}

		// `PhysicsService:RemoveSurface(name)`: whether there was one.
		void RemoveSurface(ScriptCall &call) {
			const core::Name name(NameAt(call, 0, "a surface's name"));
			call.ReturnBoolean(ChangeTable(call, [&](scene::SurfaceTable &table) {
				return table.Remove(name);
			}));
		}

		// `PhysicsService:GetSurface(name)`: its record, or nil.
		void GetSurface(ScriptCall &call) {
			const core::Name name(NameAt(call, 0, "a surface's name"));
			const SurfaceProperties *found = TableOf(call.World()).Find(name);
			if (found == nullptr)
				call.ReturnNil();
			else
				call.ReturnValue(SurfaceRecord(name, *found));
		}

		// `PhysicsService:GetSurfaces()`: every surface, in the order first set.
		void GetSurfaces(ScriptCall &call) {
			ScriptValue records{ValueTag::Array};
			for (const scene::SurfaceRow &row : TableOf(call.World()).Rows)
				records.Items.push_back(SurfaceRecord(row.Material, row.Properties));
			call.ReturnValue(records);
		}

		ContactMatch MatchOf(Record &record) {
			const ScriptValue *value = record.Take("Match");
			if (value == nullptr || (value->Tag == ValueTag::String && value->Text == "Material"))
				return ContactMatch::Material;
			if (value->Tag == ValueTag::String && value->Text == "CollisionGroup") return ContactMatch::Group;
			record.Refuse("Match must be 'Material' or 'CollisionGroup'");
		}

		// `PhysicsService:SetContactRule(rule)`.
		void SetContactRule(ScriptCall &call) {
			ContactRule rule;
			Record record(call, 0, "a contact rule");
			rule.Match = MatchOf(record);
			rule.First = record.Name("First");
			rule.Second = record.Name("Second");
			record.Read("Friction", rule.Friction);
			record.Read("Restitution", rule.Restitution);
			record.Read("Enabled", rule.Enabled);
			record.Read("OneWay", rule.OneWay);
			record.Finish();
			if (!scene::Valid(rule))
				call.Raise(
					"a contact rule needs a Second, Friction from 0 to 100, Restitution from 0 to 1, and "
					"two different names when it is OneWay"
				);
			if (!ChangeTable(call, [&](scene::SurfaceTable &table) { return table.SetRule(rule); }))
				call.Raise("this world already holds the 1024 contact rules it can");
		}

		// `PhysicsService:RemoveContactRule(rule)`: whether there was one with
		// the same match and names.
		void RemoveContactRule(ScriptCall &call) {
			Record record(call, 0, "a contact rule");
			const ContactMatch match = MatchOf(record);
			const core::Name first = record.Name("First");
			const core::Name second = record.Name("Second");
			call.ReturnBoolean(ChangeTable(call, [&](scene::SurfaceTable &table) {
				return table.RemoveRule(match, first, second);
			}));
		}

		// `PhysicsService:GetContactRules()`: every rule, in the order first set.
		void GetContactRules(ScriptCall &call) {
			ScriptValue records{ValueTag::Array};
			for (const ContactRule &rule : TableOf(call.World()).Rules) {
				ScriptValue record{ValueTag::Map};
				record.Entries.emplace_back(
					"Match", ContactText(rule.Match == ContactMatch::Group ? "CollisionGroup" : "Material")
				);
				if (rule.First.IsValid())
					record.Entries.emplace_back("First", ContactText(rule.First.Text()));
				record.Entries.emplace_back("Second", ContactText(rule.Second.Text()));
				if (rule.Friction) record.Entries.emplace_back("Friction", ContactNumber(*rule.Friction));
				if (rule.Restitution)
					record.Entries.emplace_back("Restitution", ContactNumber(*rule.Restitution));
				record.Entries.emplace_back("Enabled", ContactBoolean(rule.Enabled));
				record.Entries.emplace_back("OneWay", ContactBoolean(rule.OneWay));
				records.Items.push_back(std::move(record));
			}
			call.ReturnValue(records);
		}

		// `PhysicsService:SetPartsCollidable(first, second, collidable)`: keeps
		// two parts apart, or lets them meet again.
		void SetPartsCollidable(ScriptCall &call) {
			ecs::Store &store = call.World();
			const ecs::Entity first = call.AsInstance(0);
			const ecs::Entity second = call.AsInstance(1);
			const bool collidable = call.OptionalBoolean(2, true);
			const physics::PairExclusionStatus status =
				physics::SetPairExcluded(store, first, second, !collidable);
			if (status != physics::PairExclusionStatus::Ok) call.Raise(std::string(Describe(status)).c_str());
		}

		// `PhysicsService:PartsAreCollidable(first, second)`.
		void PartsAreCollidable(ScriptCall &call) {
			call.ReturnBoolean(
				physics::DiagnosePair(call.World(), call.AsInstance(0), call.AsInstance(1)) ==
				physics::PairVerdict::Admitted
			);
		}

		// `PhysicsService:GetPairFilter(first, second)`: which filter lets two
		// parts meet or keeps them apart, in words.
		void GetPairFilter(ScriptCall &call) {
			call.ReturnString(
				Describe(physics::DiagnosePair(call.World(), call.AsInstance(0), call.AsInstance(1)))
			);
		}

		ecs::Entity PartAt(ScriptCall &call, size_t index) {
			const ecs::Entity part = call.AsInstance(index);
			if (!call.World().Has<scene::Collider>(part)) call.Raise("expected a part");
			return part;
		}

		// `PhysicsService:SetContactEvents(part, events)`.
		void SetContactEvents(ScriptCall &call) {
			const ecs::Entity part = PartAt(call, 0);
			scene::ContactReporting wanted;
			Record record(call, 1, "a part's contact events");
			record.Read("Began", wanted.Began);
			record.Read("Ended", wanted.Ended);
			record.Read("Persisted", wanted.Persisted);
			record.Read("ImpulseThreshold", wanted.ImpulseThreshold);
			record.Finish();
			if (!std::isfinite(wanted.ImpulseThreshold) || wanted.ImpulseThreshold < 0.0f)
				record.Refuse("ImpulseThreshold must be a finite number, zero or more");
			ecs::Store &store = call.World();
			if (wanted == scene::ContactReporting{})
				store.Remove<scene::ContactReporting>(part);
			else
				store.Set(part, wanted);
		}

		// `PhysicsService:GetContactEvents(part)`.
		void GetContactEvents(ScriptCall &call) {
			const auto *held = call.World().Get<scene::ContactReporting>(PartAt(call, 0));
			const scene::ContactReporting asked = held == nullptr ? scene::ContactReporting{} : *held;
			ScriptValue record{ValueTag::Map};
			record.Entries.emplace_back("Began", ContactBoolean(asked.Began));
			record.Entries.emplace_back("Ended", ContactBoolean(asked.Ended));
			record.Entries.emplace_back("Persisted", ContactBoolean(asked.Persisted));
			record.Entries.emplace_back("ImpulseThreshold", ContactNumber(asked.ImpulseThreshold));
			call.ReturnValue(record);
		}

		// `PhysicsService:SetQueryPassThrough(part, purposes)`.
		void SetQueryPassThrough(ScriptCall &call) {
			const ecs::Entity part = PartAt(call, 0);
			scene::QueryPassThrough wanted;
			Record record(call, 1, "a part's query purposes");
			record.Read("Camera", wanted.Camera);
			record.Read("Aim", wanted.Aim);
			record.Finish();
			ecs::Store &store = call.World();
			if (!wanted.Camera && !wanted.Aim)
				store.Remove<scene::QueryPassThrough>(part);
			else
				store.Set(part, wanted);
		}

		// `PhysicsService:GetQueryPassThrough(part)`.
		void GetQueryPassThrough(ScriptCall &call) {
			const auto *held = call.World().Get<scene::QueryPassThrough>(PartAt(call, 0));
			ScriptValue record{ValueTag::Map};
			record.Entries.emplace_back("Camera", ContactBoolean(held != nullptr && held->Camera));
			record.Entries.emplace_back("Aim", ContactBoolean(held != nullptr && held->Aim));
			call.ReturnValue(record);
		}

		scene::DestructionLimits DestructionLimitsOf(const ecs::Store &store) {
			const auto *held = store.Resource<scene::DestructionLimits>();
			return held == nullptr ? scene::DestructionLimits{} : *held;
		}

		// `PhysicsService:SetDestructionLimits(limits)`. A field left out keeps
		// what it was.
		void SetDestructionLimits(ScriptCall &call) {
			scene::DestructionLimits limits = DestructionLimitsOf(call.World());
			Record record(call, 0, "destruction limits");
			const auto read = [&](const char *field, uint32_t &out, uint32_t most) {
				float wanted = static_cast<float>(out);
				record.Read(field, wanted);
				if (!(wanted >= 0.0f && wanted <= static_cast<float>(most)) || wanted != std::floor(wanted))
					record.Refuse(
						std::string(field) + " must be a whole number from 0 to " + std::to_string(most)
					);
				out = static_cast<uint32_t>(wanted);
			};
			using Limits = scene::DestructionLimits;
			read("PiecesPerTick", limits.PiecesPerTick, Limits::MAXIMUM_PIECES_PER_TICK);
			read("FallenPieces", limits.FallenPieces, Limits::MAXIMUM_FALLEN_PIECES);
			read("GroupPieces", limits.GroupPieces, Limits::MAXIMUM_GROUP_PIECES);
			read("GroupLinks", limits.GroupLinks, Limits::MAXIMUM_GROUP_LINKS);
			record.Finish();
			if (call.World().AdoptOnly()) call.Raise("destruction limits are set by the server");
			RaiseUnlessHome(call, "destruction limits are");
			call.World().SetResource(limits);
		}

		// `PhysicsService:GetDestructionLimits()`.
		void GetDestructionLimits(ScriptCall &call) {
			const scene::DestructionLimits limits = DestructionLimitsOf(call.World());
			ScriptValue record{ValueTag::Map};
			record.Entries.emplace_back("PiecesPerTick", ContactNumber(limits.PiecesPerTick));
			record.Entries.emplace_back("FallenPieces", ContactNumber(limits.FallenPieces));
			record.Entries.emplace_back("GroupPieces", ContactNumber(limits.GroupPieces));
			record.Entries.emplace_back("GroupLinks", ContactNumber(limits.GroupLinks));
			call.ReturnValue(record);
		}
	}

	std::span<const ServiceMethod> PhysicsContactMethods() {
		static constexpr std::array<ServiceMethod, 16> METHODS{{
			{"SetSurface", SetSurface},
			{"RemoveSurface", RemoveSurface},
			{"GetSurface", GetSurface},
			{"GetSurfaces", GetSurfaces},
			{"SetContactRule", SetContactRule},
			{"RemoveContactRule", RemoveContactRule},
			{"GetContactRules", GetContactRules},
			{"SetPartsCollidable", SetPartsCollidable},
			{"PartsAreCollidable", PartsAreCollidable, true},
			{"GetPairFilter", GetPairFilter},
			{"SetContactEvents", SetContactEvents},
			{"GetContactEvents", GetContactEvents},
			{"SetQueryPassThrough", SetQueryPassThrough},
			{"GetQueryPassThrough", GetQueryPassThrough},
			{"SetDestructionLimits", SetDestructionLimits},
			{"GetDestructionLimits", GetDestructionLimits},
		}};
		return METHODS;
	}
}

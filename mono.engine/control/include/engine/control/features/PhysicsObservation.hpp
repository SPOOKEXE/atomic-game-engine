#pragma once

// Data-factory read of completed, value-only fixed-step physics observations.
// The world is entered only after the lifecycle revision has been checked.
// @tier L13 · shared

#include <engine/control/DataFactoryReadFence.hpp>
#include <engine/control/HookClient.hpp>
#include <engine/control/Surface.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Observation.hpp>
#include <engine/world/Universe.hpp>

#include <nlohmann/json.hpp>
#include <string>
#include <utility>

namespace engine::control {
	using nlohmann::json;

	namespace physics_observation_detail {
		// Encodes one physics record for a control response: its identity, then every
		// field its boundary has, null where it was not measured.
		inline json Record(const physics::PhysicsObservationRecord &record) {
			json row{
				{"hook", record.Hook()},
				{"world", record.World.Text()},
				{"root", record.Root},
				{"sequence", record.Sequence},
				{"tick", record.Tick},
				{"physics_step", record.Stepped ? json(record.PhysicsStep) : json(nullptr)},
				{"step_in_tick", record.Stepped ? json(record.StepInTick) : json(nullptr)},
				{"step_seconds", record.StepSeconds},
				{"stage_nanoseconds", record.Timed() ? json(record.StageNanoseconds) : json(nullptr)},
			};
			for (const physics::PhysicsFieldInfo &field : physics::PhysicsFieldsOf(record.Boundary)) {
				const auto value = record.Value(field.Field);
				row[std::string(field.Name)] = value ? json(*value) : json(nullptr);
			}
			return row;
		}
	}

	// Installs physics-observation rows for a data-factory session.
	inline void AddPhysicsObservationTools(Surface &surface, world::DataFactorySession &session) {
		surface.Add(
			Tool{
				"physics_observation_hooks",
				"Lists the stable physics stage hook names, the fields each one's records carry, and how "
				"many "
				"completed records a world keeps.",
				[] { return json{{"type", "object"}, {"additionalProperties", false}}; },
				[](const json &arguments, std::string &failure) -> json {
					if (!arguments.is_object() || !arguments.empty()) {
						failure = "validation_failed: physics_observation_hooks takes no arguments";
						return nullptr;
					}
					json hooks = json::array();
					for (const std::string_view hook : physics::PhysicsObservationHooks())
						hooks.push_back(hook);
					json fields = json::object();
					for (const physics::PhysicsFieldInfo &field : physics::PhysicsFields())
						fields[std::string(physics::PhysicsHookOf(field.Boundary))].push_back(field.Name);
					return json{
						{"hooks", std::move(hooks)},
						{"fields", std::move(fields)},
						{"capacity", physics::PhysicsObservationLog::CAPACITY}
					};
				}
			}
		);
		surface.Add(
			Tool{
				"physics_observation_records",
				"Returns the newest completed physics stage records for one factory-owned world, for "
				"Workspace "
				"(root 0) and every ViewportFrame with physics. A world "
				"records only while somebody reads it: the first call turns recording on and returns "
				"`was_recording: false`, and later calls return what steps since then produced. Pass "
				"`subscribe: "
				"false` to turn it off; disconnecting does the same. Unavailable fields are null. "
				"The read cannot change physics state.",
				[] {
					return json{
						{"type", "object"},
						{"properties",
						 {{"instance_id", {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}}},
						  {"expected_tick", {{"type", "integer"}, {"minimum", 0}}},
						  {"expected_world_epoch", {{"type", "integer"}, {"minimum", 0}}},
						  {"expected_world_version", {{"type", "integer"}, {"minimum", 0}}},
						  {"subscribe", {{"type", "boolean"}}}}},
						{"required",
						 {"instance_id", "expected_tick", "expected_world_epoch", "expected_world_version"}},
						{"additionalProperties", false}
					};
				},
				[&session](const json &arguments, std::string &failure) -> json {
					if (!arguments.is_object()) {
						failure = "validation_failed: arguments must be an object";
						return nullptr;
					}
					for (auto field = arguments.begin(); field != arguments.end(); ++field)
						if (field.key() != "instance_id" && field.key() != "expected_tick" &&
							field.key() != "expected_world_epoch" &&
							field.key() != "expected_world_version" && field.key() != "subscribe") {
							failure = "validation_failed: unknown argument: " + field.key();
							return nullptr;
						}
					std::string instance;
					if (!data_factory_read_fence::InstanceId(arguments, instance, failure)) return nullptr;
					json fence;
					if (!data_factory_read_fence::Validate(&session, instance, arguments, fence, failure))
						return fence;
					bool subscribe = true;
					if (!SubscribeArgument(arguments, subscribe, failure)) return nullptr;
					world::Universe &universe = session.UniverseOf();
					const world::WorldId id = universe.Find(core::Name(instance));
					if (!id.IsValid()) {
						failure = "validation_failed: world is unavailable";
						return nullptr;
					}
					std::vector<physics::PhysicsObservationRecord> copied;
					uint64_t overwritten = 0;
					bool available = false;
					bool wasRecording = false;
					if (universe.Enter(id, [&](ecs::Store &store) {
							wasRecording = SubscribeHooks(store, core::HookFamily::Physics, subscribe);
							available = store.Resource<physics::PhysicsObservationLog>() != nullptr;
							copied = physics::CopyPhysicsObservationRecords(store);
							overwritten = physics::OverwrittenPhysicsObservationRecords(store);
						}) != world::WorldStatus::Ok) {
						failure = "unavailable: world cannot be entered";
						return nullptr;
					}
					json records = json::array();
					for (const auto &record : copied)
						records.push_back(physics_observation_detail::Record(record));
					json hooks = json::array();
					for (const std::string_view hook : physics::PhysicsObservationHooks())
						hooks.push_back(hook);
					return json{
						{"status", "ok"},
						{"instance_id", instance},
						{"available", available},
						{"was_recording", wasRecording},
						{"hooks", std::move(hooks)},
						{"records", std::move(records)},
						{"capacity", physics::PhysicsObservationLog::CAPACITY},
						{"overwritten", overwritten}
					};
				}
			}
		);
	}

}

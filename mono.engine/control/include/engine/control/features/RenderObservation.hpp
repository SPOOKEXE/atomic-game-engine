#pragma once

// Tools over a renderer's `render` hook family. A client-tier host supplies the
// records as JSON, so the control module does not depend on a renderer.
// @tier L13 · shared

#include <engine/control/HookClient.hpp>
#include <engine/control/Surface.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace engine::control::features {

	// How many records one call returns, unless it asks for fewer, and at most.
	//@{
	inline constexpr size_t RENDER_OBSERVATION_DEFAULT_LIMIT = 256;
	inline constexpr size_t RENDER_OBSERVATION_MAX_LIMIT = 2048;
	//@}

	// Which records one call wants.
	struct RenderObservationRequest {
		// Records with a greater sequence. Zero starts at the oldest one held.
		uint64_t After = 0;
		size_t Limit = RENDER_OBSERVATION_DEFAULT_LIMIT;
		// Only this hook or world. Empty means every one.
		//@{
		std::string Hook;
		std::string World;
		//@}
		// Whether the family stays on for the connected client after this call.
		bool Subscribe = true;
	};

	// What the host's renderer held for it.
	struct RenderObservationReply {
		// Whether the client had the family on before this call.
		bool WasRecording = false;
		// Records replaced before anybody could read them.
		uint64_t Overwritten = 0;
		// Where the next call continues.
		uint64_t NextAfter = 0;
		// Whether records after `NextAfter` were held back by the limit.
		bool More = false;
		// One object per record, oldest first. Unmeasured fields are null.
		std::vector<nlohmann::json> Records;
	};

	// What a host provides for the two tools.
	struct RenderObservationProvider {
		// Each hook's name, with the counters its records carry.
		std::function<nlohmann::json()> Hooks;
		std::function<RenderObservationReply(const RenderObservationRequest &)> Read;
	};

	namespace render_observation_detail {
		// Reads the tool's arguments, or sets `failure`.
		inline bool
		Request(const nlohmann::json &arguments, RenderObservationRequest &request, std::string &failure) {
			if (!arguments.is_object()) {
				failure = "validation_failed: arguments must be an object";
				return false;
			}
			for (auto field = arguments.begin(); field != arguments.end(); ++field) {
				const std::string &name = field.key();
				if (name == "hook" || name == "world") {
					if (!field->is_string()) {
						failure = "validation_failed: " + name + " must be a string";
						return false;
					}
					(name == "hook" ? request.Hook : request.World) = field->get<std::string>();
				} else if (name == "after" || name == "limit") {
					if (!field->is_number_integer() || field->get<int64_t>() < 0) {
						failure = "validation_failed: " + name + " must be a whole number";
						return false;
					}
					if (name == "after")
						request.After = field->get<uint64_t>();
					else
						request.Limit = field->get<size_t>();
				} else if (name != "subscribe") {
					failure = "validation_failed: unknown argument: " + name;
					return false;
				}
			}
			if (request.Limit == 0 || request.Limit > RENDER_OBSERVATION_MAX_LIMIT) {
				failure =
					"validation_failed: limit must be 1 to " + std::to_string(RENDER_OBSERVATION_MAX_LIMIT);
				return false;
			}
			return SubscribeArgument(arguments, request.Subscribe, failure);
		}
	}

	// Lists the render hook names and their counters.
	inline Tool RenderObservationHooksTool(std::function<nlohmann::json()> hooks) {
		return {
			.Name = "render_observation_hooks",
			.Description = "Lists the stable render pipeline hook names and the counters each one's records "
						   "carry.",
			.Schema = [] { return nlohmann::json{{"type", "object"}, {"additionalProperties", false}}; },
			.Call = [hooks = std::move(hooks)](const nlohmann::json &arguments, std::string &failure)
				-> nlohmann::json {
				if (!arguments.is_object() || !arguments.empty()) {
					failure = "validation_failed: render_observation_hooks takes no arguments";
					return nullptr;
				}
				return {{"hooks", hooks()}};
			},
		};
	}

	// Reads the records, and keeps the family on for the client.
	inline Tool RenderObservationRecordsTool(
		std::function<RenderObservationReply(const RenderObservationRequest &)> read
	) {
		return {
			.Name = "render_observation_records",
			.Description =
				"Returns completed frame, view, node, pass and stage records of this program's renderer, "
				"oldest "
				"first. The renderer records only while somebody reads it: the first call turns recording on "
				"and "
				"returns `was_recording: false`, and later calls return what frames since then produced. "
				"Pass "
				"`next_after` back as `after` to continue, and `subscribe: false` to turn recording off; "
				"disconnecting does the same. Unavailable fields are null. Device times arrive later than "
				"the "
				"frame they time, as `render.pass-gpu` records, and only while full profiling is on.",
			.Schema =
				[] {
					return nlohmann::json{
						{"type", "object"},
						{"properties",
						 {{"hook", {{"type", "string"}}},
						  {"world", {{"type", "string"}}},
						  {"after", {{"type", "integer"}, {"minimum", 0}}},
						  {"limit",
						   {{"type", "integer"}, {"minimum", 1}, {"maximum", RENDER_OBSERVATION_MAX_LIMIT}}},
						  {"subscribe", {{"type", "boolean"}}}}},
						{"additionalProperties", false}
					};
				},
			.Call = [read = std::move(read)](const nlohmann::json &arguments, std::string &failure)
				-> nlohmann::json {
				RenderObservationRequest request;
				if (!render_observation_detail::Request(arguments, request, failure)) return nullptr;
				RenderObservationReply reply = read(request);
				return {
					{"was_recording", reply.WasRecording},
					{"records", std::move(reply.Records)},
					{"next_after", reply.NextAfter},
					{"more", reply.More},
					{"overwritten", reply.Overwritten}
				};
			},
		};
	}
}

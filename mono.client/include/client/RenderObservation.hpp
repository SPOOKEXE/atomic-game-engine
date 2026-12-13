#pragma once

// A renderer's `render` hook records as the control tools serve them, for every
// program that draws: the client, and Studio on top of it.

#include <engine/control/HookRegistry.hpp>
#include <engine/control/features/RenderObservation.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>

#include <nlohmann/json.hpp>
#include <string>

namespace engine::render {
	class Renderer;
}

namespace client {

	// One record as a JSON object. A field its record did not measure is null.
	//@{
	nlohmann::json RenderRecordJson(const engine::render::RenderStageRecord &record);
	nlohmann::json RenderRecordJson(const engine::render::RenderNodeRecord &record);
	nlohmann::json RenderRecordJson(const engine::render::RenderReleaseRecord &record);
	//@}

	// Every render hook with the counters its records carry.
	nlohmann::json RenderHookList();

	// Answers one read on the renderer's thread, and turns the family on or off for
	// the connected client as the request says.
	engine::control::features::RenderObservationReply ReadRenderObservation(
		engine::render::Renderer &renderer, const engine::control::features::RenderObservationRequest &request
	);

	// Installs `render_observation_hooks` and `render_observation_records`. The
	// renderer outlives the lease.
	engine::control::HookLease ActivateRenderObservationHook(
		engine::control::HookRegistry &hooks, engine::render::Renderer &renderer, std::string &failure
	);
}

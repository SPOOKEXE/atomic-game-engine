#pragma once

// `VegetationService`: plant species, layers and harvesting for scripts, over
// `engine/vegetation`.
//
// Its signals carry one table. `PlantsCleared` and `PlantsRestored` give
// `{ Layer, Position, Radius }` and `LayerGrown` gives `{ Layer }`; each machine
// hears of its own layers, at the barrier after it happened.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/script/Codec.hpp>
#include <engine/vegetation/Streaming.hpp>

namespace engine::script {
	struct ServiceSurface;

	// Which signal tells of an event.
	core::Name VegetationSignalName(vegetation::VegetationEvent::Kind kind);

	// The handler's table without `Layer`, which each language adds as an instance.
	ScriptValue VegetationEventPayload(const vegetation::VegetationEvent &event);

	const ServiceSurface &VegetationServiceSurface();
}

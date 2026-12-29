#pragma once

// The Effect Timeline panel: a `VisualEffect`'s events as rows against time. The other way it
// shows them, as a graph, is in `EffectGraph.hpp`.
//
// Reading the world, drawing, and applying what was asked are three steps, because
// a panel draws outside `Universe::Enter`, and because each can then be tested
// without an editor.

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/game/Values.hpp>
#include <engine/world/Universe.hpp>

#include <string>
#include <utility>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	class CommandLog;

	// One event, as the panel shows it.
	struct EffectTimelineRow {
		engine::ecs::Entity Event{};
		engine::effects::EffectEvent Values{};
		std::string Target{};
		// The class of the target, or empty when the event has none.
		std::string Kind{};
		std::string Source{};
		// Seconds it stays busy after its time, repeats and fade included.
		double Length = 0.0;
		// Whether `Duration` means anything to the target.
		bool Lasts = false;
	};

	struct EffectTimelineView {
		engine::ecs::Entity Effect{};
		std::string Name{};
		double Length = 0.0;
		double Position = 0.0;
		bool Playing = false;
		std::vector<EffectTimelineRow> Rows{};
		// What an event can act on here.
		std::vector<std::pair<engine::ecs::Entity, std::string>> Targets{};
	};

	// What the panel remembers between frames.
	struct EffectTimelinePanel {
		// The effect shown. It stays when something outside it is selected.
		uint64_t Store = 0;
		engine::ecs::Entity Effect{};
		// The bar held by the mouse, the property it moves and what that was.
		engine::ecs::Entity Dragged{};
		engine::core::Name Property{};
		engine::game::PropertyValue Before{};
		float From = 0.0f;
		// The time axis while a bar is held, so that it does not run away.
		double Span = 0.0;
		// Whether the parts are shown as a graph, by what starts what, and not against time.
		bool AsGraph = false;
	};

	// What one frame of the panel asked for.
	struct EffectTimelineAction {
		enum class Kind { None, Play, Stop, Select, Add, Remove, Drag, Drop };
		Kind What = Kind::None;
		// The event, or for `Add` the target.
		engine::ecs::Entity Subject{};
		engine::core::Name Property{};
		float Value = 0.0f;
	};

	// The effect an instance is, or is a part of. Null for any other.
	engine::ecs::Entity EffectOf(const engine::ecs::Store &store, engine::ecs::Entity instance);

	// For how many seconds a new event keeps `target` on, or 0 when it only happens.
	float EffectEventStays(const engine::ecs::Store &store, engine::ecs::Entity target);

	// When an event happens that waits for particles, in words.
	std::string EffectEventWhen(const EffectTimelineRow &row);

	// Everything the panel shows of `effect`.
	EffectTimelineView ReadEffectTimeline(const engine::ecs::Store &store, engine::ecs::Entity effect);

	// Draws the rows and says what the author did to them.
	//
	// @param selected The event drawn as selected.
	// @param editable Whether bars can be dragged and events added.
	EffectTimelineAction DrawEffectTimeline(
		const EffectTimelineView &view,
		EffectTimelinePanel &panel,
		engine::ecs::Entity selected,
		bool editable
	);

	// Does what `action` asks of the world. A drag writes as it goes and is one step of
	// undo when it is let go.
	//
	// @param made Set to the event `Add` made.
	// @return Whether the world was edited.
	bool ApplyEffectTimeline(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		CommandLog &commands,
		EffectTimelinePanel &panel,
		const EffectTimelineAction &action,
		engine::ecs::Entity &made
	);
}

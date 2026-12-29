#include "EffectTimeline.hpp"

#include "EditorState.hpp"
#include "EffectGraph.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/ui/Metrics.hpp>
#include <engine/ui/Theme.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <imgui.h>
#include <studio/Commands.hpp>
#include <studio/Editor.hpp>

namespace studio {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::effects::EffectEvent;
	using engine::effects::EffectTrigger;
	using engine::effects::VisualEffect;

	namespace {
		const engine::ecs::PropertyDescriptor *PropertyOf(const Store &store, Entity instance, Name name) {
			for (const auto &property : store.PropertiesOf(instance))
				if (property.Name == name) return &property;
			return nullptr;
		}

		// The classes an event acts on, which of them stay on for a while, and for how
		// long a new event keeps them on. An emitter's is a burst.
		struct Actable {
			Name Class;
			bool Lasts;
			float Duration = 0.0f;
		};
		const std::vector<Actable> &Actables() {
			static const std::vector<Actable> classes{
				{Name("ParticleEmitter"), true},
				{Name("ParticleEmitter2D"), true},
				{Name("Beam"), true, 0.25f},
				{Name("Trail"), true, 0.25f},
				{Name("Light"), true, 0.25f},
				{Name("ProjectedDecal"), false},
				{Name("Sound"), false},
				{Name("VisualEffect"), false},
			};
			return classes;
		}
		const Actable *ActableOf(const Store &store, Entity instance) {
			for (const Actable &row : Actables())
				if (const auto type = engine::ecs::Classes::Find(row.Class);
					type.IsValid() && store.IsA(instance, type))
					return &row;
			return nullptr;
		}

		void CollectTargets(const Store &store, Entity under, EffectTimelineView &view) {
			store.EachChild(under, [&](Entity child) {
				if (ActableOf(store, child) != nullptr)
					view.Targets.emplace_back(child, std::string(store.InstanceNameOf(child).Text()));
				// Another effect is played whole, so its parts are its own.
				if (!store.Has<VisualEffect>(child)) CollectTargets(store, child, view);
			});
		}

		// A step between marks that keeps them apart, in the 1, 2, 5 series.
		double MarkStep(double span, float width) {
			const double room = span * 56.0 / std::max(width, 1.0f);
			const double decade = std::pow(10.0, std::floor(std::log10(std::max(room, 1.0e-6))));
			for (const double step : {1.0, 2.0, 5.0})
				if (decade * step >= room) return decade * step;
			return decade * 10.0;
		}
	}

	Entity EffectOf(const Store &store, Entity instance) {
		for (Entity at = instance; at != NULL_ENTITY; at = store.ParentOf(at))
			if (store.Has<VisualEffect>(at)) return at;
		return NULL_ENTITY;
	}

	float EffectEventStays(const Store &store, Entity target) {
		const Actable *const kind = ActableOf(store, target);
		return kind == nullptr ? 0.0f : kind->Duration;
	}

	std::string EffectEventWhen(const EffectTimelineRow &row) {
		const EffectEvent &event = row.Values;
		const char *when = "birth";
		char share[48];
		if (event.Trigger == EffectTrigger::ParticleDied)
			when = "death";
		else if (event.Trigger == EffectTrigger::ParticleLived) {
			const float from = event.LifeShare.Minimum * 100.0f, to = event.LifeShare.Maximum * 100.0f;
			if (from == to)
				std::snprintf(share, sizeof(share), "%.0f%% of the life", from);
			else
				std::snprintf(share, sizeof(share), "%.0f to %.0f%% of the life", from, to);
			when = share;
		}
		char which[48] = "each";
		if (event.Every > 1) std::snprintf(which, sizeof(which), "one in %d", event.Every);
		char text[200];
		std::snprintf(
			text,
			sizeof(text),
			"%s of %s %s particle",
			when,
			which,
			row.Source.empty() ? "(no source)" : row.Source.c_str()
		);
		return text;
	}

	EffectTimelineView ReadEffectTimeline(const Store &store, Entity effect) {
		EffectTimelineView view;
		if (effect == NULL_ENTITY || !store.Alive(effect) || !store.Has<VisualEffect>(effect)) return view;
		view.Effect = effect;
		view.Name = store.InstanceNameOf(effect).Text();
		view.Length = engine::effects::EffectLength(store, effect);
		view.Playing = engine::effects::EffectPlaying(store, effect);
		view.Position = engine::effects::EffectPosition(store, effect);
		store.EachChild(effect, [&](Entity child) {
			const EffectEvent *const event = store.Get<EffectEvent>(child);
			if (event == nullptr) return;
			EffectTimelineRow row{.Event = child, .Values = *event};
			if (event->Target != NULL_ENTITY && store.Alive(event->Target)) {
				row.Target = store.InstanceNameOf(event->Target).Text();
				row.Kind = store.ClassOf(event->Target).IsValid()
							   ? engine::ecs::Classes::Describe(store.ClassOf(event->Target)).Name.Text()
							   : "";
				const Actable *const kind = ActableOf(store, event->Target);
				row.Lasts = kind != nullptr && kind->Lasts;
			}
			if (event->Source != NULL_ENTITY && store.Alive(event->Source))
				row.Source = store.InstanceNameOf(event->Source).Text();
			row.Length = engine::effects::EffectEventLength(store, *event);
			view.Rows.push_back(std::move(row));
		});
		CollectTargets(store, effect, view);
		// A 2D emitter hangs under the element it draws in, so one that an effect in
		// the same element plays is beside the effect.
		store.EachChild(store.ParentOf(effect), [&](Entity child) {
			if (store.Has<engine::effects::InterfaceEmitter>(child))
				view.Targets.emplace_back(child, std::string(store.InstanceNameOf(child).Text()));
		});
		return view;
	}

	EffectTimelineAction DrawEffectTimeline(
		const EffectTimelineView &view, EffectTimelinePanel &panel, Entity selected, bool editable
	) {
		using Kind = EffectTimelineAction::Kind;
		EffectTimelineAction action;

		if (ImGui::Button(view.Playing ? "Stop" : "Play"))
			action.What = view.Playing ? Kind::Stop : Kind::Play;
		ImGui::SameLine();
		ImGui::BeginDisabled(!editable);
		if (ImGui::Button("Add event")) ImGui::OpenPopup("add-event");
		ImGui::SameLine();
		ImGui::BeginDisabled(
			std::ranges::find(view.Rows, selected, &EffectTimelineRow::Event) == view.Rows.end()
		);
		if (ImGui::Button("Remove")) action = {.What = Kind::Remove, .Subject = selected};
		ImGui::EndDisabled();
		if (ImGui::BeginPopup("add-event")) {
			for (const auto &[target, name] : view.Targets) {
				ImGui::PushID(static_cast<int>(target.Id));
				if (ImGui::Selectable(name.c_str())) action = {.What = Kind::Add, .Subject = target};
				ImGui::PopID();
			}
			if (view.Targets.empty())
				ImGui::TextDisabled("Put an emitter, beam, light, decal or sound under the effect first");
			ImGui::EndPopup();
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::Text("%s  %.2f / %.2f s", view.Name.c_str(), view.Position, view.Length);

		if (view.Rows.empty()) {
			ImGui::TextDisabled("No events");
			return action;
		}

		const float height = ImGui::GetFrameHeight();
		const float names = engine::ui::Scaled(190.0f);
		const float grip = engine::ui::Scaled(5.0f);
		const double span = panel.Dragged != NULL_ENTITY ? panel.Span : std::max(view.Length * 1.15, 0.25);
		if (!ImGui::BeginChild("rows", {}, ImGuiChildFlags_None)) {
			ImGui::EndChild();
			return action;
		}
		ImDrawList *const draw = ImGui::GetWindowDrawList();
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const float left = origin.x + names;
		const float width = std::max(ImGui::GetContentRegionAvail().x - names - grip, 1.0f);
		const float bottom = origin.y + height * static_cast<float>(view.Rows.size() + 1);
		const auto at = [&](double seconds) { return left + static_cast<float>(seconds / span) * width; };

		// The ruler.
		const double step = MarkStep(span, width);
		for (int mark = 0; mark * step <= span; ++mark) {
			const float x = at(mark * step);
			draw->AddLine({x, origin.y}, {x, bottom}, ImGui::GetColorU32(ImGuiCol_Separator));
			char text[24];
			std::snprintf(text, sizeof(text), "%.3g", mark * step);
			draw->AddText({x + 3.0f, origin.y + 2.0f}, engine::ui::MutedColour(), text);
		}
		ImGui::Dummy({names + width, height});

		for (size_t index = 0; index < view.Rows.size(); ++index) {
			const EffectTimelineRow &row = view.Rows[index];
			const EffectEvent &event = row.Values;
			const float top = origin.y + height * static_cast<float>(index + 1);
			ImGui::PushID(static_cast<int>(row.Event.Id));

			ImGui::SetCursorScreenPos({origin.x, top});
			const std::string label = row.Target.empty() ? "no target" : row.Target;
			if (ImGui::Selectable(label.c_str(), row.Event == selected, 0, {names - grip, height}))
				action = {.What = Kind::Select, .Subject = row.Event};
			if (!row.Kind.empty()) ImGui::SetItemTooltip("%s", row.Kind.c_str());

			const bool on = event.Enabled && !row.Target.empty();
			const ImU32 colour = on ? engine::ui::AccentColour() : engine::ui::MutedColour();
			const float middle = top + height * 0.5f;
			const float half = height * 0.28f;
			if (event.Trigger != EffectTrigger::Time) {
				draw->AddText(
					{at(0.0) + grip, top + ImGui::GetStyle().FramePadding.y},
					colour,
					EffectEventWhen(row).c_str()
				);
				ImGui::PopID();
				continue;
			}

			// A solid bar while it is on, a thin one while it goes out, and a post where
			// it only happens.
			const bool lasts = row.Lasts && event.Duration > 0.0f;
			const int times = std::clamp(event.Repeat, 1, 64);
			for (int time = 0; time < times; ++time) {
				const double start = event.Time + double(time) * event.Interval;
				if (lasts) {
					draw->AddRectFilled(
						{at(start), middle - half}, {at(start + event.Duration), middle + half}, colour
					);
					if (event.FadeTime > 0.0f)
						draw->AddRectFilled(
							{at(start + event.Duration), middle - 1.0f},
							{at(start + event.Duration + event.FadeTime), middle + 1.0f},
							colour
						);
				} else
					draw->AddRectFilled(
						{at(start) - 1.5f, middle - half}, {at(start) + 1.5f, middle + half}, colour
					);
			}

			// The first occurrence is what the mouse holds: its body moves the event, its
			// end the time it lasts.
			const float begin = at(event.Time);
			const float end = std::max(at(event.Time + (lasts ? event.Duration : 0.0f)), begin + grip);
			const auto handle = [&](const char *id, float from, float to, const char *property, float value) {
				ImGui::SetCursorScreenPos({from, top});
				ImGui::InvisibleButton(id, {to - from, height});
				if (ImGui::IsItemHovered() || ImGui::IsItemActive())
					ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
				ImGui::SetItemTooltip("%s %.3f s", property, value);
				if (ImGui::IsItemActivated()) {
					action = {.What = Kind::Select, .Subject = row.Event};
					panel.Span = span;
				}
				if (!editable) return;
				const Name name(property);
				if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
					if (panel.Dragged != row.Event) panel.From = value;
					const double moved =
						ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 2.0f).x / width * span;
					const double asked = std::max(panel.From + moved, 0.0);
					// Held to hundredths, or to thousandths with Alt.
					const double unit = ImGui::GetIO().KeyAlt ? 1000.0 : 100.0;
					action = {
						Kind::Drag, row.Event, name, static_cast<float>(std::round(asked * unit) / unit)
					};
				} else if (ImGui::IsItemDeactivated() && panel.Dragged == row.Event)
					action = {Kind::Drop, row.Event, name, value};
			};
			if (row.Lasts) {
				handle("body", begin - grip, end, "Time", event.Time);
				handle("end", end, end + grip * 2.0f, "Duration", event.Duration);
			} else
				handle("body", begin - grip, begin + grip, "Time", event.Time);
			ImGui::PopID();
		}

		if (view.Playing) {
			const float x = at(std::min(view.Position, span));
			draw->AddLine({x, origin.y}, {x, bottom}, engine::ui::BrightColour());
		}
		// One item over the whole canvas, so the child knows its size.
		ImGui::SetCursorScreenPos({origin.x, bottom});
		ImGui::Dummy({names + width, 1.0f});
		ImGui::EndChild();
		return action;
	}

	bool ApplyEffectTimeline(
		Store &store,
		engine::world::WorldId world,
		CommandLog &commands,
		EffectTimelinePanel &panel,
		const EffectTimelineAction &action,
		Entity &made
	) {
		using Kind = EffectTimelineAction::Kind;
		made = NULL_ENTITY;
		switch (action.What) {
		case Kind::Play:
			(void)engine::effects::PlayEffectHere(store, panel.Effect);
			return false;
		case Kind::Stop:
			(void)engine::effects::StopEffectHere(store, panel.Effect, true);
			return false;
		case Kind::Add: {
			const Entity event = store.CreateInstance(engine::ecs::Classes::Find(Name("EffectEvent")));
			if (event == NULL_ENTITY) return false;
			if (!store.SetParent(event, panel.Effect)) {
				store.DestroyInstance(event);
				return false;
			}
			store.GetMutable<EffectEvent>(event)->Target = action.Subject;
			if (const Actable *kind = ActableOf(store, action.Subject))
				store.GetMutable<EffectEvent>(event)->Duration = kind->Duration;
			commands.RecordCreate(store, world, event, "Add an effect event");
			made = event;
			return true;
		}
		case Kind::Remove:
			if (!store.Alive(action.Subject) || !store.Has<EffectEvent>(action.Subject)) return false;
			commands.RecordDestroy(store, world, action.Subject, "Remove an effect event");
			store.DestroyInstance(action.Subject);
			return true;
		case Kind::Drag:
		case Kind::Drop: {
			const auto *const property =
				store.Alive(action.Subject) ? PropertyOf(store, action.Subject, action.Property) : nullptr;
			engine::game::PropertyValue now;
			if (property == nullptr || !engine::game::ReadProperty(store, action.Subject, *property, now)) {
				panel.Dragged = NULL_ENTITY;
				return false;
			}
			if (action.What == Kind::Drop) {
				panel.Dragged = NULL_ENTITY;
				if (engine::game::ValuesEqual(panel.Before, now)) return false;
				commands.RecordProperty(
					world, action.Subject, action.Property, panel.Before, now, "Move an effect event"
				);
				return true;
			}
			if (panel.Dragged != action.Subject || panel.Property != action.Property) {
				panel.Dragged = action.Subject;
				panel.Property = action.Property;
				panel.Before = now;
			}
			now.Float = action.Value;
			return engine::game::WriteAuthoredProperty(store, action.Subject, *property, now);
		}
		case Kind::Select:
		case Kind::None:
			break;
		}
		return false;
	}

	void Editor::DrawEffectTimelinePanel() {
		if (!ShowEffectTimeline || Universe == nullptr) return;
		if (!BeginPanel("Effect Timeline", &ShowEffectTimeline)) {
			ImGui::End();
			return;
		}
		EffectTimelinePanel &panel = State->EffectTimeline;
		const WorldId world = Active;
		const bool editable = world.IsValid() && !IsReplicaWorld(world) && Commands != nullptr;
		const Entity selected =
			SelectionWorld == world && !Selection.empty() ? Selection.back() : NULL_ENTITY;
		EffectTimelineView view;
		EffectGraphPanel &graph = State->EffectGraph;
		EffectGraphView web;
		if (world.IsValid())
			Universe->Enter(world, [&](Store &store) {
				if (panel.Store != store.Identity()) {
					panel = {.Store = store.Identity(), .AsGraph = panel.AsGraph};
					// Its canvas points at the graph beside it, so both are made anew.
					graph = {};
				}
				if (selected != NULL_ENTITY && store.Alive(selected))
					if (const Entity effect = EffectOf(store, selected);
						effect != NULL_ENTITY && panel.Dragged == NULL_ENTITY)
						panel.Effect = effect;
				view = ReadEffectTimeline(store, panel.Effect);
				if (panel.AsGraph) web = ReadEffectGraph(store, panel.Effect);
			});
		if (view.Effect == NULL_ENTITY) {
			ImGui::TextDisabled("Select a VisualEffect");
			ImGui::End();
			return;
		}

		if (ImGui::Button(panel.AsGraph ? "Timeline" : "Graph")) panel.AsGraph = !panel.AsGraph;
		ImGui::SetItemTooltip("%s", panel.AsGraph ? "Show the events against time" : "Show what starts what");
		ImGui::SameLine();
		if (panel.AsGraph && web.Root != NULL_ENTITY) {
			DrawEffectGraphPanel(view, std::move(web), selected, editable);
			ImGui::End();
			return;
		}

		const EffectTimelineAction action = DrawEffectTimeline(view, panel, selected, editable);
		ImGui::End();
		if (action.What == EffectTimelineAction::Kind::None) return;
		if (action.What == EffectTimelineAction::Kind::Select) {
			Select(world, action.Subject, false);
			return;
		}
		Entity made = NULL_ENTITY;
		bool edited = false;
		Universe->Enter(world, [&](Store &store) {
			edited = ApplyEffectTimeline(store, world, *Commands, panel, action, made);
		});
		if (made != NULL_ENTITY) Select(world, made, false);
		if (edited) MarkModified();
	}

	void Editor::DrawEffectGraphPanel(
		const EffectTimelineView &view, EffectGraphView web, Entity selected, bool editable
	) {
		EffectTimelinePanel &panel = State->EffectTimeline;
		EffectGraphPanel &graph = State->EffectGraph;
		const WorldId world = Active;
		const bool played = ImGui::Button(view.Playing ? "Stop" : "Play");
		ImGui::SameLine();
		if (ImGui::Button("Fit")) graph.FrameWanted = true;
		ImGui::SameLine();
		ImGui::TextDisabled("Drag from a dot to wire up or add a part, Delete removes");
		ShowEffectGraph(graph, std::move(web));
		const EffectGraphAction action = DrawEffectGraph(graph, selected);
		if (action.Select != NULL_ENTITY) Select(world, action.Select, false);
		if (!played && action.Edits.empty()) return;

		Entity made = NULL_ENTITY;
		bool edited = false;
		// One thing done on the canvas is one step back, however many instances it took.
		std::optional<CommandLog::Batch> batch;
		if (Commands != nullptr) batch.emplace(*Commands, !action.Edits.empty());
		Universe->Enter(world, [&](Store &store) {
			if (played) {
				EffectTimelineAction asked;
				asked.What =
					view.Playing ? EffectTimelineAction::Kind::Stop : EffectTimelineAction::Kind::Play;
				(void)ApplyEffectTimeline(store, world, *Commands, panel, asked, made);
			}
			if (editable) edited = ApplyEffectGraph(store, world, *Commands, graph, action.Edits, made);
		});
		// What was not allowed is not shown either.
		if (!editable) graph.Shown.Signature = 0;
		if (batch.has_value()) batch->Finish();
		if (made != NULL_ENTITY) Select(world, made, false);
		if (edited) MarkModified();
	}
}

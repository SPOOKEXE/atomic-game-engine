#include "EffectGraph.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/scene/Components.hpp>
#include <engine/ui/NodeGraphPainter.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <functional>
#include <imgui.h>
#include <studio/Commands.hpp>
#include <unordered_set>

namespace studio {
	using engine::core::Name;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::ecs::Store;
	using engine::effects::EffectEvent;
	using engine::effects::EffectTrigger;
	using engine::effects::VisualEffect;
	namespace ang = engine::ang;

	namespace {
		constexpr const char *EFFECT = "effect", *EMITTER = "emitter", *STARTS = "starts",
							 *HAPPENS = "happens";
		constexpr const char *BORN = "born", *LIVED = "part way", *DIED = "gone";
		// Node types of the palette, and the class each makes.
		constexpr std::pair<const char *, const char *> LEAVES[] = {
			{"light", "PointLight"}, {"sound", "Sound"}, {"decal", "ProjectedDecal"}
		};
		constexpr const char *RIBBON = "ribbon", *CLOCK = "effect.happening";
		constexpr float COLUMN = 230.0f;
		// So many ways through the web are counted. One with more shows less than it makes.
		constexpr int MOST_WAYS = 20000;

		const char *PortOf(EffectTrigger trigger) {
			switch (trigger) {
			case EffectTrigger::ParticleBorn:
				return BORN;
			case EffectTrigger::ParticleLived:
				return LIVED;
			case EffectTrigger::ParticleDied:
				return DIED;
			case EffectTrigger::Time:
				break;
			}
			return STARTS;
		}

		bool Is(const Store &store, Entity instance, const char *type) {
			const auto found = engine::ecs::Classes::Find(Name(type));
			return found.IsValid() && store.IsA(instance, found);
		}

		std::string TypeOf(const Store &store, Entity instance) {
			if (store.Has<VisualEffect>(instance)) return EFFECT;
			if (store.Has<engine::effects::ParticleEmitter>(instance)) return EMITTER;
			if (Is(store, instance, "Light")) return "light";
			for (const auto &[type, name] : LEAVES)
				if (Is(store, instance, name)) return type;
			return RIBBON;
		}

		void Fold(uint64_t &key, uint64_t value) {
			key = (key ^ value) * 0x100000001b3ull;
		}

		struct Reader {
			const Store &World;
			EffectGraphView &View;
			std::unordered_map<uint64_t, size_t> At{};
			std::unordered_map<uint64_t, std::vector<EffectEvent>> Events{};
			int Ways = 0;

			size_t Node(Entity instance) {
				const auto [found, fresh] = At.try_emplace(instance.Id, View.Nodes.size());
				if (fresh)
					View.Nodes.push_back(
						{instance,
						 std::string(World.InstanceNameOf(instance).Text()),
						 TypeOf(World, instance)}
					);
				return found->second;
			}

			// The events of an effect and of what they start.
			void Read(Entity effect) {
				if (Events.contains(effect.Id)) return;
				Node(effect);
				std::vector<EffectEvent> &own = Events[effect.Id];
				std::vector<Entity> next;
				World.EachChild(effect, [&](Entity child) {
					const auto *event = World.Get<EffectEvent>(child);
					if (event == nullptr || event->Target == NULL_ENTITY || !World.Alive(event->Target))
						return;
					const bool timed = event->Trigger == EffectTrigger::Time;
					if (!timed && (event->Source == NULL_ENTITY || !World.Alive(event->Source))) return;
					Node(event->Target);
					if (!timed) Node(event->Source);
					const ang::Link link{
						EffectGraphId(timed ? effect : event->Source),
						PortOf(event->Trigger),
						EffectGraphId(event->Target),
						HAPPENS
					};
					const auto wire = std::ranges::find(View.Wires, link, &EffectGraphWire::Link);
					if (wire != View.Wires.end())
						wire->Events.push_back(child);
					else
						View.Wires.push_back({link, {child}});
					own.push_back(*event);
					if (World.Has<VisualEffect>(event->Target)) next.push_back(event->Target);
				});
				for (const Entity target : next)
					Read(target);
			}

			// Adds what `plays` of an effect make, and of what that starts.
			void Count(Entity effect, double plays, int depth) {
				if (depth >= engine::effects::MAX_EFFECT_DEPTH || ++Ways > MOST_WAYS) return;
				View.Nodes[At[effect.Id]].Total += plays;
				const std::vector<EffectEvent> &events = Events[effect.Id];
				std::unordered_map<uint64_t, double> born;
				const auto happens = [&](const EffectEvent &event, double times) {
					times *= std::clamp(static_cast<double>(event.Chance), 0.0, 1.0);
					if (!event.Enabled || (event.MaxDepth > 0 && depth >= event.MaxDepth)) return;
					if (World.Has<VisualEffect>(event.Target)) {
						Count(event.Target, times, depth + 1);
						return;
					}
					EffectGraphNode &node = View.Nodes[At[event.Target.Id]];
					const double made = times * (node.Type == EMITTER ? std::max(event.Count, 0) : 1);
					node.Total += made;
					born[event.Target.Id] += made;
				};
				for (const EffectEvent &event : events)
					if (event.Trigger == EffectTrigger::Time)
						happens(event, plays * std::max(event.Repeat, 1));
				// Emitters feed each other in any order, so a chain settles in as many rounds as
				// it has links.
				std::unordered_set<size_t> done;
				for (bool again = true; again;) {
					again = false;
					for (size_t index = 0; index < events.size(); ++index) {
						const EffectEvent &event = events[index];
						if (event.Trigger == EffectTrigger::Time || done.contains(index)) continue;
						const bool waits = std::ranges::any_of(events, [&](const EffectEvent &other) {
							const auto at = static_cast<size_t>(&other - events.data());
							return other.Target == event.Source && !done.contains(at) &&
								   other.Trigger != EffectTrigger::Time && at != index;
						});
						if (waits || !born.contains(event.Source.Id)) continue;
						done.insert(index);
						again = true;
						happens(event, born[event.Source.Id] / std::max(event.Every, 1));
					}
				}
			}
		};

		// The outermost effect that this one is in.
		Entity RootOf(const Store &store, Entity effect) {
			for (Entity above = effect; above != NULL_ENTITY; above = store.ParentOf(above))
				if (store.Has<VisualEffect>(above)) effect = above;
			return effect;
		}

		std::string TitleOf(const EffectGraphNode &node) {
			char text[32] = "";
			if (node.Total >= 10.0 || node.Total == std::floor(node.Total))
				std::snprintf(text, sizeof(text), "  x%.0f", node.Total);
			else
				std::snprintf(text, sizeof(text), "  x%.1f", node.Total);
			return (node.Name.empty() ? node.Type : node.Name) + text;
		}

		// Whether a wire from `from` to `to` closes a loop.
		bool Loops(const std::vector<ang::Link> &links, const std::string &from, const std::string &to) {
			std::vector<std::string> open{to};
			std::unordered_set<std::string> seen;
			while (!open.empty()) {
				const std::string at = std::move(open.back());
				open.pop_back();
				if (at == from) return true;
				if (!seen.insert(at).second) continue;
				for (const ang::Link &link : links)
					if (link.FromNode == at) open.push_back(link.ToNode);
			}
			return false;
		}

		Entity Make(Store &store, const char *type, const char *name, Entity parent) {
			const auto found = engine::ecs::Classes::Find(Name(type));
			const Entity made = found.IsValid() ? store.CreateInstance(found, name) : NULL_ENTITY;
			if (made == NULL_ENTITY || store.SetParent(made, parent)) return made;
			store.DestroyInstance(made);
			return NULL_ENTITY;
		}

		// A burst of five that is off by itself, which is the least one can see and add to.
		Entity MakeStars(Store &store, Entity effect) {
			const Entity stars = Make(store, "ParticleEmitter", "Stars", effect);
			if (stars == NULL_ENTITY) return stars;
			auto *settings = store.GetMutable<engine::effects::ParticleEmitter>(stars);
			settings->Enabled = false;
			settings->Rate = 0.0f;
			settings->Shape = engine::effects::ParticleShape::Sphere;
			settings->ShapeStyle = engine::effects::ParticleShapeStyle::Surface;
			settings->SpreadAngle = {};
			settings->EvenCount = 5;
			settings->EvenTurned = true;
			settings->Lifetime = {1.0f, 1.0f};
			settings->Additive = true;
			settings->LightEmission = 1.0f;
			settings->LightInfluence = 0.0f;
			settings->SoftParticles = true;
			return stars;
		}
	}

	const ang::Registry &EffectGraphTypes() {
		static const ang::Registry types = [] {
			ang::Registry made;
			(void)made.DefineType({.Id = CLOCK, .Label = "Happens", .Wire = {0.75f, 0.75f, 0.78f}});
			const ang::PortDef in{
				.Name = HAPPENS,
				.Type = CLOCK,
				.Dir = ang::Direction::Input,
				.Optional = true,
				.MaximumLinks = 0
			};
			const auto out = [](const char *name) {
				return ang::PortDef{.Name = name, .Type = CLOCK, .Dir = ang::Direction::Output};
			};
			const auto define = [&](const char *id, const char *label, std::vector<ang::PortDef> outputs) {
				(void)made.DefineNode(
					{.Id = id,
					 .Category = "Effect",
					 .Label = label,
					 .Inputs = {in},
					 .Outputs = std::move(outputs)}
				);
			};
			define(EFFECT, "Effect with five stars", {out(STARTS)});
			define(EMITTER, "Particles", {out(BORN), out(LIVED), out(DIED)});
			define("light", "Light", {});
			define("sound", "Sound", {});
			define("decal", "Projected decal", {});
			define(RIBBON, "Beam or trail", {});
			return made;
		}();
		return types;
	}

	std::string EffectGraphId(Entity instance) {
		return "n" + std::to_string(instance.Id);
	}

	EffectGraphView ReadEffectGraph(const Store &store, Entity effect) {
		EffectGraphView view;
		if (effect == NULL_ENTITY || !store.Alive(effect) || !store.Has<VisualEffect>(effect)) return view;
		view.Root = RootOf(store, effect);
		Reader reader{store, view};
		reader.Read(view.Root);
		// Effects inside that nothing starts yet are shown too, or one could not wire them up.
		const std::function<void(Entity)> under = [&](Entity parent) {
			store.EachChild(parent, [&](Entity child) {
				if (store.Has<VisualEffect>(child)) reader.Read(child);
				if (store.Has<engine::effects::ParticleEmitter>(child) &&
					!store.Has<engine::effects::InterfaceEmitter>(child) &&
					store.Get<engine::effects::ParticleEmitter>(child)->TrailOf == NULL_ENTITY)
					reader.Node(child);
				under(child);
			});
		};
		under(view.Root);
		reader.Count(view.Root, 1.0, 0);

		uint64_t key = 0xcbf29ce484222325ull;
		for (const EffectGraphNode &node : view.Nodes) {
			Fold(key, node.Instance.Id);
			Fold(key, std::hash<std::string>{}(node.Name));
			Fold(key, std::bit_cast<uint64_t>(node.Total));
		}
		for (const EffectGraphWire &wire : view.Wires) {
			Fold(key, std::hash<std::string>{}(wire.Link.FromNode + wire.Link.FromPort + wire.Link.ToNode));
			for (const Entity event : wire.Events)
				Fold(key, event.Id);
		}
		view.Signature = key;
		return view;
	}

	void ShowEffectGraph(EffectGraphPanel &panel, EffectGraphView view) {
		if (panel.Canvas != nullptr && view.Root == panel.Shown.Root &&
			view.Signature == panel.Shown.Signature)
			return;
		if (view.Root != panel.Shown.Root) {
			panel.Places.clear();
			panel.FrameWanted = true;
		}
		panel.Shown = std::move(view);
		std::vector<ang::NodeInstance> nodes;
		for (const EffectGraphNode &node : panel.Shown.Nodes)
			nodes.push_back({.Id = EffectGraphId(node.Instance), .Def = node.Type, .Version = 1});
		// A wire that closes a loop has no column to go to. The effect it starts again is the one
		// that says so, by how many times it plays.
		std::vector<ang::Link> links;
		for (const EffectGraphWire &wire : panel.Shown.Wires)
			if (!Loops(links, wire.Link.FromNode, wire.Link.ToNode)) links.push_back(wire.Link);
		if (panel.Canvas == nullptr) {
			panel.Canvas = std::make_unique<engine::angview::View>(
				panel.Graph, EffectGraphTypes(), engine::angview::Theme::Dark()
			);
			panel.Canvas->NodeTitle = [&panel](const ang::NodeInstance &node) -> std::string {
				for (const EffectGraphNode &shown : panel.Shown.Nodes)
					if (EffectGraphId(shown.Instance) == node.Id) return TitleOf(shown);
				return {};
			};
		}
		const engine::angview::Theme &theme = panel.Canvas->CurrentTheme();
		const auto places =
			engine::angview::ArrangeByDepth(nodes, links, COLUMN, [&](const ang::NodeInstance &node) {
				const auto def = EffectGraphTypes().FindNode(node.Def);
				const size_t rows = std::max<size_t>(1, def == nullptr ? 1 : def->Outputs.size());
				return theme.HeaderHeight + theme.NodePadding * 2.0f +
					   theme.RowHeight * static_cast<float>(rows);
			});
		for (size_t index = 0; index < nodes.size(); ++index) {
			const auto placed = panel.Places.find(nodes[index].Id);
			nodes[index].Position = placed != panel.Places.end() ? placed->second : places[index];
		}
		(void)panel.Graph.Load(std::move(nodes), std::move(links));
		panel.Canvas->GraphChanged();
		panel.Canvas->VisualsChanged();
		// The canvas follows the selection afresh, as its nodes are new.
		panel.Followed = NULL_ENTITY;
	}

	EffectGraphAction DrawEffectGraph(EffectGraphPanel &panel, Entity selected) {
		EffectGraphAction action;
		engine::angview::View &canvas = *panel.Canvas;
		if (selected != panel.Followed) {
			const std::string id = EffectGraphId(selected);
			std::vector<std::string> chosen;
			if (panel.Graph.FindNode(id) != nullptr) chosen.push_back(id);
			canvas.Select(std::move(chosen));
			panel.Followed = selected;
		}
		if (!ImGui::BeginChild("graph", {}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) {
			ImGui::EndChild();
			return action;
		}
		const ImVec2 room = ImGui::GetContentRegionAvail();
		canvas.SetViewport({room.x, room.y});
		if (std::exchange(panel.FrameWanted, false)) canvas.Frame(engine::angview::READABLE_ZOOM);
		const std::vector<std::string> before = canvas.Selection();
		(void)engine::ui::NodeGraphCanvas("##effect-graph", canvas);
		if (canvas.Selection() != before && canvas.Selection().size() == 1) {
			for (const EffectGraphNode &node : panel.Shown.Nodes)
				if (EffectGraphId(node.Instance) == canvas.Selection().front()) action.Select = node.Instance;
		} else if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
				   canvas.Hovered().Kind == engine::angview::HitKind::Link) {
			const size_t link = canvas.Hovered().Link;
			if (link < panel.Graph.Links().size()) {
				const auto wire =
					std::ranges::find(panel.Shown.Wires, panel.Graph.Links()[link], &EffectGraphWire::Link);
				if (wire != panel.Shown.Wires.end()) action.Select = wire->Events.front();
			}
		}
		if (action.Select != NULL_ENTITY) panel.Followed = action.Select;
		for (engine::ang::EditRecord &record : canvas.TakeEdits())
			for (ang::Edit &change : record.Applied)
				if (const auto *moved = std::get_if<ang::edit::MoveNode>(&change); moved != nullptr)
					panel.Places[moved->Node] = moved->Position;
				else
					action.Edits.push_back(std::move(change));
		ImGui::EndChild();
		return action;
	}

	bool ApplyEffectGraph(
		Store &store,
		engine::world::WorldId world,
		CommandLog &commands,
		EffectGraphPanel &panel,
		std::span<const ang::Edit> edits,
		Entity &made
	) {
		made = NULL_ENTITY;
		if (edits.empty()) return false;
		const EffectGraphView shown = panel.Shown;
		// Whatever comes of this, the canvas is made again from the world.
		panel.Shown.Signature = 0;
		bool edited = false;
		std::unordered_map<std::string, Entity> instances;
		for (const EffectGraphNode &node : shown.Nodes)
			if (store.Alive(node.Instance)) instances[EffectGraphId(node.Instance)] = node.Instance;
		const auto remove = [&](Entity instance, const char *what) {
			if (!store.Alive(instance)) return;
			commands.RecordDestroy(store, world, instance, what);
			store.DestroyInstance(instance);
			edited = true;
		};
		const auto find = [&](const std::string &id) {
			const auto found = instances.find(id);
			return found == instances.end() || !store.Alive(found->second) ? NULL_ENTITY : found->second;
		};

		for (const ang::Edit &change : edits) {
			if (const auto *add = std::get_if<ang::edit::AddNode>(&change); add != nullptr) {
				// A new part belongs to the effect whose wire asks for it.
				Entity owner = shown.Root;
				for (const ang::Edit &other : edits)
					if (const auto *link = std::get_if<ang::edit::AddLink>(&other);
						link != nullptr && link->Wire.ToNode == add->Node.Id)
						if (const Entity from = find(link->Wire.FromNode); from != NULL_ENTITY)
							owner = EffectOf(store, from);
				if (owner == NULL_ENTITY || !store.Alive(owner)) continue;
				Entity part = NULL_ENTITY;
				if (add->Node.Def == EFFECT) {
					part = Make(store, "VisualEffect", "Pop", owner);
					if (part == NULL_ENTITY) continue;
					const Entity stars = MakeStars(store, part);
					const Entity burst = Make(store, "EffectEvent", "Burst", part);
					if (burst != NULL_ENTITY) {
						store.GetMutable<EffectEvent>(burst)->Target = stars;
						store.GetMutable<EffectEvent>(burst)->Count = 5;
					}
				} else if (add->Node.Def == EMITTER) {
					part = MakeStars(store, owner);
				} else {
					for (const auto &[type, name] : LEAVES)
						if (add->Node.Def == type) part = Make(store, name, name, owner);
					if (part != NULL_ENTITY && store.Has<engine::scene::Light>(part))
						store.GetMutable<engine::scene::Light>(part)->Enabled = false;
				}
				if (part == NULL_ENTITY) continue;
				commands.RecordCreate(store, world, part, "Add a part to an effect");
				instances[add->Node.Id] = part;
				panel.Places[EffectGraphId(part)] = add->Node.Position;
				made = part;
				edited = true;
			} else if (const auto *link = std::get_if<ang::edit::AddLink>(&change); link != nullptr) {
				const Entity from = find(link->Wire.FromNode), to = find(link->Wire.ToNode);
				if (from == NULL_ENTITY || to == NULL_ENTITY) continue;
				const Entity owner = EffectOf(store, from);
				const Entity event =
					owner == NULL_ENTITY ? NULL_ENTITY : Make(store, "EffectEvent", "Pop", owner);
				if (event == NULL_ENTITY) continue;
				auto &values = *store.GetMutable<EffectEvent>(event);
				values.Target = to;
				values.Duration = EffectEventStays(store, to);
				values.Count = store.Has<engine::effects::ParticleEmitter>(to) ? 5 : 1;
				if (link->Wire.FromPort != STARTS) {
					values.Source = from;
					values.Trigger = link->Wire.FromPort == BORN	? EffectTrigger::ParticleBorn
									 : link->Wire.FromPort == LIVED ? EffectTrigger::ParticleLived
																	: EffectTrigger::ParticleDied;
				}
				commands.RecordCreate(store, world, event, "Wire up an effect");
				made = event;
				edited = true;
			} else if (const auto *cut = std::get_if<ang::edit::RemoveLink>(&change); cut != nullptr) {
				const auto wire = std::ranges::find(shown.Wires, cut->Wire, &EffectGraphWire::Link);
				if (wire == shown.Wires.end()) continue;
				for (const Entity event : wire->Events)
					remove(event, "Cut a wire of an effect");
			} else if (const auto *gone = std::get_if<ang::edit::RemoveNode>(&change); gone != nullptr) {
				const Entity instance = find(gone->Node);
				// The first effect is what is being looked at.
				if (instance == NULL_ENTITY || instance == shown.Root) continue;
				for (const EffectGraphWire &wire : shown.Wires)
					if (wire.Link.FromNode == gone->Node || wire.Link.ToNode == gone->Node)
						for (const Entity event : wire.Events)
							remove(event, "Cut a wire of an effect");
				remove(instance, "Remove a part of an effect");
			}
		}
		return edited;
	}
}

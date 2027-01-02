// What starts what in a web of effects, read from the world, shown on a canvas and edited there.

#include "EffectGraph.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <imgui.h>
#include <string>
#include <studio/Commands.hpp>

TEST_SUITE_ID("studio.effect_graph")
TEST_DEPENDS("studio.effect_timeline")
TEST_DEPENDS("engine.angview.view")

using engine::core::Name;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::effects::EffectEvent;
using engine::effects::EffectTrigger;

namespace {
	// One frame of a headless window with the canvas in it.
	struct Window {
		ImGuiContext *Handle = ImGui::CreateContext();
		Window() {
			ImGui::SetCurrentContext(Handle);
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = {1200.0f, 600.0f};
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
		~Window() {
			ImGui::DestroyContext(Handle);
		}
		Window(const Window &) = delete;
		Window &operator=(const Window &) = delete;

		ImVec2 Origin{};

		studio::EffectGraphAction Frame(studio::EffectGraphPanel &panel, Entity selected) {
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({});
			ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
			ImGui::Begin("graph", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
			Origin = ImGui::GetCursorScreenPos();
			auto action = studio::DrawEffectGraph(panel, selected);
			ImGui::End();
			ImGui::Render();
			return action;
		}
	};
}

TEST_CASE("a web of effects is counted, shown and wired up as a graph", "[studio][effects]") {
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("studio.effect-graph")});
	REQUIRE(world.IsValid());
	studio::CommandLog commands(universe);
	studio::EffectGraphPanel panel;
	Window window;
	// One star into five, into twenty-five, into a hundred and twenty-five.
	std::array<Entity, 3> effects, stars;
	Entity lamp;
	universe.Enter(world, [&](Store &store) {
		engine::effects::RegisterEffectClasses();
		engine::effects::InstallParticles(store, 1024);
		const auto make = [&](const char *type, const char *name, Entity parent) {
			const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(type)), name);
			REQUIRE(store.SetParent(made, parent));
			return made;
		};
		Entity parent = engine::scene::MakePart(store, {});
		for (size_t step = 0; step < 3; ++step) {
			parent = effects[step] = make("VisualEffect", "Step", parent);
			stars[step] = make("ParticleEmitter", "Stars", parent);
			*store.GetMutable<EffectEvent>(make("EffectEvent", "Burst", parent)) = {
				.Target = stars[step], .Count = 5
			};
		}
		for (size_t step = 0; step < 2; ++step)
			*store.GetMutable<EffectEvent>(make("EffectEvent", "Pop", effects[step])) = {
				.Target = effects[step + 1], .Source = stars[step], .Trigger = EffectTrigger::ParticleDied
			};
		lamp = make("PointLight", "Lamp", effects[0]);
	});

	const auto show = [&] {
		studio::EffectGraphView view;
		// Whichever of them is selected, the whole web is read.
		universe.Enter(world, [&](Store &store) { view = studio::ReadEffectGraph(store, effects[2]); });
		studio::ShowEffectGraph(panel, std::move(view));
	};
	const auto total = [&](Entity instance) {
		const auto &nodes = panel.Shown.Nodes;
		const auto found = std::ranges::find(nodes, instance, &studio::EffectGraphNode::Instance);
		return found == nodes.end() ? -1.0 : found->Total;
	};
	const auto apply = [&](const std::vector<engine::ang::Edit> &edits) {
		Entity made;
		universe.Enter(world, [&](Store &store) {
			(void)studio::ApplyEffectGraph(store, world, commands, panel, edits, made);
		});
		show();
		return made;
	};
	const auto event = [&](Entity which) {
		EffectEvent value;
		universe.Enter(world, [&](Store &store) { value = *store.Get<EffectEvent>(which); });
		return value;
	};

	show();
	CHECK(panel.Shown.Root == effects[0]);
	CHECK(panel.Shown.Nodes.size() == 6);
	REQUIRE(panel.Shown.Wires.size() == 5);
	CHECK(total(effects[1]) == 5.0);
	CHECK(total(stars[1]) == 25.0);
	CHECK(total(stars[2]) == 125.0);
	// What starts another stands to the left of it.
	const auto left = [&](Entity instance) {
		return panel.Graph.FindNode(studio::EffectGraphId(instance))->Position.X;
	};
	CHECK(left(effects[0]) < left(stars[0]));
	CHECK(left(stars[0]) < left(effects[1]));
	CHECK(left(stars[1]) < left(effects[2]));
	const uint64_t before = panel.Graph.Revision();
	show();
	CHECK(panel.Graph.Revision() == before);

	// A click on a node selects its instance, and a wire pulled from one to another is an event.
	(void)window.Frame(panel, NULL_ENTITY);
	const auto middle = [&](Entity instance) {
		const auto *shape = panel.Canvas->Geometry().Find(studio::EffectGraphId(instance));
		REQUIRE(shape != nullptr);
		return panel.Canvas->ToView({shape->Bounds.Centre().X, shape->Bounds.Min.Y + 8.0f});
	};
	const Vector2 at = middle(stars[1]);
	ImGuiIO &io = ImGui::GetIO();
	io.AddMousePosEvent(window.Origin.x + at.X, window.Origin.y + at.Y);
	(void)window.Frame(panel, NULL_ENTITY);
	Entity clicked;
	for (const bool down : {true, false}) {
		io.AddMouseButtonEvent(0, down);
		if (const auto action = window.Frame(panel, clicked); action.Select != NULL_ENTITY)
			clicked = action.Select;
	}
	CHECK(clicked == stars[1]);

	const std::string first = studio::EffectGraphId(stars[0]), last = studio::EffectGraphId(stars[2]);
	const size_t steps = commands.Depth();
	const Entity wire = apply({engine::ang::edit::AddLink{{first, "part way", last, "happens"}}});
	REQUIRE(wire != NULL_ENTITY);
	CHECK(event(wire).Source == stars[0]);
	CHECK(event(wire).Target == stars[2]);
	CHECK(event(wire).Trigger == EffectTrigger::ParticleLived);
	CHECK(total(stars[2]) == 125.0 + 25.0);
	CHECK(commands.Depth() == steps + 1);
	REQUIRE(commands.Undo());
	show();
	CHECK(total(stars[2]) == 125.0);

	// An effect pulled out of a star comes with five of its own, and one step takes it away.
	const Entity pop = apply(
		{engine::ang::edit::AddNode{{.Id = "effect1", .Def = "effect", .Position = {900.0f, 40.0f}}},
		 engine::ang::edit::AddLink{{studio::EffectGraphId(stars[2]), "gone", "effect1", "happens"}}}
	);
	REQUIRE(pop != NULL_ENTITY);
	const Entity made = event(pop).Target;
	CHECK(total(made) == 125.0);
	CHECK(left(made) == 900.0f);
	universe.Enter(world, [&](Store &store) {
		CHECK(store.ParentOf(made) == effects[2]);
		CHECK(store.ParentOf(pop) == effects[2]);
	});
	CHECK(panel.Shown.Nodes.size() == 8);
	(void)apply({engine::ang::edit::RemoveNode{studio::EffectGraphId(made)}});
	CHECK(panel.Shown.Nodes.size() == 6);
	CHECK(panel.Shown.Wires.size() == 5);

	// The lamp is no part of it until something lights it, and then it stays on for a moment.
	const Entity light = apply(
		{engine::ang::edit::AddNode{{.Id = "light1", .Def = "light"}},
		 engine::ang::edit::AddLink{{first, "born", "light1", "happens"}}}
	);
	CHECK(event(light).Duration > 0.0f);
	CHECK(event(light).Target != lamp);
	(void)apply({engine::ang::edit::RemoveLink{
		{first, "born", studio::EffectGraphId(event(light).Target), "happens"}
	}});
	CHECK(panel.Shown.Wires.size() == 5);

	// The first effect cannot be removed. One that starts itself again is counted as deep as it
	// may go, and its wire does not lead anywhere on the canvas.
	(void)apply({engine::ang::edit::RemoveNode{studio::EffectGraphId(effects[0])}});
	CHECK(panel.Shown.Nodes.size() == 6);
	const Entity again =
		apply({engine::ang::edit::AddLink{{last, "gone", studio::EffectGraphId(effects[2]), "happens"}}});
	universe.Enter(world, [&](Store &store) { store.GetMutable<EffectEvent>(again)->MaxDepth = 4; });
	show();
	CHECK(total(stars[2]) == 125.0 + 625.0 + 3125.0);
	CHECK(panel.Shown.Wires.size() == 6);
	CHECK(panel.Graph.Links().size() == 5);
}

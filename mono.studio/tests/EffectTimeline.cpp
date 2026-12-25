#include "EffectTimeline.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <imgui.h>
#include <string>
#include <studio/Commands.hpp>
#include <studio/Presentation.hpp>

TEST_SUITE_ID("studio.effect_timeline")
TEST_DEPENDS("engine.effects.visual_effects")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::effects::EffectEvent;
using engine::effects::EffectTrigger;
using studio::EffectTimelineAction;
using studio::EffectTimelinePanel;
using studio::EffectTimelineView;

namespace {
	// A headless context the size of a docked panel.
	struct Context {
		ImGuiContext *Handle = nullptr;
		Context() {
			IMGUI_CHECKVERSION();
			Handle = ImGui::CreateContext();
			ImGui::SetCurrentContext(Handle);
			ImGuiIO &io = ImGui::GetIO();
			io.DisplaySize = {900.0f, 300.0f};
			io.DeltaTime = 1.0f / 60.0f;
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.Fonts->AddFontDefault();
			io.Fonts->Build();
		}
		~Context() {
			ImGui::DestroyContext(Handle);
		}
		Context(const Context &) = delete;
		Context &operator=(const Context &) = delete;

		EffectTimelineAction
		Frame(const EffectTimelineView &view, EffectTimelinePanel &panel, Entity selected) {
			ImGui::SetCurrentContext(Handle);
			ImGui::NewFrame();
			ImGui::SetNextWindowPos({});
			ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
			ImGui::Begin(
				"timeline", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings
			);
			const auto action = studio::DrawEffectTimeline(view, panel, selected, true);
			ImGui::End();
			ImGui::Render();
			return action;
		}
	};
}

TEST_CASE("an effect's events are read, dragged, added and undone on the timeline", "[studio][effects]") {
	engine::world::Universe universe;
	const auto world = universe.Create({.Name = Name("studio.effect-timeline")});
	REQUIRE(world.IsValid());
	studio::CommandLog commands(universe);
	EffectTimelinePanel panel;
	Context context;
	Entity effect, sparks, light, burst, glow, spread;

	universe.Enter(world, [&](Store &store) {
		engine::effects::RegisterEffectClasses();
		engine::effects::InstallParticles(store, 1024);
		store.SetResource(engine::effects::RibbonBuffer{});
		const auto make = [&](const char *type, const char *name, Entity parent) {
			const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(type)), name);
			REQUIRE(made != NULL_ENTITY);
			REQUIRE(store.SetParent(made, parent));
			return made;
		};
		const Entity part = engine::scene::MakePart(store, {});
		effect = make("VisualEffect", "Blast", part);
		sparks = make("ParticleEmitter", "Sparks", effect);
		store.GetMutable<engine::effects::ParticleEmitter>(sparks)->Enabled = false;
		light = make("PointLight", "Flash", effect);
		burst = make("EffectEvent", "Burst", effect);
		*store.GetMutable<EffectEvent>(burst) = {.Target = sparks, .Time = 0.5f, .Count = 12};
		glow = make("EffectEvent", "Glow", effect);
		*store.GetMutable<EffectEvent>(glow) = {.Target = light, .Time = 0.25f, .Duration = 0.5f};
		spread = make("EffectEvent", "Spread", effect);
		*store.GetMutable<EffectEvent>(spread) = {
			.Target = light, .Source = sparks, .Trigger = EffectTrigger::ParticleDied
		};

		CHECK(studio::EffectOf(store, glow) == effect);
		CHECK(studio::EffectOf(store, sparks) == effect);
		CHECK(studio::EffectOf(store, part) == NULL_ENTITY);
		// An emitter an effect asks is authored off and still shows in the viewport.
		CHECK(
			studio::ParticleEmitterVisibleInStudio(
				store, sparks, *store.Get<engine::effects::ParticleEmitter>(sparks)
			)
		);
		panel.Effect = effect;
	});
	const auto read = [&] {
		EffectTimelineView view;
		universe.Enter(world, [&](Store &store) { view = studio::ReadEffectTimeline(store, effect); });
		return view;
	};
	const auto apply = [&](const EffectTimelineAction &action) {
		Entity made;
		universe.Enter(world, [&](Store &store) {
			(void)studio::ApplyEffectTimeline(store, world, commands, panel, action, made);
		});
		return made;
	};
	const auto event = [&](Entity which) {
		EffectEvent value;
		universe.Enter(world, [&](Store &store) { value = *store.Get<EffectEvent>(which); });
		return value;
	};

	EffectTimelineView view = read();
	REQUIRE(view.Rows.size() == 3);
	CHECK(view.Name == "Blast");
	CHECK(view.Length == Catch::Approx(0.75));
	CHECK(view.Targets.size() == 2);
	CHECK(view.Rows[0].Target == "Sparks");
	CHECK(view.Rows[0].Kind == "ParticleEmitter");
	CHECK(view.Rows[1].Lasts);
	CHECK(view.Rows[2].Source == "Sparks");

	// The light's bar is found by where the cursor turns into a pair of arrows, dragged
	// to the right in steps, and let go.
	ImGuiIO &io = ImGui::GetIO();
	(void)context.Frame(view, panel, NULL_ENTITY);
	float from = 0.0f, row = 0.0f;
	for (float y = 30.0f; y < 160.0f && from == 0.0f; y += 6.0f)
		for (float x = 200.0f; x < 890.0f && from == 0.0f; x += 4.0f) {
			io.AddMousePosEvent(x, y);
			(void)context.Frame(view, panel, NULL_ENTITY);
			(void)context.Frame(view, panel, NULL_ENTITY);
			if (ImGui::GetMouseCursor() != ImGuiMouseCursor_ResizeEW) continue;
			io.AddMouseButtonEvent(0, true);
			const auto pressed = context.Frame(view, panel, NULL_ENTITY);
			CHECK(pressed.What == EffectTimelineAction::Kind::Select);
			if (pressed.Subject == glow)
				from = x, row = y;
			else {
				io.AddMouseButtonEvent(0, false);
				(void)context.Frame(view, panel, NULL_ENTITY);
			}
		}
	REQUIRE(from > 0.0f);
	const size_t before = commands.Depth();
	size_t dragged = 0;
	for (int move = 1; move <= 10; ++move) {
		io.AddMousePosEvent(from + 8.0f * static_cast<float>(move), row);
		const auto action = context.Frame(read(), panel, glow);
		dragged += action.What == EffectTimelineAction::Kind::Drag;
		CHECK((action.What != EffectTimelineAction::Kind::Drag || action.Property == Name("Time")));
		(void)apply(action);
	}
	CHECK(dragged >= 8);
	CHECK(event(glow).Time > 0.3f);
	CHECK(event(glow).Duration == 0.5f);
	CHECK(commands.Depth() == before);
	io.AddMouseButtonEvent(0, false);
	const auto dropped = context.Frame(read(), panel, glow);
	CHECK(dropped.What == EffectTimelineAction::Kind::Drop);
	(void)apply(dropped);
	CHECK(panel.Dragged == NULL_ENTITY);
	// However many steps the mouse took, one undo puts it back.
	CHECK(commands.Depth() == before + 1);
	REQUIRE(commands.Undo());
	CHECK(event(glow).Time == 0.25f);

	// An added light stays on for a moment, or it would never be seen.
	const Entity made = apply({.What = EffectTimelineAction::Kind::Add, .Subject = light});
	REQUIRE(made != NULL_ENTITY);
	CHECK(event(made).Target == light);
	CHECK(event(made).Duration > 0.0f);
	CHECK(read().Rows.size() == 4);
	(void)apply({.What = EffectTimelineAction::Kind::Remove, .Subject = made});
	CHECK(read().Rows.size() == 3);

	// The preview plays without writing a row that a save or a client would carry.
	(void)apply({.What = EffectTimelineAction::Kind::Play});
	universe.Enter(world, [&](Store &store) {
		for (int tick = 0; tick < 36; ++tick) {
			store.AdvanceTick(1.0f / 60.0f);
			REQUIRE(studio::AdvanceStudioParticlePreview(store, 1.0f / 60.0f, false, true));
		}
		CHECK(engine::effects::EffectPlaying(store, effect));
		const auto *playback = store.Get<engine::effects::EffectPlayback>(effect);
		CHECK((playback == nullptr || !playback->Playing));
		const uint32_t slot = store.Get<engine::effects::EmitterSlot>(sparks)->Index;
		REQUIRE(slot != engine::effects::NO_SLOT);
		CHECK(store.Resource<engine::effects::ParticleSystem>()->RuntimeStates[slot].Live == 12);
	});
	view = read();
	CHECK(view.Playing);
	CHECK(view.Position > 0.5);
	(void)apply({.What = EffectTimelineAction::Kind::Stop});
	CHECK_FALSE(read().Playing);

	// An effect in an element is offered the 2D emitters beside it, and bursts one.
	Entity twinkles;
	universe.Enter(world, [&](Store &store) {
		const auto make = [&](const char *type, const char *name, Entity parent) {
			const Entity child = store.CreateInstance(engine::ecs::Classes::Find(Name(type)), name);
			REQUIRE(store.SetParent(child, parent));
			return child;
		};
		const Entity screen = make("ScreenGui", "Hud", store.ParentOf(effect));
		const Entity card = make("Frame", "Card", screen);
		REQUIRE(store.SetParent(effect, card));
		twinkles = make("ParticleEmitter2D", "Twinkles", card);
	});
	view = read();
	REQUIRE(view.Targets.size() == 3);
	CHECK(view.Targets.back().first == twinkles);
	const Entity added = apply({.What = EffectTimelineAction::Kind::Add, .Subject = twinkles});
	CHECK(event(added).Duration == 0.0f);
	CHECK(read().Rows.back().Kind == "ParticleEmitter2D");
}

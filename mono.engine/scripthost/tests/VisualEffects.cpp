// A script builds an effect, plays it and stops it, and a client may play one the
// server made without writing it.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.scripthost.visual_effects")
TEST_DEPENDS("engine.effects.visual_effects")

using namespace engine;

TEST_CASE("scripts author, play and stop effects", "[scripting][effects]") {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	const bool luau = language == script::Language::Luau;
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	ecs::Store store("script.effects");
	scene::InstallServices(store);
	effects::InstallParticles(store, 1024);
	store.SetResource(effects::RibbonBuffer{});
	const auto runtime = script::MakeRuntime(store, language, {.Role = script::HostRole::OfBoth()});
	int made = 0;
	const auto run = [&](std::string_view source, bool local) {
		const std::string path = "effect-" + std::to_string(++made) + (luau ? ".luau" : ".js");
		if (store.Resource<script::SourceCache>() == nullptr) store.SetResource(script::SourceCache{});
		store.ResourceMutable<script::SourceCache>()->Set(core::Name(path), std::string(source));
		const auto instance = script::MakeScript(store, path, local ? "Client" : "Server", local);
		REQUIRE(store.SetParent(instance, scene::WorkspaceOf(store)));
		const bool ran = runtime->RunInstance(instance);
		INFO(runtime->LastError());
		CHECK(ran);
	};

	run(luau ? R"(
local host = Instance.new("Part", workspace)
host.Name = "Host"
local effect = Instance.new("VisualEffect", host)
effect.Name = "Blast"
local sparks = Instance.new("ParticleEmitter", effect)
sparks.Enabled = false
local event = Instance.new("EffectEvent", effect)
event.Target = sparks
event.Time = 0.5
event.Count = 7
event.Trigger = Enum.EffectTrigger.Time
assert(effect.TimeLength == 0.5 and not effect.Playing)
effect:Play()
)"
			 : R"(
const host = Instance.new("Part", workspace);
host.Name = "Host";
const effect = Instance.new("VisualEffect", host);
effect.Name = "Blast";
const sparks = Instance.new("ParticleEmitter", effect);
sparks.Enabled = false;
const event = Instance.new("EffectEvent", effect);
event.Target = sparks;
event.Time = 0.5;
event.Count = 7;
event.Trigger = Enum.EffectTrigger.Time;
if (effect.TimeLength !== 0.5 || effect.Playing) throw new Error("not at rest");
effect.Play();
)",
		false);
	const auto host = store.FindFirstChild(scene::WorkspaceOf(store), "Host");
	const auto effect = store.FindFirstChild(host, "Blast");
	REQUIRE(effect != ecs::NULL_ENTITY);
	const auto emitter =
		store.FindFirstChildOfClass(effect, ecs::Classes::Find(core::Name("ParticleEmitter")));
	REQUIRE(emitter != ecs::NULL_ENTITY);
	const auto tick = [&](int count) {
		for (int at = 0; at < count; ++at) {
			store.AdvanceTick(1.0f / 60.0f);
			scene::ResolveAttachments(store);
			(void)effects::StepEffects(store, 1.0f / 60.0f);
			(void)effects::RefreshEmitters(store);
			(void)effects::StepParticles(store, 1.0f / 60.0f);
		}
	};
	const auto live = [&]() -> uint32_t {
		const uint32_t slot = store.Get<effects::EmitterSlot>(emitter)->Index;
		return slot == effects::NO_SLOT ? 0
										: store.Resource<effects::ParticleSystem>()->RuntimeStates[slot].Live;
	};
	CHECK(store.Get<effects::EffectPlayback>(effect)->Playing);
	tick(20);
	CHECK(live() == 0);
	tick(16);
	CHECK(live() == 7);

	run(luau ? "workspace.Host.Blast:Stop(true)"
			 : "workspace.FindFirstChild('Host').FindFirstChild('Blast').Stop(true);",
		false);
	tick(2);
	CHECK(live() == 0);
	const uint32_t revision = store.Get<effects::EffectPlayback>(effect)->Revision;

	// A client's play is its own: it is seen here and the server's row is as it was.
	run(luau ? "workspace.Host.Blast:Play() assert(not pcall(function() workspace.Host.Blast.Looped = true "
			   "end))"
			 : "workspace.FindFirstChild('Host').FindFirstChild('Blast').Play();",
		true);
	tick(34);
	CHECK(live() == 7);
	CHECK(store.Get<effects::EffectPlayback>(effect)->Revision == revision);
	CHECK_FALSE(store.Get<effects::EffectPlayback>(effect)->Playing);
}

TEST_CASE("scripts make a 2D emitter, burst it and clear it", "[scripting][effects]") {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	const bool luau = language == script::Language::Luau;
	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	gui::RegisterGuiClasses();
	ecs::Store store("script.interface-effects");
	scene::InstallServices(store);
	effects::InstallParticles(store, 1024);
	store.SetResource(effects::RibbonBuffer{});
	const auto runtime = script::MakeRuntime(store, language, {.Role = script::HostRole::OfBoth()});
	int made = 0;
	const auto run = [&](std::string_view source) {
		const std::string path = "interface-effect-" + std::to_string(++made) + (luau ? ".luau" : ".js");
		if (store.Resource<script::SourceCache>() == nullptr) store.SetResource(script::SourceCache{});
		store.ResourceMutable<script::SourceCache>()->Set(core::Name(path), std::string(source));
		const auto instance = script::MakeScript(store, path, "Server", false);
		REQUIRE(store.SetParent(instance, scene::WorkspaceOf(store)));
		const bool ran = runtime->RunInstance(instance);
		INFO(runtime->LastError());
		CHECK(ran);
	};
	run(luau ? R"(
local screen = Instance.new("ScreenGui", game:GetService("StarterGui"))
screen.Name = "Hud"
local panel = Instance.new("Frame", screen)
panel.Size = UDim2.new(0, 200, 0, 100)
local sparks = Instance.new("ParticleEmitter2D", panel)
sparks.Name = "Sparks"
sparks.Enabled = false
sparks.Shape = Enum.ParticleEmitter2DShape.Border
sparks.EmissionMode = Enum.ParticleEmitter2DMode.Outward
sparks.BlendMode = Enum.ParticleBlendMode.Additive
sparks.Position = UDim2.new(0.5, 4, 0.5, 0)
sparks.Acceleration = Vector2.new(0, 400)
sparks.Lifetime = NumberRange.new(9, 9)
assert(sparks.Shape == Enum.ParticleEmitter2DShape.Border and sparks.Position.X.Offset == 4)
assert(not sparks:IsA("ParticleEmitter") and sparks:IsA("UIComponent"))
sparks:Emit(9)
local effect = Instance.new("VisualEffect", workspace)
effect.Name = "Reward"
local event = Instance.new("EffectEvent", effect)
event.Target = sparks
event.Count = 5
event.Trigger = Enum.EffectTrigger.Time
event.Time = 0.25
)"
			 : R"(
const screen = Instance.new("ScreenGui", game.GetService("StarterGui"));
screen.Name = "Hud";
const panel = Instance.new("Frame", screen);
panel.Size = UDim2.new(0, 200, 0, 100);
const sparks = Instance.new("ParticleEmitter2D", panel);
sparks.Name = "Sparks";
sparks.Enabled = false;
sparks.Shape = Enum.ParticleEmitter2DShape.Border;
sparks.EmissionMode = Enum.ParticleEmitter2DMode.Outward;
sparks.BlendMode = Enum.ParticleBlendMode.Additive;
sparks.Position = UDim2.new(0.5, 4, 0.5, 0);
sparks.Acceleration = Vector2.new(0, 400);
sparks.Lifetime = NumberRange.new(9, 9);
if (sparks.IsA("ParticleEmitter") || !sparks.IsA("UIComponent")) throw new Error("class");
sparks.Emit(9);
const effect = Instance.new("VisualEffect", workspace);
effect.Name = "Reward";
const event = Instance.new("EffectEvent", effect);
event.Target = sparks;
event.Count = 5;
event.Trigger = Enum.EffectTrigger.Time;
event.Time = 0.25;
)");
	const auto gui = scene::ServiceOf(store, ecs::Classes::Find(core::Name("StarterGui")));
	const auto panel = store.FindFirstChildOfClass(
		store.FindFirstChild(gui, "Hud"), ecs::Classes::Find(core::Name("Frame"))
	);
	const auto sparks = store.FindFirstChild(panel, "Sparks");
	REQUIRE(sparks != ecs::NULL_ENTITY);
	CHECK(store.Get<effects::InterfaceEmitter>(sparks)->Blend == effects::ParticleBlend::Additive);
	CHECK(store.Get<effects::InterfaceEmitter>(sparks)->Shape == effects::InterfaceEmitterShape::Border);

	gui::Compiled list;
	gui::CompileRequest request;
	request.Display.Width = 800.0f;
	request.Display.Height = 600.0f;
	effects::InterfaceParticleFrame frame;
	double seconds = 1.0;
	const auto drawn = [&](int frames) {
		for (int at = 0; at < frames; ++at) {
			seconds += 1.0 / 60.0;
			store.AdvanceTick(1.0f / 60.0f);
			(void)effects::StepEffects(store, 1.0f / 60.0f);
			list.Rebuild(store, request);
			effects::AdvanceInterfaceParticles(store, list.Commands(), list.Signature(), seconds, frame);
		}
		return frame.Particles.size();
	};
	CHECK(drawn(3) == 9);
	run(luau ? "game:GetService('StarterGui').Hud.Frame.Sparks:Clear() workspace.Reward:Play()"
			 : "game.GetService('StarterGui').FindFirstChild('Hud').FindFirstChild('Frame').FindFirstChild('"
			   "Sparks').Clear();"
			   "workspace.FindFirstChild('Reward').Play();");
	CHECK(drawn(3) == 0);
	CHECK(drawn(20) == 5);
}

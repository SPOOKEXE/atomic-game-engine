// The G08 slice through the real track clock, headless: a default character
// runs, strafes and backpedals through `Animate`'s 2D locomotion blend while an
// upper-body Reload plays, a full-body Stun cuts the Reload off, and a second
// Reload finishes. `Animate` runs from a Heartbeat handler on plain contexts;
// clip timelines, track time, the sync group and marker events are the
// engine's (`RefreshClipTimelines`, `AdvanceAnimationTracks`, the signal
// barrier). The graph itself is asserted in `engine.scripthost.animationgraph`.

#include <engine/ecs/Store.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.game.animate")
TEST_DEPENDS("engine.scripthost.animationgraph")
TEST_DEPENDS("engine.game.root-motion")

using namespace engine;

namespace game_animate_test {
	constexpr float TICK = 1.0f / 60.0f;
	constexpr int TICKS = 331;

	// Each Heartbeat steps `Animate` on the scripted velocity, plays the
	// actions on their ticks and records forwarded markers by tick; the last
	// tick checks them and writes the verdict to `workspace.Result`.
	constexpr const char *SCENARIO = R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
local G = require(PlayerModule:FindFirstChild('AnimationGraph'))
local Animate = require(PlayerModule:FindFirstChild('CharacterController'):FindFirstChild('Animate'))
local character = game:GetService('CharacterService'):CreateCharacter({Name = 'Runner'})
local board = workspace
board:SetAttribute('Result', 'unfinished')
local tick = 0
local steps = {}
local grabs, releases = {}, {}
local stunAt, stunEnd = 150, nil
local runtime
local failure
local function check(condition, message)
	if not condition and failure == nil then failure = `tick {tick}: {message}` end
end
local function velocity()
	if tick <= 60 then return Vector3.new(0, 0, -16) end     -- run forward
	if tick <= 120 then return Vector3.new(16, 0, 0) end     -- strafe right
	if tick <= 230 then return Vector3.new(-11.3, 0, -11.3) end -- forward left
	return Vector3.new(0, 0, 16)                              -- backpedal
end
local ctx = { Character = character, State = 'Running', Grounded = true, DeltaTime = 1 / 60, CFrame = CFrame.new() }
game:GetService('RunService').Heartbeat:Connect(function()
	tick += 1
	ctx.Velocity = velocity()
	Animate.Step(ctx)
	if runtime == nil then
		runtime = Animate.GetRuntime(character)
		G.ConnectMarker(runtime, 'Footstep', function(clip) table.insert(steps, tick) end)
		G.ConnectMarker(runtime, 'Grab', function() table.insert(grabs, tick) end)
		G.ConnectMarker(runtime, 'Release', function() table.insert(releases, tick) end)
	end
	if tick == 90 or tick == 240 then
		local reload = Animate.PlayAction(character, 'Reload', { FadeTime = 0.1 })
		check(reload ~= nil and #reload:GetMask() == 4, 'reload plays on the upper body')
	elseif tick == stunAt then
		Animate.PlayAction(character, 'Stun', { Slot = 'FullBody', FadeTime = 0.2 })
	end
	if stunEnd == nil and tick > stunAt and G.Describe(runtime).Actions.FullBody == nil then
		stunEnd = tick
	end
	if tick == 330 then
		check(stunEnd ~= nil and stunEnd >= stunAt + 70 and stunEnd <= stunAt + 76, `the stun ends by itself ({stunEnd})`)
		check(#grabs == 2, `Grab fired {#grabs} times`)
		check(#releases == 1 and releases[1] > 240, `Release fired only for the uninterrupted reload ({#releases})`)
		local previous = nil
		local during = 0
		for _, at in steps do
			if at > stunAt and at <= stunEnd then during += 1 end
			if previous ~= nil and not (previous <= stunAt and at > stunAt) then
				local gap = at - previous
				check(gap >= 12 and gap <= 24, `footsteps {gap} ticks apart at {at}: a duplicate or a lost step`)
			end
			previous = at
		end
		check(during == 0, `{during} footsteps under the stun`)
		check(#steps >= 12, `{#steps} footsteps in total`)
		local resumed = false
		for _, at in steps do
			if at > stunEnd and at <= stunEnd + 24 then resumed = true end
		end
		check(resumed, 'footsteps resume when the stun ends')
		board:SetAttribute('Steps', table.concat(steps, ','))
		board:SetAttribute('Result', failure or 'ok')
	end
end)
)";
}

TEST_CASE(
	"footsteps and action markers stay exact across blends, a reload and a stun", "[animation][characters]"
) {
	using namespace game_animate_test;
	scene::RegisterSceneClasses();
	script::RegisterScriptComponents();
	ecs::Store store("animate-slice");
	scene::InstallServices(store);
	store.SetResource(script::SourceCache{});
	REQUIRE(script::InstallDefaultPlayerScripts(store) != ecs::NULL_ENTITY);
	const auto runtime = script::MakeRuntime(store, script::Language::Luau);
	REQUIRE(runtime != nullptr);
	{
		const bool ok = runtime->Run(SCENARIO);
		INFO(runtime->LastError());
		REQUIRE(ok);
	}
	for (int tick = 0; tick < TICKS; ++tick) {
		store.AdvanceTick(TICK);
		(void)game::RefreshClipTimelines(store);
		(void)scene::AdvanceAnimationTracks(store);
		REQUIRE(runtime->Heartbeat(TICK));
		store.FlushSignals();
	}
	const bool ok = runtime->Run(
		"print('footsteps at ' .. workspace:GetAttribute('Steps'))\n"
		"assert(workspace:GetAttribute('Result') == 'ok', workspace:GetAttribute('Result'))"
	);
	INFO(runtime->LastError());
	CHECK(ok);
}

// The default `AnimationGraph` library, `Animations` clips and `Animate`
// controller, run as Luau against a headless world with one default character:
// state transitions, one transition per tick, blend weights, track reuse and
// the clip set the default graph plays. Track playback itself is asserted in
// `engine.scene.animation`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.animationgraph")
TEST_DEPENDS("engine.script.defaultplayerscripts")

using engine::ecs::Store;
using engine::script::Language;

namespace {
	// The modules and a character every case starts from.
	constexpr const char *PRELUDE = R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
local G = require(PlayerModule:FindFirstChild('AnimationGraph'))
local Animations = require(PlayerModule:FindFirstChild('Animations'))
local Animate = require(PlayerModule:FindFirstChild('CharacterController'):FindFirstChild('Animate'))
local character = game:GetService('CharacterService'):CreateCharacter({Name = 'Dancer'})
local animator = character:FindFirstChild('Humanoid'):FindFirstChild('Animator')
assert(animator ~= nil, 'the default character has an Animator under its Humanoid')
local clips = Animations.Get()
local function near(a, b) return math.abs(a - b) < 1e-4 end
local function trackCount()
	local count = 0
	for _, child in animator:GetChildren() do
		if child:IsA('AnimationTrack') then count += 1 end
	end
	return count
end
)";

	// Runs the prelude and `body` as one Luau chunk in a world with the default
	// player scripts installed.
	void RunCase(const std::string &body) {
		engine::scene::RegisterSceneClasses();
		engine::script::RegisterScriptComponents();
		Store store("animationgraph");
		engine::scene::InstallServices(store);
		store.SetResource(engine::script::SourceCache{});
		REQUIRE(engine::script::InstallDefaultPlayerScripts(store) != engine::ecs::NULL_ENTITY);
		const auto runtime = engine::script::MakeRuntime(store, Language::Luau);
		REQUIRE(runtime != nullptr);
		const std::string source = std::string(PRELUDE) + body;
		const bool ok = runtime->Run(source.c_str());
		INFO(runtime->LastError());
		REQUIRE(ok);
	}
}

TEST_CASE("the default clips are built once with their markers", "[scripting][animationgraph]") {
	RunCase(R"(
for _, name in Animations.Names() do
	local animation = clips[name]
	assert(animation ~= nil and animation:IsA('Animation'), name)
	assert(animation.RigId == 'R6', name)
	assert(animation.AnimationBuffer.DataSize > 0, name)
end
local steps = 0
for _, marker in clips.Walk.AnimationBuffer:GetMarkers() do
	if marker.Name == 'Footstep' then steps += 1 end
end
assert(steps == 2, 'two footsteps per walk cycle')
assert(Animations.Get() == clips, 'cached per world')
assert(#game:GetService('ReplicatedStorage'):FindFirstChild('DefaultAnimations'):GetChildren() == #Animations.Names())
)");
}

TEST_CASE(
	"a state machine takes one transition per tick and fades by its duration", "[scripting][animationgraph]"
) {
	RunCase(R"(
local plan = G.Compile(G.Output({
	G.StateMachine({
		Initial = 'A',
		States = { A = G.Clip('Idle', {Looped = true}), B = G.Clip('Walk', {Looped = true}), C = G.Clip('Run', {Looped = true}) },
		Transitions = {
			{ From = 'A', To = 'B', When = { Parameter = 'Go', Equals = true }, Duration = 0.3 },
			{ From = 'B', To = 'C', When = { Parameter = 'Go', Equals = true }, Duration = 0.3 },
			{ From = 'C', To = 'A', When = { Parameter = 'Back', Equals = true, AfterTime = 0.5 } },
		},
	}),
}), clips)
local runtime = G.New(plan, animator)
G.Update(runtime, { Go = false }, 1 / 60)
assert(G.Describe(runtime).States[1] == 'A')
assert(near(G.Describe(runtime).Weights.Idle, 1))
G.Update(runtime, { Go = true }, 1 / 60)
assert(G.Describe(runtime).States[1] == 'B', 'one transition, not two, on the tick both hold')
local walk
for index, binding in runtime.Plan.Bindings do
	if binding.Clip == 'Walk' then walk = runtime.Tracks[index] end
end
assert(near(walk.WeightTarget, 1) and near(walk.FadeTime, 0.3), 'the incoming track fades by the transition duration')
G.Update(runtime, { Go = true }, 1 / 60)
assert(G.Describe(runtime).States[1] == 'C')
G.Update(runtime, { Go = false, Back = true }, 0.25)
assert(G.Describe(runtime).States[1] == 'C', 'AfterTime holds the state')
G.Update(runtime, { Go = false, Back = true }, 0.3)
assert(G.Describe(runtime).States[1] == 'A')
)");
}

TEST_CASE("an uninterruptible transition blocks others until it finishes", "[scripting][animationgraph]") {
	RunCase(R"(
local plan = G.Compile(G.StateMachine({
	Initial = 'Stand',
	States = { Stand = G.Clip('Idle'), Hit = G.Clip('Land'), Fly = G.Clip('Fall') },
	Transitions = {
		{ From = 'Stand', To = 'Hit', When = { Parameter = 'Hit', Equals = true }, Duration = 0.5, Interruptible = false },
		{ From = '*', To = 'Fly', When = { Parameter = 'Fly', Equals = true }, Duration = 0.1 },
	},
}), clips)
local runtime = G.New(plan, animator)
G.Update(runtime, { Hit = true }, 0.1)
assert(G.Describe(runtime).States[1] == 'Hit')
G.Update(runtime, { Fly = true }, 0.2)
assert(G.Describe(runtime).States[1] == 'Hit', 'locked for the transition')
G.Update(runtime, { Fly = true }, 0.4)
assert(G.Describe(runtime).States[1] == 'Fly')
)");
}

TEST_CASE("blend weights sum to one and steady parameters make no calls", "[scripting][animationgraph]") {
	RunCase(R"(
local plan = G.Compile(G.BlendSpace1D('Speed', {
	{ Value = 0, Node = G.Clip('Idle', {Looped = true}) },
	{ Value = 8, Node = G.Clip('Walk', {Looped = true, SpeedParameter = 'Speed', ReferenceSpeed = 8}) },
	{ Value = 16, Node = G.Clip('Run', {Looped = true, SpeedParameter = 'Speed', ReferenceSpeed = 16}) },
}, { SyncGroup = 'Locomotion' }), clips)
local runtime = G.New(plan, animator)
assert(trackCount() == 3, 'one track per binding, loaded once')
local tracks = table.clone(runtime.Tracks)
assert(tracks[2].SyncGroup == 'Locomotion' and tracks[3].SyncGroup == 'Locomotion')
for _, speed in { 0, 2, 4, 8, 11, 16, 30, 5, 0 } do
	G.Update(runtime, { Speed = speed }, 1 / 60)
	local weights = G.Describe(runtime).Weights
	local sum = weights.Idle + weights.Walk + weights.Run
	assert(near(sum, 1), `weights sum to one at speed {speed}: {sum}`)
end
G.Update(runtime, { Speed = 12 }, 1 / 60)
local weights = G.Describe(runtime).Weights
assert(near(weights.Walk, 0.5) and near(weights.Run, 0.5) and weights.Idle == 0)
assert(near(runtime.Tracks[3].Speed, 0.75), 'speed matched to the reference')
assert(G.Update(runtime, { Speed = 12 }, 1 / 60) == 0, 'a steady character makes no track calls')
assert(trackCount() == 3, 'no tracks created after binding')
for index, track in runtime.Tracks do
	assert(track == tracks[index], 'the same tracks are reused')
end
assert(#G.ConnectMarker(runtime, 'Footstep', function() end) == 3)
)");
}

TEST_CASE("the default Animate drives locomotion from a plain context", "[scripting][animationgraph]") {
	RunCase(R"(
local ctx = { Character = character, State = 'Idle', Velocity = Vector3.zero, DeltaTime = 1 / 60, Grounded = true }
Animate.Step(ctx)
local runtime = Animate.GetRuntime(character)
assert(runtime ~= nil)
local made = trackCount()
assert(G.Describe(runtime).States[1] == 'Idle' and near(G.Describe(runtime).Weights.Idle, 1))
ctx.State = 'Running'
ctx.Velocity = Vector3.new(10, 0, 0)
Animate.Step(ctx)
local described = G.Describe(runtime)
assert(described.States[1] == 'Move')
assert(near(described.Weights.Walk + described.Weights.Run, 1) and described.Weights.Idle == 0)
ctx.State = 'Freefall'
Animate.Step(ctx)
assert(G.Describe(runtime).States[1] == 'Fall')
ctx.State = 'Landed'
Animate.Step(ctx)
assert(G.Describe(runtime).States[1] == 'Land')
ctx.State = 'Dead'
Animate.Step(ctx)
assert(G.Describe(runtime).States[1] == 'Dead')
for clip, weight in G.Describe(runtime).Weights do
	assert(weight == 0, `{clip} stops on death`)
end
assert(trackCount() == made, 'state changes reuse the tracks')
assert(Animate.GetRuntime(character) == runtime)
local action = G.PlayAction(runtime, 'Action', clips.Jump, 0.1)
assert(action.IsPlaying and #action:GetMask() == 4, 'the action slot plays on the upper-body mask')
)");
}

// The default `AnimationGraph` library, `Animations` clips and `Animate`
// controller, run as Luau against a headless world with one default character:
// state transitions, one transition per tick, 1D and 2D blend weights, select
// and fallback, track reuse and actions in slots. Track playback itself is
// asserted in `engine.scene.animation`; the slice through the real track
// clock is `engine.game.animate`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/PortalTransfer.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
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

TEST_CASE("a client's clips are ready once their values came", "[scripting][animationgraph]") {
	engine::scene::RegisterSceneClasses();
	engine::script::RegisterScriptComponents();
	Store store("animationgraph");
	engine::scene::InstallServices(store);
	store.SetResource(engine::script::SourceCache{});
	REQUIRE(engine::script::InstallDefaultPlayerScripts(store) != engine::ecs::NULL_ENTITY);
	const auto run = [&store](const std::string &body) {
		const auto runtime = engine::script::MakeRuntime(store, Language::Luau);
		REQUIRE(runtime != nullptr);
		const bool ok = runtime->Run(body.c_str());
		INFO(runtime->LastError());
		CHECK(ok);
	};
	run(PRELUDE);

	// Each run is a new client, which has built nothing of its own.
	const std::string ready = R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
local Animations = require(PlayerModule:FindFirstChild('Animations'))
)";
	run(ready + "assert(Animations.Ready(), 'all the clips are here')");
	const auto walk = store.FindFirstChild(
		store.FindFirstChild(store.FindFirstRoot("ReplicatedStorage"), "DefaultAnimations"), "Walk"
	);
	REQUIRE(walk != engine::ecs::NULL_ENTITY);
	const engine::scene::AnimationClip values = *store.Get<engine::scene::AnimationClip>(walk);
	store.Remove<engine::scene::AnimationClip>(walk);
	run(ready + "assert(not Animations.Ready(), 'Walk has no values yet')");
	store.Set(walk, values);
	run(ready + "assert(Animations.Ready(), 'Walk has its values')");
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
local connection = G.ConnectMarker(runtime, 'Footstep', function() end)
assert(connection.Connected and #runtime.Markers == 1)
connection:Disconnect()
assert(not connection.Connected and #runtime.Markers == 0)
)");
}

TEST_CASE(
	"a 2D blend space weighs its points by radius and angle and sums to one", "[scripting][animationgraph]"
) {
	RunCase(R"(
local function stride(name, reference)
	return G.Clip(name, { Looped = true, SpeedParameter = 'Speed', ReferenceSpeed = reference })
end
local plan = G.Compile(G.BlendSpace2D('X', 'Z', {
	{ X = 0, Y = 6, Node = stride('Walk', 8) },
	{ X = 0, Y = 14, Node = stride('Run', 16) },
	{ X = 0, Y = -6, Node = stride('WalkBackward', 8) },
	{ X = -6, Y = 0, Node = stride('StrafeLeft', 8) },
	{ X = 6, Y = 0, Node = stride('StrafeRight', 8) },
}, { SyncGroup = 'Locomotion', Fallback = G.Clip('Idle', { Looped = true }) }), clips)
local runtime = G.New(plan, animator)
local function weights(x, z)
	G.Update(runtime, { X = x, Z = z, Speed = math.sqrt(x * x + z * z) }, 1 / 60)
	return G.Describe(runtime).Weights
end
for angle = 0, 345, 15 do
	for _, radius in { 1, 3, 6, 10, 14, 20 } do
		local w = weights(radius * math.cos(math.rad(angle)), radius * math.sin(math.rad(angle)))
		local sum = w.Walk + w.Run + w.WalkBackward + w.StrafeLeft + w.StrafeRight
		assert(near(sum, 1) and w.Idle == 0, `weights sum to one at {angle} degrees, radius {radius}: {sum}`)
	end
end
local w = weights(6, 0)
assert(near(w.StrafeRight, 1), 'a sample on a point plays that point alone')
w = weights(0, 10)
assert(near(w.Walk, 0.5) and near(w.Run, 0.5), 'forward between walk and run blends like one dimension')
w = weights(0, 3)
assert(near(w.Walk, 1), `slow forward stays on the walk: {w.Walk}`)
w = weights(0, -16)
assert(w.WalkBackward > 0.9 and w.Walk == 0 and w.StrafeLeft == 0, 'beyond the backward point mostly holds it')
w = weights(16 * math.cos(math.rad(45)), 16 * math.sin(math.rad(45)))
assert(w.StrafeRight > 0.3 and w.Run > 0.3 and w.Walk == 0 and w.StrafeLeft == 0 and w.WalkBackward == 0,
	'a diagonal blends the two neighbouring directions only')
w = weights(0 / 0, 4)
assert(near(w.Idle, 1) and w.Walk == 0, 'a non-finite parameter plays the fallback')
assert(runtime.Tracks[1].SyncGroup == 'Locomotion' and runtime.Tracks[6].SyncGroup == 'Locomotion',
	'the fallback joins the sync group')
assert(not pcall(G.Compile, G.BlendSpace2D('X', 'Z', {
	{ X = 1, Y = 1, Node = G.Clip('Walk') }, { X = 1, Y = 1, Node = G.Clip('Run') },
}), clips), 'two points in one place do not compile')

-- A runtime keeps its last sample's weights; a second on the same plan keeps
-- its own, so interleaved characters never read each other's.
local other = G.New(plan, animator)
local function otherWeights(x, z)
	G.Update(other, { X = x, Z = z, Speed = math.sqrt(x * x + z * z) }, 1 / 60)
	return G.Describe(other).Weights
end
for _ = 1, 3 do
	w = weights(0, 10)
	assert(near(w.Walk, 0.5) and near(w.Run, 0.5), 'a repeated sample gives the same weights')
	local o = otherWeights(6, 0)
	assert(near(o.StrafeRight, 1) and o.Walk == 0, 'the other runtime keeps its own sample')
end
w = weights(0, 14)
assert(near(w.Run, 1) and w.Walk == 0, 'a changed sample is weighed again')

local one = G.New(G.Compile(G.BlendSpace1D('Speed', {
	{ Value = 0, Node = G.Clip('Walk') }, { Value = 8, Node = G.Clip('Run') },
}, { Fallback = G.Empty() }), clips), animator)
G.Update(one, { Speed = 4 }, 1 / 60)
assert(near(G.Describe(one).Weights.Walk, 0.5))
G.Update(one, { Speed = 'fast' }, 1 / 60)
local described = G.Describe(one).Weights
assert(described.Walk == 0 and described.Run == 0, 'an Empty fallback silences the blend on purpose')
)");
}

TEST_CASE("a select plays the matching case or its required fallback", "[scripting][animationgraph]") {
	RunCase(R"(
assert(not pcall(G.Compile, G.Select('Pose', { { Value = 'Sit', Node = G.Clip('Idle') } }, {} :: any), clips),
	'a Select without a Fallback does not compile')
local plan = G.Compile(G.Select('Pose', {
	{ Value = 'Sit', Node = G.Clip('Idle') },
	{ Value = 'Hang', Node = G.Clip('Climb') },
}, { Fallback = G.Clip('Fall'), Duration = 0.4 }), clips)
local runtime = G.New(plan, animator)
G.Update(runtime, { Pose = 'Sit' }, 1 / 60)
assert(near(G.Describe(runtime).Weights.Idle, 1))
G.Update(runtime, { Pose = 'Hang' }, 1 / 60)
local w = G.Describe(runtime).Weights
assert(near(w.Climb, 1) and w.Idle == 0)
assert(near(runtime.Tracks[2].FadeTime, 0.4), 'the select fades by its duration')
G.Update(runtime, { Pose = 'Swim' }, 1 / 60)
assert(near(G.Describe(runtime).Weights.Fall, 1), 'an unmatched value plays the fallback')
)");
}

TEST_CASE("the default Animate drives locomotion from a plain context", "[scripting][animationgraph]") {
	RunCase(R"(
local ctx = { Character = character, State = 'Idle', Velocity = Vector3.zero, DeltaTime = 1 / 60, Grounded = true,
	CFrame = CFrame.new() }
Animate.Step(ctx)
local runtime = Animate.GetRuntime(character)
assert(runtime ~= nil)
local made = trackCount()
assert(G.Describe(runtime).States[1] == 'Idle' and near(G.Describe(runtime).Weights.Idle, 1))
ctx.State = 'Running'
ctx.Velocity = Vector3.new(0, 0, -10)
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
local action = G.PlayAction(runtime, 'Action', clips.Jump, { FadeTime = 0.1 })
assert(action.IsPlaying and #action:GetMask() == 4, 'the action slot plays on the upper-body mask')
)");
}

TEST_CASE(
	"Animate strafes by facing and plays an upper-body action under a full-body stun",
	"[scripting][animationgraph]"
) {
	RunCase(R"(
local ctx = { Character = character, State = 'Running', Velocity = Vector3.new(0, 0, -16), DeltaTime = 1 / 60,
	Grounded = true, CFrame = CFrame.new() }
local function step(velocity, look)
	ctx.Velocity = velocity
	if look then ctx.CFrame = CFrame.lookAt(Vector3.zero, look) end
	Animate.Step(ctx)
	return G.Describe(Animate.GetRuntime(character)).Weights
end
local w = step(Vector3.new(0, 0, -16))
assert(near(w.Run, 1), 'full speed forward runs')
w = step(Vector3.new(16, 0, 0))
assert(near(w.StrafeRight, 1) and w.Run == 0, `a full-speed strafe right plays the strafe alone: {w.StrafeRight}, run {w.Run}`)
w = step(Vector3.new(-16, 0, 0))
assert(near(w.StrafeLeft, 1) and w.Run == 0, `and left: {w.StrafeLeft}, run {w.Run}`)
w = step(Vector3.new(10, 0, 0))
assert(near(w.StrafeRight, 1), `a strafe between walk and run speed stays on the strafe: {w.StrafeRight}`)
w = step(Vector3.new(0, 0, 16))
assert(near(w.WalkBackward, 1), `a full-speed backpedal plays the backpedal alone: {w.WalkBackward}`)
w = step(Vector3.new(11.3, 0, -11.3))
assert(near(w.Run, 0.5) and near(w.StrafeRight, 0.5), `a full-speed diagonal blends run and strafe evenly: {w.Run}, {w.StrafeRight}`)
w = step(Vector3.new(16, 0, 0), Vector3.new(1, 0, 0))
assert(near(w.Run, 1), 'turning to face the movement runs forward again')
ctx.CFrame = nil
ctx.Intent = { MoveDirection = Vector3.new(0, 0, 1), FacingDirection = Vector3.new(-1, 0, 0) }
w = step(Vector3.new(0, 0, 16))
assert(w.StrafeLeft > 0.9, 'without a CFrame the intended facing decides (first person, shift lock)')
local runtime = Animate.GetRuntime(character)
local before = trackCount()

assert(Animate.PlayAction(workspace, 'Reload') == nil, 'no runtime, no action')
local reload = Animate.PlayAction(character, 'Reload', { FadeTime = 0.1 })
assert(reload ~= nil and reload.IsPlaying)
assert(reload.Priority == Enum.AnimationPriority.Action and #reload:GetMask() == 4, 'reload is an upper-body action')
local moving = G.Describe(runtime).Weights.StrafeLeft
w = step(Vector3.new(0, 0, 16))
assert(near(w.StrafeLeft, moving), 'locomotion keeps its weights under the action')
assert(G.Describe(runtime).Actions.Action == 'Reload')

local stun = Animate.PlayAction(character, 'Stun', { Slot = 'FullBody', FadeTime = 0.05 })
assert(stun ~= nil and stun.Priority == Enum.AnimationPriority.Override and #stun:GetMask() == 0,
	'the stun covers the whole body above the action')
local actions = G.Describe(runtime).Actions
assert(actions.FullBody == 'Stun' and actions.Action == nil, 'a full-body action cancels the upper-body one')
assert(reload.WeightTarget == 0 or not reload.IsPlaying, 'the reload fades out')

Animate.StopAction(character, 'FullBody', 0.1)
assert(G.Describe(runtime).Actions.FullBody == nil)
Animate.PlayAction(character, 'Reload')
local again = Animate.PlayAction(character, 'Stun', { Slot = 'FullBody', Cancel = false })
assert(again == stun, 'actions reuse their tracks')
assert(G.Describe(runtime).Actions.Action == 'Reload', 'Cancel = false keeps the other slots playing')
assert(trackCount() == before + 2, 'one track per slot and clip')
)");
}

TEST_CASE("a character that visits many worlds carries one set of tracks", "[scripting][animationgraph]") {
	engine::scene::RegisterSceneClasses();
	engine::script::RegisterScriptComponents();
	const auto open = [] {
		auto store = std::make_unique<Store>("visited");
		engine::scene::InstallServices(*store);
		store->SetResource(engine::script::SourceCache{});
		REQUIRE(engine::script::InstallDefaultPlayerScripts(*store) != engine::ecs::NULL_ENTITY);
		return store;
	};
	auto here = open();
	auto player = engine::scene::AddPlayer(*here, "Traveller");
	REQUIRE(engine::scene::LoadCharacter(*here, player, {}) != engine::ecs::NULL_ENTITY);
	// Every world animates the body it is handed, and every body is small
	// enough to leave again. The second set of tracks was once the last a
	// transfer had room for, and the player could never cross a third time.
	size_t nodes = 0;
	for (int visit = 0; visit < 6; ++visit) {
		INFO("visit " << visit);
		const auto runtime = engine::script::MakeRuntime(*here, Language::Luau);
		REQUIRE(runtime != nullptr);
		const bool ok = runtime->Run(R"(
local PlayerModule = game:GetService('StarterPlayer'):FindFirstChild('StarterPlayerScripts'):FindFirstChild('PlayerModule')
local Animate = require(PlayerModule:FindFirstChild('CharacterController'):FindFirstChild('Animate'))
local character = game:GetService('Players'):GetPlayers()[1].Character
Animate.Step({ Character = character, State = 'Running', Velocity = Vector3.new(0, 0, -16), DeltaTime = 1 / 60,
	Grounded = true, CFrame = CFrame.new() })
local tracks = 0
for _, child in character:FindFirstChildWhichIsA('Humanoid'):FindFirstChildWhichIsA('Animator'):GetChildren() do
	if child:IsA('AnimationTrack') then tracks += 1 end
end
assert(tracks == #Animate.GetRuntime(character).Tracks, `the graph's own tracks and no others: {tracks}`)
)");
		INFO(runtime->LastError());
		REQUIRE(ok);
		engine::scene::PortalBodyCopy body;
		std::string failure;
		const bool captured = engine::scene::CapturePortalBody(*here, player, body, failure);
		INFO(failure);
		REQUIRE(captured);
		if (visit == 0) nodes = body.Nodes.size();
		CHECK(body.Nodes.size() == nodes);
		auto there = open();
		engine::scene::PortalBodyArrival arrival;
		REQUIRE(engine::scene::AdmitPortalBody(*there, body, arrival, failure));
		player = arrival.Player;
		here = std::move(there);
	}
}

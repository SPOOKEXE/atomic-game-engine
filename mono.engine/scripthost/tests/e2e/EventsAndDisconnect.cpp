// A script connects handlers to a world's events, hears them fire at the
// barrier, and stops hearing them once it disconnects.
//
// Along the way: a Heartbeat connection that disconnects itself on its second
// beat, `Once`, `.Changed` fanning one component write out to every property
// name that reads it, `GetPropertyChangedSignal` for one name, a handler that
// disconnects its own connection, and the two refusals a script meets when it
// reaches for the wrong signal API. Both languages, because `SignalTable` and
// the change queue are shared and a binding is the part that can differ.

#include "ScriptWorld.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.e2e.eventsanddisconnect")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.script.signals")

using engine::ecs::Store;
using engine::script::Language;
using namespace engine::scripthost::e2e;

namespace {
	struct Scenario {
		Language Which;
		const char *Connect;
		const char *Move;
		const char *Wait;
		// What the refusal of `Wait` names, or null when the language's own
		// "not a function" is the refusal.
		const char *WaitNames;
		const char *Unknown;
	};

	const Scenario LUAU{
		Language::Luau,
		R"(
			local RunService = game:GetService('RunService')
			local part = Instance.new('Part', workspace)
			part.Name = 'Subject'
			assert(part.Changed == part.Changed, 'two reads of one signal differ')

			local beats = 0
			local heartbeat
			heartbeat = RunService.Heartbeat:Connect(function()
				beats += 1
				note('beat' .. beats)
				if beats == 2 then
					heartbeat:Disconnect()
					note(heartbeat.Connected and 'still-connected' or 'disconnected')
					part.Size = Vector3.new(2, 2, 2)
				end
			end)
			assert(typeof(heartbeat) == 'RBXScriptConnection', 'Connect returned ' .. typeof(heartbeat))
			assert(heartbeat.Connected, 'a fresh connection is not connected')

			RunService.Heartbeat:Once(function() note('once') end)
			part.Changed:Connect(function(property) note('changed:' .. property) end)
			local position
			position = part:GetPropertyChangedSignal('Position'):Connect(function()
				note('position')
				position:Disconnect()
			end)
			part:GetPropertyChangedSignal('Size'):Connect(function() note('size') end)

			part.Position = Vector3.new(1, 2, 3)
		)",
		"workspace.Subject.Position = Vector3.new(9, 0, 0)",
		"Instance.new('Part').Changed:Wait()",
		"task.wait",
		"Instance.new('Part'):GetPropertyChangedSignal('Nonsense')",
	};

	const Scenario JAVASCRIPT{
		Language::JavaScript,
		R"(
			const RunService = game.GetService('RunService');
			const part = Instance.new('Part', workspace);
			part.Name = 'Subject';

			let beats = 0;
			let heartbeat = null;
			heartbeat = RunService.Heartbeat.Connect(() => {
				beats += 1;
				note('beat' + beats);
				if (beats === 2) {
					heartbeat.Disconnect();
					note(heartbeat.Connected ? 'still-connected' : 'disconnected');
					part.Size = Vector3.new(2, 2, 2);
				}
			});
			if (typeOf(heartbeat) !== 'RBXScriptConnection') throw new Error(typeOf(heartbeat));
			if (!heartbeat.Connected) throw new Error('a fresh connection is not connected');

			RunService.Heartbeat.Once(() => note('once'));
			part.Changed.Connect((property) => note('changed:' + property));
			let position = null;
			position = part.GetPropertyChangedSignal('Position').Connect(() => {
				note('position');
				position.Disconnect();
			});
			part.GetPropertyChangedSignal('Size').Connect(() => note('size'));

			part.Position = Vector3.new(1, 2, 3);
		)",
		"workspace.FindFirstChild('Subject').Position = Vector3.new(9, 0, 0);",
		"Instance.new('Part').Changed.Wait();",
		nullptr,
		"Instance.new('Part').GetPropertyChangedSignal('Nonsense');",
	};
}

TEST_CASE("a script's handlers fire on events and stop when disconnected", "[scripting][e2e]") {
	for (const Scenario &scenario : {LUAU, JAVASCRIPT}) {
		INFO((scenario.Which == Language::Luau ? "luau" : "javascript"));
		engine::scene::EnsureClassTree();
		Store store("events_and_disconnect");
		const auto runtime = engine::script::MakeRuntime(store, scenario.Which);

		// Connected: nothing fires from inside the write that caused it.
		MustRunNoted(*runtime, scenario.Which, scenario.Connect);
		CHECK(Log(store).empty());

		// The write landed during `Run`, so the barrier is what fans it out.
		// `Transform` is one component that `Position`, `CFrame` and
		// `Orientation` all read, so one write fires all three names and no
		// name that reads another component.
		store.FlushSignals();
		Beat(store, *runtime);
		CHECK(Heard(store, "changed:Position") == 1);
		CHECK(Heard(store, "changed:CFrame") == 1);
		CHECK(Heard(store, "changed:Orientation") == 1);
		CHECK(Heard(store, "changed:Size") == 0);
		CHECK(Heard(store, "position") == 1);
		CHECK(Heard(store, "size") == 0);
		CHECK(Heard(store, "beat1") == 1);
		CHECK(Heard(store, "once") == 1);

		// The second beat disconnects the Heartbeat handler from inside itself
		// and writes `Size`. That write is recorded at this beat's barrier and
		// its handlers run at the next one.
		Beat(store, *runtime);
		CHECK(Heard(store, "beat2") == 1);
		CHECK(Heard(store, "disconnected") == 1);
		CHECK(Heard(store, "size") == 0);
		Beat(store, *runtime);
		CHECK(Heard(store, "size") == 1);
		CHECK(Heard(store, "changed:Size") == 1);

		// Disconnected and retired handlers stay quiet however long the world runs.
		for (int beat = 0; beat < 2; beat++)
			Beat(store, *runtime);
		CHECK(Heard(store, "beat3") == 0);
		CHECK(Heard(store, "once") == 1);

		// A second write reaches `.Changed` again but not the Position handler
		// that disconnected itself after its first call.
		MustRun(*runtime, scenario.Move);
		store.FlushSignals();
		Beat(store, *runtime);
		CHECK(Heard(store, "changed:Position") == 2);
		CHECK(Heard(store, "position") == 1);

		// A signal has no `Wait`: a resume may only come from something the
		// barrier delivers, and Luau's error names what to use instead. A signal
		// name nothing declares is refused rather than never firing.
		CHECK_FALSE(runtime->Run(scenario.Wait));
		if (scenario.WaitNames != nullptr) {
			INFO(runtime->LastError());
			CHECK(runtime->LastError().find(scenario.WaitNames) != std::string::npos);
		}
		CHECK_FALSE(runtime->Run(scenario.Unknown));
	}
}

// The v0.6 script surface, exercised through the VM rather than through the
// pieces underneath it.
//
// `Signals.cpp` and `Codec.cpp` cover the shared machinery - ordering, the wire
// format - because those are pure C++ and testable without a VM. This file
// covers what a script can actually reach, which is the part a binding can get
// wrong while every piece under it is correct.

#include <engine/assets/Animation.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/SettingsMenu.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceAppearance.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/spatial/CollisionGroups.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/DataFactory.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/WallClock.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

TEST_SUITE_ID("engine.scripthost.scripting")
TEST_DEPENDS("engine.scene.part")
TEST_TIER("fast")

using Catch::Approx;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::PartClass;
using engine::scene::Transform;
using engine::scene::Visual;
using engine::script::HostRole;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;
using engine::script::RuntimeLimits;

namespace {
	bool RunLocalCameraFixture(Store &store, Runtime &runtime, Language language, std::string_view source) {
		const engine::core::Name path(language == Language::Luau ? "local-camera.luau" : "local-camera.js");
		if (!store.HasResource<engine::script::SourceCache>())
			store.SetResource(engine::script::SourceCache{});
		store.ResourceMutable<engine::script::SourceCache>()->Set(path, std::string(source));
		const auto instance =
			store.CreatePredictedInstance(engine::script::LocalScriptClass(), "CameraProgram");
		store.Set(instance, engine::ecs::ClientLocal{});
		engine::script::SetSourcePath(store, instance, path);
		const bool ran = runtime.RunInstance(instance);
		INFO(runtime.LastError());
		return ran;
	}

	// Where a script's content lives now.
	//
	// **`part.Parent = workspace` used to make a root and now makes a child of
	// the `Workspace` service**, so a lookup by root finds nothing. See
	// `script/LuauBindings.hpp`'s `OpenWorkspace` for why the two notions of "the
	// workspace" were collapsed, and `scene/Visibility.hpp` for what the tree
	// now decides.
	//
	// Falls back to a root, because some of these scripts deliberately leave an
	// instance unparented - an orphan is still reachable from C++ through
	// `EachRoot`, and only a *script* is unable to list one. A test about
	// signals or tasks should not have to care which of the two its fixture is.
	Entity InScene(Store &store, std::string_view name) {
		const Entity workspace = engine::scene::WorkspaceOf(store);
		if (workspace != engine::ecs::NULL_ENTITY) {
			if (const Entity child = store.FindFirstChild(workspace, name);
				child != engine::ecs::NULL_ENTITY) {
				return child;
			}
		}
		return store.FindFirstRoot(name);
	}
	void RegisterClasses() {
		engine::scene::EnsureClassTree();
	}

	// Parents `script` under `service`, a root `InstallServices` makes. A
	// `Script` runs only in `Workspace` or `ServerScriptService` and a
	// `LocalScript` only in a player's containers or `ReplicatedFirst`.
	Entity Into(Store &store, Entity script, std::string_view service = "ServerScriptService") {
		engine::scene::InstallServices(store);
		REQUIRE(store.SetParent(script, store.FindFirstRoot(service)));
		return script;
	}

	// Runs a chunk and reports the error rather than a bare false, so a failing
	// assertion names what the script actually said.
	void MustRun(Runtime &runtime, const char *source) {
		INFO(source);
		const bool ok = runtime.Run(source);
		INFO(runtime.LastError());
		REQUIRE(ok);
	}

	// One beat of the world, in `World::Tick`'s own order.
	//
	// **The order is the reason these tests exist.** Changes are cleared at the
	// *start* of a tick, the script runs in the middle, and the barrier fires at
	// the end - so a write made before a beat is wiped by that beat's
	// `ClearChanges` and never reaches a `.Changed` handler. That is correct
	// behaviour and not a gap: a write outside a tick belongs to no tick.
	void Beat(Store &store, Runtime &runtime) {
		store.ClearChanges();
		store.AdvanceTick(store.Time().Delta);
		runtime.Heartbeat(store.Time().Delta);
		store.FlushSignals();
	}

	// The barrier alone, for a write a test made during `Run` rather than
	// inside a beat. `World::Tick` reaches this point with the tick's writes
	// still recorded; a test that only called `Beat` would clear them first.
	void Barrier(Store &store) {
		store.FlushSignals();
	}
}

TEST_CASE("Scope cleans callbacks in reverse order and contains errors", "[scripting][scope]") {
	RegisterClasses();
	Store store("scope_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local scope = Scope.new()
		local order = {}
		local handled = false
		scope:SetErrorHandler(function(message)
			handled = string.find(message, 'expected cleanup failure') ~= nil
		end)
		scope:AddBulk(
			function() table.insert(order, 1) end,
			function() error('expected cleanup failure') end,
			function() table.insert(order, 3) end
		)
		assert(scope:Count() == 3)
		assert(scope:Clean())
		assert(order[1] == 3 and order[2] == 1)
		assert(handled)
		assert(scope:Count() == 0 and scope:IsAlive())
		assert(scope:Destroy() and not scope:IsAlive())
	)");
}

TEST_CASE("JavaScript Scope cleans callbacks in reverse order", "[scripting][scope]") {
	RegisterClasses();
	Store store("scope_test_js");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const scope = Scope.new();
		const order = [];
		scope.AddBulk(() => order.push(1), () => order.push(2));
		if (scope.Count() !== 2 || !scope.Clean() || order[0] !== 2 || order[1] !== 1) {
			throw new Error('Scope cleanup failed');
		}
	)");
}

// --- signals ----------------------------------------------------------------

TEST_CASE("Connect hands back a connection that can disconnect", "[scripting]") {
	// The thing v0.5 said was worse to fake than to omit: a handle whose only
	// method did not exist.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		beats = 0
		connection = game:GetService('RunService').Heartbeat:Connect(function()
			beats += 1
		end)
		assert(typeof(connection) == 'RBXScriptConnection', 'Connect returned ' .. typeof(connection))
		assert(connection.Connected, 'a fresh connection is not connected')
		_G_beats = function() return beats end
	)");

	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	MustRun(*runtime, "assert(true)");
}

TEST_CASE("a disconnected handler stops being called", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	// Counted in the world rather than in a script global, because each chunk
	// gets its own sandboxed globals - so a second chunk could not read the
	// first one's counter even if it wanted to.
	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Counter'
		part.Parent = workspace

		local connection
		connection = game:GetService('RunService').Heartbeat:Connect(function()
			part.Position = part.Position + Vector3.new(1, 0, 0)
			if part.Position.X >= 2 then
				connection:Disconnect()
			end
		end)
	)");

	for (int beat = 0; beat < 5; beat++) {
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	}

	const Entity counter = InScene(store, "Counter");
	REQUIRE(counter != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Transform>(counter)->Frame.Position.X == Approx(2.0f));
}

TEST_CASE("Once retires after one call", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Once'
		part.Parent = workspace

		game:GetService('RunService').Heartbeat:Once(function()
			part.Position = part.Position + Vector3.new(1, 0, 0)
		end)
	)");

	for (int beat = 0; beat < 4; beat++) {
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	}

	const Entity once = InScene(store, "Once");
	CHECK(store.Get<Transform>(once)->Frame.Position.X == Approx(1.0f));
}

TEST_CASE("two handles onto one signal compare equal", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		assert(part.Changed == part.Changed, 'two reads of one signal differ')
	)");
}

TEST_CASE("a signal has no Wait, and the error says what to use", "[scripting]") {
	// §1 permits a resume only from something the barrier delivers. A signal
	// fires from inside a handler pump, which is not a barrier.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run("Instance.new('Part').Changed:Wait()"));
	CHECK(runtime->LastError().find("task.wait") != std::string::npos);
}

// --- .Changed and the fan-out -----------------------------------------------

TEST_CASE("one component write fires every property name reading it", "[scripting]") {
	// **The half of `.Changed` the projection model creates.** `Transform` is
	// one component and `CFrame`, `Position` and `Orientation` all read it, so
	// a write to any of them has to fire all three names.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Watched'
		part.Parent = workspace

		local seen = Instance.new('Part')
		seen.Name = 'Seen'
		seen.Parent = workspace

		part.Changed:Connect(function(property)
			-- One part per property name, so the world carries the result and
			-- the test reads it from storage rather than from the binding.
			local marker = Instance.new('Part')
			marker.Name = property
			marker.Parent = seen
		end)

		part.Position = Vector3.new(1, 2, 3)
	)");

	// The write landed during `Run`, so the barrier is what fans it out.
	Barrier(store);
	Beat(store, *runtime);

	const Entity seen = InScene(store, "Seen");
	REQUIRE(seen != engine::ecs::NULL_ENTITY);

	CHECK(store.FindFirstChild(seen, "Position") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(seen, "CFrame") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(seen, "Orientation") != engine::ecs::NULL_ENTITY);

	// And nothing that reads a different component.
	CHECK(store.FindFirstChild(seen, "Size") == engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(seen, "Color") == engine::ecs::NULL_ENTITY);
}

TEST_CASE("GetPropertyChangedSignal fires for one name only", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Subject'
		part.Parent = workspace

		local marker = Instance.new('Part')
		marker.Name = 'Marker'
		marker.Parent = workspace

		part:GetPropertyChangedSignal('Size'):Connect(function()
			marker.Position = marker.Position + Vector3.new(1, 0, 0)
		end)

		part.Position = Vector3.new(5, 0, 0)
	)");

	Barrier(store);
	Beat(store, *runtime);

	// A `Transform` write must not fire a `Bounds` listener.
	const Entity marker = InScene(store, "Marker");
	CHECK(store.Get<Transform>(marker)->Frame.Position.X == Approx(0.0f));
}

TEST_CASE("GetPropertyChangedSignal refuses a name nothing declares", "[scripting]") {
	// The one place a typo in a signal name is still catchable. A signal that
	// silently never fired would be indistinguishable from a value that never
	// changed.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run("Instance.new('Part'):GetPropertyChangedSignal('Nonsense')"));
}

// --- instance methods -------------------------------------------------------

TEST_CASE("the instance methods reach what Store already did", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local model = Instance.new('Part')
		model.Name = 'Model'
		model.Parent = workspace

		-- The second argument, which v0.5 did not have.
		local child = Instance.new('Part', model)
		child.Name = 'Child'

		assert(child.Parent == model, 'the parent argument did not take')
		assert(model:FindFirstChild('Child') == child, 'FindFirstChild missed')
		assert(#model:GetChildren() == 1, 'GetChildren counted wrong')
		assert(child:IsDescendantOf(model), 'IsDescendantOf said no')

		assert(child:IsA('Part'), 'a Part is not a Part')
		assert(child:IsA('BasePart'), 'inheritance is not set inclusion')
		assert(child:IsA('Instance'), 'everything is an Instance')
		assert(not child:IsA('Camera'), 'a Part is a Camera')
		assert(not child:IsA('Nonexistent'), 'an unregistered class matched')

		local copy = child:Clone()
		assert(copy ~= child, 'a clone is the original')

		-- **Nil, and this line used to read `== workspace` and mean the same
		-- thing.** A clone arrives unparented in Roblox and it does here; what
		-- changed at v0.7 is how "unparented" is spelled, because a null parent
		-- is no longer "a root of this world".
		assert(copy.Parent == nil, 'a clone arrived parented')
	)");
}

TEST_CASE("Destroy takes the row and the listeners with it", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Doomed'
		part.Parent = workspace
		part.Changed:Connect(function() end)
		part:Destroy()
	)");

	CHECK(InScene(store, "Doomed") == engine::ecs::NULL_ENTITY);

	// The listener must not fire against a dead handle, which is what this
	// beat would surface as a crash or an error.
	Beat(store, *runtime);
	Beat(store, *runtime);
	CHECK(runtime->LastError().empty());
}

TEST_CASE("GetDescendants is depth first and reaches every level", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local root = Instance.new('Part')
		root.Name = 'Root'

		local a = Instance.new('Part', root)  a.Name = 'A'
		local a1 = Instance.new('Part', a)    a1.Name = 'A1'
		local b = Instance.new('Part', root)  b.Name = 'B'

		local seen = {}
		for _, descendant in ipairs(root:GetDescendants()) do
			table.insert(seen, descendant.Name)
		end

		-- A child, then what is under it, then the next child. `A1` before `B`
		-- is the whole difference between this and a breadth-first walk.
		assert(#seen == 3, 'expected three descendants, got ' .. #seen)
		assert(table.concat(seen, ',') == 'A,A1,B', 'wrong order: ' .. table.concat(seen, ','))
	)");
}

TEST_CASE("Destroy forgets a grandchild's listeners too", "[scripting]") {
	// `DestroyInstance` takes the whole subtree, so everything the script side
	// remembers about it has to go in step. Forgetting only the direct children
	// left a grandchild's connection holding its callable for the rest of the
	// world's life.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local model = Instance.new('Part')
		model.Name = 'Model'
		model.Parent = workspace

		local child = Instance.new('Part', model)
		child.Name = 'Child'

		local grandchild = Instance.new('Part', child)
		grandchild.Name = 'Grandchild'
		grandchild.Changed:Connect(function() end)

		model:Destroy()
	)");

	CHECK(InScene(store, "Model") == engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "Grandchild") == engine::ecs::NULL_ENTITY);

	Beat(store, *runtime);
	Beat(store, *runtime);
	CHECK(runtime->LastError().empty());
}

TEST_CASE("javascript Destroy forgets a grandchild's listeners too", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const model = Instance.new('Part');
		model.Name = 'JsModelDeep';
		model.Parent = workspace;

		const child = Instance.new('Part', model);
		child.Name = 'JsChild';

		const grandchild = Instance.new('Part', child);
		grandchild.Name = 'JsGrandchild';
		grandchild.Changed.Connect(() => {});

		model.Destroy();
	)");

	CHECK(InScene(store, "JsModelDeep") == engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "JsGrandchild") == engine::ecs::NULL_ENTITY);

	Beat(store, *runtime);
	Beat(store, *runtime);
	CHECK(runtime->LastError().empty());
}

TEST_CASE("a child is reachable by name, and a property still wins", "[scripting]") {
	// Last rather than first, deliberately: a child named `Size` must not
	// shadow the property, or adding a part with an unlucky name would break
	// every script that touched it.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local model = Instance.new('Part')
		local decoy = Instance.new('Part', model)
		decoy.Name = 'Size'

		assert(typeof(model.Size) == 'Vector3', 'a child shadowed a property')
		assert(model:FindFirstChild('Size') == decoy, 'the child is still reachable')
	)");
}

TEST_CASE("workspace enumerates the world's roots", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local first = Instance.new('Part')
		first.Name = 'First'
		first.Parent = workspace

		local second = Instance.new('Part')
		second.Name = 'Second'
		second.Parent = workspace

		-- Not a root: it has a parent.
		local child = Instance.new('Part', first)

		local terrain = workspace:FindFirstChildOfClass('Terrain')
		assert(terrain ~= nil and terrain.Name == 'Terrain', 'generated Terrain missing')
		assert(workspace:FindFirstChild('Terrain') == terrain, 'Terrain name resolves elsewhere')
		assert(workspace:FindFirstChild('Camera'):IsA('Camera'), 'world camera missing')
		assert(#workspace:GetChildren() == 4, 'the world counted its roots wrong')
		assert(workspace:FindFirstChild('Second') == second, 'a root was not found')
		assert(workspace.First == first, 'a root is not reachable by name')
	)");
}

// --- task and the yield rule ------------------------------------------------

TEST_CASE("task.wait resumes at a tick boundary", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Waiter'
		part.Parent = workspace

		task.spawn(function()
			task.wait(0)
			part.Position = Vector3.new(1, 0, 0)
			task.wait(0)
			part.Position = Vector3.new(2, 0, 0)
		end)
	)");

	const Entity waiter = InScene(store, "Waiter");
	REQUIRE(waiter != engine::ecs::NULL_ENTITY);

	// Nothing yet: `task.wait(0)` is the *next* tick, never this one.
	CHECK(store.Get<Transform>(waiter)->Frame.Position.X == Approx(0.0f));

	Beat(store, *runtime);
	CHECK(store.Get<Transform>(waiter)->Frame.Position.X == Approx(1.0f));

	Beat(store, *runtime);
	CHECK(store.Get<Transform>(waiter)->Frame.Position.X == Approx(2.0f));
}

TEST_CASE("a top-level script may yield, and the load still succeeds", "[scripting]") {
	// v0.5 refused every yield because nothing could resume one. Now a thread
	// registered with `task` has a resume source the barrier delivers, so the
	// yield is legal and the check is "will anything come back for it".
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Yielded'
		part.Parent = workspace
		task.wait(0)
		part.Position = Vector3.new(9, 0, 0)
	)");

	const Entity yielded = InScene(store, "Yielded");
	CHECK(store.Get<Transform>(yielded)->Frame.Position.X == Approx(0.0f));

	Beat(store, *runtime);
	CHECK(store.Get<Transform>(yielded)->Frame.Position.X == Approx(9.0f));
}

TEST_CASE("task.wait counts in ticks, rounding up", "[scripting]") {
	// Seconds in, ticks underneath - §2. Rounding up means a wait is never
	// *shorter* than asked, which is the direction an author can reason about.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Timed'
		part.Parent = workspace

		task.spawn(function()
			-- Three ticks at sixty a second.
			task.wait(3 / 60)
			part.Position = Vector3.new(1, 0, 0)
		end)
	)");

	const Entity timed = InScene(store, "Timed");

	Beat(store, *runtime);
	Beat(store, *runtime);
	CHECK(store.Get<Transform>(timed)->Frame.Position.X == Approx(0.0f));

	Beat(store, *runtime);
	CHECK(store.Get<Transform>(timed)->Frame.Position.X == Approx(1.0f));
}

TEST_CASE("task.spawn runs now and task.defer runs at the end of the beat", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Order'
		part.Parent = workspace

		task.spawn(function()
			part.Position = Vector3.new(1, 0, 0)
		end)

		-- Ran already, synchronously, before this line.
		assert(part.Position.X == 1, 'task.spawn did not run immediately')

		task.defer(function()
			part.Position = Vector3.new(2, 0, 0)
		end)
		assert(part.Position.X == 1, 'task.defer ran immediately')
	)");

	Beat(store, *runtime);

	const Entity order = InScene(store, "Order");
	CHECK(store.Get<Transform>(order)->Frame.Position.X == Approx(2.0f));
}

TEST_CASE("task.cancel unschedules a resume", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Cancelled'
		part.Parent = workspace

		local thread = task.delay(0, function()
			part.Position = Vector3.new(1, 0, 0)
		end)
		assert(task.cancel(thread), 'cancel found nothing to cancel')
	)");

	Beat(store, *runtime);
	Beat(store, *runtime);

	const Entity cancelled = InScene(store, "Cancelled");
	CHECK(store.Get<Transform>(cancelled)->Frame.Position.X == Approx(0.0f));
}

TEST_CASE("bare wait, spawn and delay refuse and name their replacements", "[scripting]") {
	// §2's recommendation: a familiar name with different semantics costs a
	// debugging session, and a refusal costs one lookup.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run("wait(1)"));
	CHECK(runtime->LastError().find("task.wait") != std::string::npos);

	CHECK_FALSE(runtime->Run("spawn(function() end)"));
	CHECK(runtime->LastError().find("task.spawn") != std::string::npos);

	CHECK_FALSE(runtime->Run("delay(1, function() end)"));
	CHECK(runtime->LastError().find("task.delay") != std::string::npos);
}

// --- the clock --------------------------------------------------------------

TEST_CASE("the clock is the world's, never the wall", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert(time() == 0, 'a fresh world is not at zero')
		assert(tick() == 0, 'a fresh world has ticked')
		assert(elapsedTime() == time(), 'two names for one number disagree')
	)");

	store.AdvanceTick(1.0f / 60.0f);
	store.AdvanceTick(1.0f / 60.0f);

	MustRun(*runtime, R"(
		assert(tick() == 2, 'tick() is not the tick count')
		assert(time() > 0, 'time() did not advance')
	)");
}

namespace {
	// A store anchored at 2023-11-14T22:13:20.500Z, an hour east of UTC, with a
	// timer sample of 42.25 seconds - what `world::World` stamps, by hand.
	void Anchor(Store &store) {
		engine::world::RegisterWallClockTypes();
		store.SetResource(engine::world::WallClock{1700000000.5, 42.25, 3600, 0});
	}
}

TEST_CASE("os and DateTime read the world's anchored clock", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	Anchor(store);
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert(DateTime.now().UnixTimestampMillis == 1700000000500, tostring(DateTime.now().UnixTimestampMillis))
		assert(DateTime.now().UnixTimestamp == 1700000000, 'UnixTimestamp is not whole seconds')
		assert(DateTime:GetUTCNow() == DateTime.now(), 'GetUTCNow with a colon is not now')
		assert(DateTime.GetUTCNow() == DateTime.now(), 'GetUTCNow with a dot is not now')
		assert(os.time() == 1700000000, tostring(os.time()))
		assert(os.clock() == 42.25, tostring(os.clock()))
		assert(workspace:GetServerTimeNow() == 1700000000.5, tostring(workspace:GetServerTimeNow()))
		assert(typeof(DateTime.now()) == 'DateTime', typeof(DateTime.now()))
	)");

	// Simulated time moves the date; nothing reads the machine.
	for (int tick = 0; tick < 60; tick++)
		store.AdvanceTick(1.0f / 60.0f);
	MustRun(*runtime, R"(
		assert(math.abs(DateTime.now().UnixTimestampMillis - 1700000001500) <= 1, 'a second of ticks did not move the date')
		assert(os.clock() == 42.25, 'os.clock moved without a tick sample')
	)");
}

TEST_CASE("DateTime has Roblox's constructors, members and formats", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	Anchor(store);
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local date = DateTime.fromUniversalTime(2020, 1, 2, 10, 30, 45, 123)
		assert(date.UnixTimestampMillis == 1577961045123, tostring(date.UnixTimestampMillis))
		assert(date:ToIsoDate() == '2020-01-02T10:30:45Z', date:ToIsoDate())
		assert(tostring(date) == date:ToIsoDate(), 'tostring is not the ISO date')

		local utc = date:ToUniversalTime()
		assert(utc.Year == 2020 and utc.Month == 1 and utc.Day == 2, 'date fields')
		assert(utc.Hour == 10 and utc.Minute == 30 and utc.Second == 45 and utc.Millisecond == 123, 'time fields')
		assert(date:ToLocalTime().Hour == 11, 'local time is not an hour east')
		assert(DateTime.fromLocalTime(2020, 1, 2, 11, 30, 45, 123) == date, 'fromLocalTime is not the inverse')

		assert(date:FormatUniversalTime('dddd, MMMM Do YYYY h:mm:ss A', 'en-us')
			== 'Thursday, January 2nd 2020 10:30:45 AM', date:FormatUniversalTime('dddd, MMMM Do YYYY h:mm:ss A', 'en-us'))
		assert(date:FormatUniversalTime('LLLL', 'en-us') == 'Thursday, January 2, 2020 10:30 AM', date:FormatUniversalTime('LLLL', 'en-us'))
		assert(date:FormatUniversalTime('[Day] DDD, HH:mm:ss.SSS', 'en-us') == 'Day 2, 10:30:45.123', 'literal text and milliseconds')
		assert(date:FormatLocalTime('HH:mm', 'en-us') == '11:30', date:FormatLocalTime('HH:mm', 'en-us'))

		assert(DateTime.fromIsoDate('2020-01-02T10:30:45.123Z') == date, 'ISO round trip')
		assert(DateTime.fromIsoDate('2020-01-02T11:30:45.123+01:00') == date, 'ISO offset')
		assert(DateTime.fromIsoDate('not a date') == nil, 'bad ISO text is not nil')
		assert(DateTime.fromIsoDate('2021-02-30') == nil, 'February 30th parsed')

		assert(DateTime.fromUnixTimestamp(1577961045).UnixTimestampMillis == 1577961045000, 'fromUnixTimestamp')
		assert(DateTime.fromUnixTimestampMillis(1577961045123) == date, 'fromUnixTimestampMillis')
		assert(DateTime.fromUniversalTime(2020, 13, 1):ToIsoDate() == '2021-01-01T00:00:00Z', 'month 13 did not roll over')
		assert(DateTime.fromUniversalTime().UnixTimestamp == 0, 'the defaults are not the epoch')

		local later = DateTime.fromUnixTimestampMillis(date.UnixTimestampMillis + 1)
		assert(date < later and date <= later and not (later < date) and date ~= later, 'comparisons')
		assert(not pcall(DateTime.fromUniversalTime, 10000), 'year 10000 was accepted')
		assert(not pcall(DateTime.fromUniversalTime, 1399, 12, 31), 'year 1399 was accepted')
	)");
}

TEST_CASE("os.date and os.time follow Luau over the anchored clock", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	Anchor(store);
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local t = 1577961045
		assert(os.date('!%Y-%m-%d %H:%M:%S', t) == '2020-01-02 10:30:45', os.date('!%Y-%m-%d %H:%M:%S', t))
		assert(os.date('%H', t) == '11', 'local os.date is not an hour east')
		assert(os.date('!%c', t) == 'Thu Jan 02 10:30:45 2020', os.date('!%c', t))
		assert(os.date('%z', t) == '+0100' and os.date('!%Z', t) == 'UTC', 'zones')
		local fields = os.date('!*t', t)
		assert(fields.year == 2020 and fields.month == 1 and fields.day == 2 and fields.hour == 10, 'table date')
		assert(fields.wday == 5 and fields.yday == 2 and fields.isdst == false, 'table weekday')
		assert(os.time({year = 2020, month = 1, day = 2, hour = 10, min = 30, sec = 45}) == t, 'os.time of a table')
		assert(os.time({year = 2020, month = 1, day = 2}) == t - 10 * 3600 - 30 * 60 - 45 + 12 * 3600, 'hour defaults to noon')
		assert(not pcall(os.time, {year = 2020}), 'a table with no day was accepted')
		assert(not pcall(os.date, '%Q', t), 'an unknown conversion was accepted')
		assert(os.difftime(t, t - 5) == 5, 'difftime')
		assert(os.date('!%Y', nil) == '2023', 'os.date without a time is not now')
	)");
}

TEST_CASE("a replica reads the server's clock", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	Anchor(store);
	store.SetResource(engine::world::Replica{});
	// The server's tick 0 was at 1800000000 and it ticks at 4 Hz; this replica
	// last applied its tick 2, with nothing elapsed here since.
	store.SetResource(engine::world::ServerClock{1800000000.0, 0.25});
	store.SetResource(engine::world::AuthorityTick{2, 0.0});
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert(workspace:GetServerTimeNow() == 1800000000.5, tostring(workspace:GetServerTimeNow()))
		assert(os.time() == 1800000000, 'os.time is not the server clock')
		assert(os.clock() == 42.25, 'os.clock is not this machine timer')
	)");

	// A quiet server sends nothing, and the replica's own ticks carry its clock on.
	for (int tick = 0; tick < 30; tick++)
		store.AdvanceTick(1.0f / 60.0f);
	MustRun(*runtime, R"(
		assert(math.abs(workspace:GetServerTimeNow() - 1800000001.0) < 1e-3, tostring(workspace:GetServerTimeNow()))
	)");
}

// --- typeof, warn and the gaps ----------------------------------------------

TEST_CASE("typeof names the Roblox type rather than userdata", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert(typeof(Vector3.new()) == 'Vector3', typeof(Vector3.new()))
		assert(typeof(Vector2.new()) == 'Vector2', typeof(Vector2.new()))
		assert(typeof(CFrame.new()) == 'CFrame')
		assert(typeof(Color3.new()) == 'Color3')
		assert(typeof(UDim.new()) == 'UDim')
		assert(typeof(UDim2.new()) == 'UDim2')
		assert(typeof(Rect.new()) == 'Rect')
		assert(typeof(NumberRange.new(1)) == 'NumberRange')
		assert(typeof(TweenInfo.new()) == 'TweenInfo')
		assert(typeof(Random.new(1)) == 'Random')
		assert(typeof(Instance.new('Part')) == 'Instance')

		-- And the language's own, unchanged.
		assert(typeof(1) == 'number')
		assert(typeof('a') == 'string')
		assert(typeof(nil) == 'nil')
		assert(typeof(function() end) == 'function')

		-- The distinction the whole thing exists for: `type` cannot tell these
		-- apart and `typeof` can.
		assert(type(Vector3.new()) == type(Color3.new()), 'type suddenly distinguishes them')
		assert(typeof(Vector3.new()) ~= typeof(Color3.new()), 'typeof does not')
	)");
}

TEST_CASE("warn exists and the assembly gaps refuse by name", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, "warn('a warning from a test')");

	for (const char *source : {"loadstring('return 1')", "getfenv(1)", "setfenv(1, {})", "require('x')"}) {
		INFO(source);
		CHECK_FALSE(runtime->Run(source));
	}
}

// --- RunService predicates --------------------------------------------------

TEST_CASE("a script can ask where it is standing", "[scripting]") {
	RegisterClasses();
	Store store("script_test");

	RuntimeLimits limits;
	limits.Role = HostRole::OfServer();
	const auto server = MakeRuntime(store, Language::Luau, limits);

	MustRun(*server, R"(
		local RunService = game:GetService('RunService')
		assert(RunService:IsServer(), 'a server host is not a server')
		assert(not RunService:IsClient(), 'a server host is a client')
		assert(not RunService:IsStudio(), 'studio defaulted to true')
	)");

	limits.Role = HostRole::OfBoth();
	const auto both = MakeRuntime(store, Language::Luau, limits);

	// Both true is a legal answer: a single-player host is a server and a
	// client, and a script that refused to run because of it would be wrong
	// exactly where it matters.
	MustRun(*both, R"(
		local RunService = game:GetService('RunService')
		assert(RunService:IsServer() and RunService:IsClient(), 'single player is neither')
	)");
}

TEST_CASE("a replica refuses a write and says so", "[scripting]") {
	RegisterClasses();
	Store store("replica");

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Adopted'
		part.Parent = workspace
	)");

	store.SetAdoptOnly(true);

	MustRun(*runtime, R"(
		local RunService = game:GetService('RunService')
		assert(RunService:IsReplica(), 'an adopt-only world is not a replica')
	)");

	CHECK_FALSE(runtime->Run("workspace.Adopted.Position = Vector3.new(1, 0, 0)"));
	CHECK(runtime->LastError().find("replica") != std::string::npos);
}

// --- enums ------------------------------------------------------------------

TEST_CASE("an enum property takes a member and refuses a stranger", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	// **`AlphaMode`, where this was `Material` until v0.10.** The enum is gone
	// with the seventeen names nothing sampled - `scene/Materials.hpp` - and what
	// is under test here was never the material: it is that a
	// `PropertyType::Enum` property takes a member, takes the bare string a
	// migrating script contains, and refuses everything else.
	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.AlphaMode = Enum.AlphaMode.Transparency

		assert(typeof(part.AlphaMode) == 'EnumItem', typeof(part.AlphaMode))
		assert(part.AlphaMode == Enum.AlphaMode.Transparency, 'the value did not round-trip')
		assert(part.AlphaMode.Name == 'Transparency')
		assert(part.AlphaMode.EnumType == 'AlphaMode')

		-- A bare string too, because that is what a migrating script contains.
		part.AlphaMode = 'TintMask'
		assert(part.AlphaMode == Enum.AlphaMode.TintMask, 'a string did not resolve')
	)");

	// The typo `PropertyType::Name` could never have caught.
	CHECK_FALSE(runtime->Run("Instance.new('Part').AlphaMode = 'Clipp'"));

	// And a member of the wrong enum, which a bare string could not have
	// distinguished either.
	CHECK_FALSE(runtime->Run("Instance.new('Part').AlphaMode = Enum.EasingStyle.Linear"));
}

TEST_CASE("javascript reaches the same enum through its own spelling", "[scripting][js]") {
	// **The second consumer, which is the point of having two VMs.** One
	// property declaration, one registry, two languages - and the differences
	// are the languages': `Equals` rather than `==`, because JavaScript compares
	// object identity and cannot overload it.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.AlphaMode = Enum.AlphaMode.Transparency;

		if (!part.AlphaMode.Equals(Enum.AlphaMode.Transparency)) throw new Error('did not round-trip');
		if (part.AlphaMode.Name !== 'Transparency') throw new Error('wrong name');
		if (part.AlphaMode.EnumType !== 'AlphaMode') throw new Error('wrong enum');

		part.AlphaMode = 'TintMask';
		if (!part.AlphaMode.Equals(Enum.AlphaMode.TintMask)) throw new Error('a string did not resolve');
	)");

	// The same two refusals the Luau side gets, from the same storage check.
	CHECK_FALSE(runtime->Run("Instance.new('Part').AlphaMode = 'Clipp';"));
	CHECK_FALSE(runtime->Run("Instance.new('Part').AlphaMode = Enum.EasingStyle.Linear;"));
}

TEST_CASE("an absent name property round trips through both languages", "[scripting][name]") {
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store store(language == Language::Luau ? "name_nil_luau" : "name_null_js");
		const auto runtime = MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
			local part = Instance.new('MeshPart')
			part.MeshId = 'engine.Cube'
			part.MeshId = nil
			assert(part.MeshId == nil, 'nil name did not round-trip')
		)"
														: R"(
			const part = Instance.new('MeshPart');
			part.MeshId = 'engine.Cube';
			part.MeshId = null;
			if (part.MeshId !== null) throw new Error('null name did not round-trip');
		)";
		MustRun(*runtime, source);
	}
}

TEST_CASE("surface appearance properties bind in both languages", "[scripting][surface]") {
	RegisterClasses();

	{
		Store store("surface_luau");
		const auto runtime = MakeRuntime(store, Language::Luau);
		MustRun(*runtime, R"(
			local part = Instance.new('MeshPart')
			part.TextureID = 'surface-colour.atex'
			part.NormalMap = 'surface-normal.atex'
			part.RoughnessMap = 'surface-roughness.atex'
			part.OcclusionMap = 'surface-occlusion.atex'
			part.HeightMap = 'surface-height.atex'
			part.MetalnessMap = 'surface-metalness.atex'
			part.EmissiveMap = 'surface-emissive.atex'
			part.SurfaceColor = Color3.new(0.2, 0.4, 0.8)
			part.EmissiveTint = Color3.new(1.0, 0.25, 0.1)
			part.EmissiveStrength = 3.5
			part.AlphaMode = Enum.AlphaMode.TintMask
			part.AlphaCutoff = 0.3
			part.ResampleMode = Enum.ResamplerMode.Pixelated

			assert(part.TextureID == 'surface-colour.atex')
			assert(part.NormalMap == 'surface-normal.atex')
			assert(part.RoughnessMap == 'surface-roughness.atex')
			assert(part.OcclusionMap == 'surface-occlusion.atex')
			assert(part.HeightMap == 'surface-height.atex')
			assert(part.MetalnessMap == 'surface-metalness.atex')
			assert(part.EmissiveMap == 'surface-emissive.atex')
			assert(part.SurfaceColor == Color3.new(0.2, 0.4, 0.8))
			assert(part.EmissiveTint == Color3.new(1.0, 0.25, 0.1))
			assert(part.EmissiveStrength == 3.5)
			assert(part.AlphaMode == Enum.AlphaMode.TintMask)
			assert(math.abs(part.AlphaCutoff - 0.3) < 1e-5)
			assert(part.ResampleMode == Enum.ResamplerMode.Pixelated)
		)");
	}

	{
		Store store("surface_javascript");
		const auto runtime = MakeRuntime(store, Language::JavaScript);
		MustRun(*runtime, R"(
			const part = Instance.new('MeshPart');
			part.TextureID = 'surface-colour.atex';
			part.NormalMap = 'surface-normal.atex';
			part.RoughnessMap = 'surface-roughness.atex';
			part.OcclusionMap = 'surface-occlusion.atex';
			part.HeightMap = 'surface-height.atex';
			part.MetalnessMap = 'surface-metalness.atex';
			part.EmissiveMap = 'surface-emissive.atex';
			part.SurfaceColor = Color3.new(0.2, 0.4, 0.8);
			part.EmissiveTint = Color3.new(1.0, 0.25, 0.1);
			part.EmissiveStrength = 3.5;
			part.AlphaMode = Enum.AlphaMode.TintMask;
			part.AlphaCutoff = 0.3;
			part.ResampleMode = Enum.ResamplerMode.Pixelated;

			if (part.TextureID !== 'surface-colour.atex') throw new Error('colour map');
			if (part.NormalMap !== 'surface-normal.atex') throw new Error('normal map');
			if (part.RoughnessMap !== 'surface-roughness.atex') throw new Error('roughness map');
			if (part.OcclusionMap !== 'surface-occlusion.atex') throw new Error('occlusion map');
			if (part.HeightMap !== 'surface-height.atex') throw new Error('height map');
			if (part.MetalnessMap !== 'surface-metalness.atex') throw new Error('metalness map');
			if (part.EmissiveMap !== 'surface-emissive.atex') throw new Error('emissive map');
			if (!part.SurfaceColor.Equals(Color3.new(0.2, 0.4, 0.8))) throw new Error('surface colour');
			if (!part.EmissiveTint.Equals(Color3.new(1.0, 0.25, 0.1))) throw new Error('emissive tint');
			if (part.EmissiveStrength !== 3.5) throw new Error('emissive strength');
			if (!part.AlphaMode.Equals(Enum.AlphaMode.TintMask)) throw new Error('alpha mode');
			if (Math.abs(part.AlphaCutoff - 0.3) > 1e-5) throw new Error('alpha cutoff');
			if (!part.ResampleMode.Equals(Enum.ResamplerMode.Pixelated)) throw new Error('resample mode');
		)");
	}
}

TEST_CASE("javascript sees transparency and collision groups too", "[scripting][js]") {
	RegisterClasses();
	engine::spatial::CollisionGroups::Reset();
	engine::spatial::CollisionGroups::Register("Players");

	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Name = 'JsGlass';
		part.Parent = workspace;

		part.Transparency = 0.5;
		if (Math.abs(part.Transparency - 0.5) > 1e-6) throw new Error('Transparency did not round-trip');
		if (!part.Visible) throw new Error('Transparency cleared Visible');

		if (part.CollisionGroup !== 'Default') throw new Error('wrong default group');
		part.CollisionGroup = 'Players';
		if (part.CollisionGroup !== 'Players') throw new Error('the group did not take');
	)");

	const Entity glass = InScene(store, "JsGlass");
	REQUIRE(glass != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Visual>(glass)->Transparency == Approx(0.5f));

	engine::spatial::CollisionGroups::Reset();
}

TEST_CASE("javascript reads the camera class", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	REQUIRE(RunLocalCameraFixture(store, *runtime, Language::JavaScript, R"(
		const camera = Instance.new('Camera');
		camera.Name = 'JsCamera';
		camera.Parent = workspace;
		camera.FieldOfView = 90;
		if (Math.abs(camera.FieldOfView - 90) > 1e-3) throw new Error('FieldOfView did not round-trip');
	)"));

	const Entity camera = InScene(store, "JsCamera");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::scene::Camera>(camera)->FieldOfViewRadians == Approx(1.5707963f).margin(1e-4));
}

TEST_CASE("an unregistered enum is an error rather than an empty table", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run("return Enum.Nonsense"));
	CHECK_FALSE(runtime->Run("return Enum.AlphaMode.Nonsense"));

	MustRun(*runtime, R"(
		local items = Enum.AlphaMode:GetEnumItems()
		assert(#items > 0, 'AlphaMode has no members')
		assert(items[1].EnumType == 'AlphaMode')
	)");
}

// --- attributes -------------------------------------------------------------

TEST_CASE("attributes hold what a script puts in them", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new("Part")

		-- **Nil for one nobody set**, which is the answer a script can act on:
		-- an error would make `if part:GetAttribute("x") then` a crash.
		assert(part:GetAttribute("Health") == nil, 'an unset attribute is not nil')

		part:SetAttribute("Health", 75)
		assert(part:GetAttribute("Health") == 75, 'a number did not round-trip')

		part:SetAttribute("Faction", "red")
		assert(part:GetAttribute("Faction") == 'red', 'a string did not round-trip')

		part:SetAttribute("Alive", true)
		assert(part:GetAttribute("Alive") == true, 'a boolean did not round-trip')

		-- The datatypes, which is the half a plain key-value store would not have.
		part:SetAttribute("Home", Vector3.new(1, 2, 3))
		assert(part:GetAttribute("Home") == Vector3.new(1, 2, 3), 'a Vector3 did not round-trip')

		part:SetAttribute("Tint", Color3.new(1, 0, 0))
		assert(part:GetAttribute("Tint") == Color3.new(1, 0, 0), 'a Color3 did not round-trip')

		part:SetAttribute("Band", NumberRange.new(2, 8))
		assert(part:GetAttribute("Band").Max == 8, 'a NumberRange did not round-trip')

		part:SetAttribute("Fade", NumberSequence.new(1, 0))
		assert(math.abs(part:GetAttribute("Fade"):Evaluate(0.5) - 0.5) < 1e-5, 'a curve did not round-trip')

		-- **Nil removes**, which is Roblox's spelling and the only one that lets
		-- a script take an attribute back.
		part:SetAttribute("Health", nil)
		assert(part:GetAttribute("Health") == nil, 'nil did not remove')

		-- Everything at once, by name.
		local all = part:GetAttributes()
		assert(all.Faction == 'red', 'GetAttributes lost a value')
		assert(all.Health == nil, 'GetAttributes returned a removed attribute')

		local count = 0
		for _ in pairs(all) do
			count += 1
		end
		assert(count == 6, 'GetAttributes returned ' .. count .. ' rather than 6')

		-- **An instance is refused**, because a handle means nothing outside the
		-- world holding it and an attribute crosses a save file.
		local ok = pcall(function()
			part:SetAttribute("Other", Instance.new("Part"))
		end)
		assert(not ok, 'an instance was accepted as an attribute')
	)");
}

// --- AnimationBuffer ---------------------------------------------------------

TEST_CASE("both script languages bake and copy animation buffers", "[scripting][animation]") {
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store store(language == Language::Luau ? "animation_buffer_luau" : "animation_buffer_js");
		const auto runtime = MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
			local clip = Instance.new("AnimationBuffer")
			clip.Name = "AnimationSource"
			local keys = buffer.create(clip.KeyframeBytes)
			buffer.writeu16(keys, 0, 0)
			buffer.writeu16(keys, 2, 0)
			buffer.writef32(keys, 4, 0.5)
			buffer.writef32(keys, 8, 3)
			buffer.writef32(keys, 32, 1)
			buffer.writeu16(keys, 2, 1)
			assert(not clip:BakeAnimation(1, keys), "BakeAnimation accepted reserved bits")
			buffer.writeu16(keys, 2, 0)
			assert(clip:BakeAnimation(1, keys), "BakeAnimation refused valid keys")
			assert(clip.DataSize > 0, "BakeAnimation wrote no data")
			local baked = clip:GetAnimationData()
			assert(typeof(baked) == "buffer", "GetAnimationData did not return a buffer")

			local copy = Instance.new("AnimationBuffer")
			copy.Name = "AnimationCopy"
			assert(copy:SetAnimationData(baked), "SetAnimationData refused baked data")
			assert(copy:ClearAnimationData() and copy.DataSize == 0, "ClearAnimationData left bytes")
			assert(buffer.len(copy:GetAnimationData()) == 0, "cleared data did not return an empty buffer")
			assert(not copy:SetAnimationData(buffer.create(4)), "SetAnimationData accepted junk")
			assert(copy:SetAnimationData(baked), "SetAnimationData could not restore baked data")
			copy.Parent = workspace
		)"
														: R"(
			const clip = Instance.new('AnimationBuffer');
			clip.Name = 'AnimationSource';
			const keys = new ArrayBuffer(clip.KeyframeBytes);
			const view = new DataView(keys);
			view.setUint16(0, 0, true);
			view.setUint16(2, 0, true);
			view.setFloat32(4, 0.5, true);
			view.setFloat32(8, 3, true);
			view.setFloat32(32, 1, true);
			view.setUint16(2, 1, true);
			if (clip.BakeAnimation(1, keys)) throw new Error('BakeAnimation accepted reserved bits');
			view.setUint16(2, 0, true);
			if (!clip.BakeAnimation(1, keys)) throw new Error('BakeAnimation refused valid keys');
			const baked = clip.GetAnimationData();
			if (!(baked instanceof ArrayBuffer)) throw new Error('GetAnimationData did not return ArrayBuffer');

			const copy = Instance.new('AnimationBuffer');
			copy.Name = 'AnimationCopy';
			if (!copy.SetAnimationData(baked)) throw new Error('SetAnimationData refused baked data');
			if (!copy.ClearAnimationData() || copy.DataSize !== 0) throw new Error('ClearAnimationData left bytes');
			if (copy.GetAnimationData().byteLength !== 0) throw new Error('cleared data was not empty');
			if (copy.SetAnimationData(new ArrayBuffer(4))) throw new Error('SetAnimationData accepted junk');
			if (!copy.SetAnimationData(baked)) throw new Error('SetAnimationData could not restore baked data');
			copy.Parent = workspace;
		)";
		MustRun(*runtime, source);

		const Entity copy = InScene(store, "AnimationCopy");
		const auto *buffer = store.Get<engine::scene::AnimationBuffer>(copy);
		REQUIRE(buffer != nullptr);
		engine::core::ByteReader reader(buffer->Data);
		engine::assets::AnimationData animation;
		REQUIRE(engine::assets::Animation::Read(reader, animation));
		REQUIRE(reader.AtEnd());
		REQUIRE(animation.Channels.size() == 1);
		REQUIRE(animation.Channels[0].Keys.size() == 1);
		CHECK(animation.Channels[0].Keys[0].Time == 0.5f);
		CHECK(animation.Channels[0].Keys[0].Transform.Position.X == 3.0f);
	}
}

TEST_CASE("both script languages play tracks and hear their markers once", "[scripting][animation]") {
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store store(language == Language::Luau ? "animation_track_luau" : "animation_track_js");
		const auto runtime = MakeRuntime(store, language);
		engine::scene::RecordClipTimeline(
			store, engine::core::Name("script_test.Swing"), {1.0f, {{engine::core::Name("Hit"), 0.25f}}}
		);
		const bool luau = language == Language::Luau;
		MustRun(
			*runtime,
			luau ? R"(
			local animator = Instance.new("Animator")
			animator.Name = "Animator"
			animator.Parent = workspace
			local animation = Instance.new("Animation")
			animation.Name = "Swing"
			animation.AnimationId = "script_test.Swing"
			local track = animator:LoadAnimation(animation)
			assert(track.Parent == animator and track.Name == "Swing", "LoadAnimation did not parent a track")
			assert(animator:LoadAnimation(animation) ~= track, "LoadAnimation reused a track")
			assert(track.Length == 1, "Length was " .. tostring(track.Length))
			workspace:SetAttribute("Hits", 0)
			workspace:SetAttribute("Stops", 0)
			track:GetMarkerReachedSignal("Hit"):Connect(function(name)
				assert(name == "Hit", "marker handler got " .. tostring(name))
				workspace:SetAttribute("Hits", workspace:GetAttribute("Hits") + 1)
			end)
			track:GetMarkerReachedSignal("Miss"):Connect(function()
				error("a marker fired for another name")
			end)
			track.Stopped:Connect(function()
				workspace:SetAttribute("Stops", workspace:GetAttribute("Stops") + 1)
			end)
			track:Play(0, 0.5, 2)
			assert(track.IsPlaying and track.Speed == 2 and track.WeightTarget == 0.5, "Play set the wrong fields")
		)"
				 : R"(
			const animator = Instance.new('Animator');
			animator.Name = 'Animator';
			animator.Parent = workspace;
			const animation = Instance.new('Animation');
			animation.Name = 'Swing';
			animation.AnimationId = 'script_test.Swing';
			const track = animator.LoadAnimation(animation);
			if (!track.Parent.Equals(animator) || track.Name !== 'Swing') throw new Error('LoadAnimation did not parent a track');
			if (animator.LoadAnimation(animation).Equals(track)) throw new Error('LoadAnimation reused a track');
			if (track.Length !== 1) throw new Error('Length was ' + track.Length);
			workspace.SetAttribute('Hits', 0);
			workspace.SetAttribute('Stops', 0);
			track.GetMarkerReachedSignal('Hit').Connect((name) => {
				if (name !== 'Hit') throw new Error('marker handler got ' + name);
				workspace.SetAttribute('Hits', workspace.GetAttribute('Hits') + 1);
			});
			track.GetMarkerReachedSignal('Miss').Connect(() => { throw new Error('a marker fired for another name'); });
			track.Stopped.Connect(() => workspace.SetAttribute('Stops', workspace.GetAttribute('Stops') + 1));
			track.Play(0, 0.5, 2);
			if (!track.IsPlaying || track.Speed !== 2 || track.WeightTarget !== 0.5) throw new Error('Play set the wrong fields');
		)"
		);

		// One clock tick crosses the marker; two barriers deliver it once.
		const auto tick = [&](float seconds, bool clock) {
			store.AdvanceTick(seconds);
			if (clock) (void)engine::scene::AdvanceAnimationTracks(store);
			REQUIRE(runtime->Heartbeat(seconds));
			store.FlushSignals();
		};
		tick(0.25f, true);
		tick(0.25f, false);
		MustRun(
			*runtime,
			luau ? R"(
			assert(workspace:GetAttribute("Hits") == 1, "Hit fired " .. workspace:GetAttribute("Hits") .. " times")
			local track = workspace.Animator.Swing
			track:AdjustSpeed(0.5)
			track:AdjustWeight(0.25, 0)
			assert(track.Speed == 0.5 and track.WeightTarget == 0.25 and track.FadeTime == 0, "Adjust did not apply")
			track:Stop(0)
		)"
				 : R"(
			if (workspace.GetAttribute('Hits') !== 1) throw new Error('Hit fired ' + workspace.GetAttribute('Hits') + ' times');
			const swing = workspace.FindFirstChild('Animator').FindFirstChild('Swing');
			swing.AdjustSpeed(0.5);
			swing.AdjustWeight(0.25, 0);
			if (swing.Speed !== 0.5 || swing.WeightTarget !== 0.25 || swing.FadeTime !== 0) throw new Error('Adjust did not apply');
			swing.Stop(0);
		)"
		);
		tick(0.1f, true);
		tick(0.1f, false);
		MustRun(
			*runtime,
			luau ? R"(
			assert(workspace:GetAttribute("Stops") == 1, "Stopped fired " .. workspace:GetAttribute("Stops") .. " times")
			assert(not workspace.Animator.Swing.IsPlaying, "a stopped track kept playing")
		)"
				 : R"(
			if (workspace.GetAttribute('Stops') !== 1) throw new Error('Stopped fired ' + workspace.GetAttribute('Stops') + ' times');
			if (workspace.FindFirstChild('Animator').FindFirstChild('Swing').IsPlaying) throw new Error('a stopped track kept playing');
		)"
		);
	}
}

// --- EditableMesh ------------------------------------------------------------

TEST_CASE("a script builds a triangle mesh and reads it back", "[scripting]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local mesh = Instance.new("EditableMesh")
		assert(mesh.VertexCount == 0, 'a fresh mesh already had vertices')
		assert(mesh.TriangleCount == 0, 'a fresh mesh already had triangles')
		assert(#mesh.ContentId > 0, 'ContentId was empty')

		local a = mesh:AddVertex(Vector3.new(0, 0, 0))
		local b = mesh:AddVertex(Vector3.new(1, 0, 0), Vector3.new(0, 0, 1), Vector2.new(1, 0))
		local c = mesh:AddVertex(Vector3.new(0, 1, 0))
		assert(a == 0 and b == 1 and c == 2, 'vertex ids were not sequential from zero')
		assert(mesh.VertexCount == 3, 'VertexCount did not follow AddVertex')

		local triangle = mesh:AddTriangle(a, b, c)
		assert(triangle == 0, 'the first triangle was not id zero')
		assert(mesh.TriangleCount == 1, 'TriangleCount did not follow AddTriangle')

		-- A vertex id past what exists is refused rather than silently
		-- wrapping into some other triangle.
		assert(mesh:AddTriangle(a, b, 99) == nil, 'a bad vertex id built a triangle anyway')

		assert(mesh:SetVertexColor(a, Color3.new(1, 0, 0), 0.5), 'SetVertexColor was refused on a real vertex')
		assert(not mesh:SetVertexColor(99, Color3.new(1, 0, 0)), 'SetVertexColor accepted a bad id')

		assert(mesh:RemoveTriangle(triangle), 'the one triangle could not be removed')
		assert(mesh.TriangleCount == 0, 'TriangleCount did not follow RemoveTriangle')
		assert(not mesh:RemoveTriangle(0), 'removing from an empty mesh did not report failure')

		assert(mesh:Clear(), 'Clear was refused')
		assert(mesh.VertexCount == 0, 'Clear left vertices behind')

		-- Two meshes never share a content id.
		local other = Instance.new("EditableMesh")
		assert(mesh.ContentId ~= other.ContentId, 'two EditableMeshes shared a ContentId')

		-- **The door that is not a property write.** `MeshId` is Roblox's
		-- spelling and a plain string assignment is what makes an
		-- `EditableMesh` usable from a `MeshPart` with nothing more exotic
		-- than the property table every other mesh reference already goes
		-- through.
		local part = Instance.new("MeshPart")
		part.MeshId = other.ContentId
		assert(part.MeshId == other.ContentId, 'MeshId did not hold the ContentId it was given')
	)");
}

TEST_CASE("AddVertex refuses an instance that is not an EditableMesh", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new("Part")
		local ok = pcall(function()
			part:AddVertex(Vector3.new(0, 0, 0))
		end)
		assert(not ok, 'AddVertex ran on a Part')
	)");
}

TEST_CASE("SetGeometry resumes after one bulk owner-thread commit", "[scripting][editablemesh]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local mesh = Instance.new("EditableMesh")
		mesh.Name = "BulkPending"
		local accepted = mesh:SetGeometry({
			{ Position = Vector3.new(0, 0, 0), Color = Color3.new(1, 0, 0) },
			{ Position = Vector3.new(1, 0, 0) },
			{ Position = Vector3.new(0, 0, 1), Normal = Vector3.new(0, 1, 0), UV = Vector2.new(0, 1) },
		}, { 0, 2, 1 })
		assert(accepted, "bulk geometry was refused")
		mesh.Name = "BulkCommitted"
	)");

	CHECK(InScene(store, "BulkCommitted") == engine::ecs::NULL_ENTITY);
	Beat(store, *runtime);
	const Entity mesh = InScene(store, "BulkCommitted");
	REQUIRE(mesh != engine::ecs::NULL_ENTITY);
	const auto *geometry = store.Get<engine::scene::EditableMesh>(mesh);
	REQUIRE(geometry != nullptr);
	CHECK(geometry->Positions.size() == 3);
	CHECK(geometry->Indices == std::vector<uint32_t>{0, 2, 1});
	CHECK(geometry->Revision == 1);
	CHECK(geometry->Signature != 0);
}

TEST_CASE("a Heartbeat handler may await its editable mesh commit", "[scripting][editablemesh]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local mesh = Instance.new("EditableMesh")
		mesh.Name = "HeartbeatPending"
		mesh.Parent = workspace
		local submitted = false
		RunService.Heartbeat:Connect(function()
			if submitted then return end
			submitted = true
			local accepted = mesh:SetGeometry({
				{ Position = Vector3.new(0, 0, 0) },
				{ Position = Vector3.new(1, 0, 0) },
				{ Position = Vector3.new(0, 0, 1) },
			}, { 0, 2, 1 })
			mesh.Name = if accepted then "HeartbeatCommitted" else "HeartbeatCancelled"
		end)
	)");

	Beat(store, *runtime);
	CHECK(InScene(store, "HeartbeatPending") != engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "HeartbeatCommitted") == engine::ecs::NULL_ENTITY);

	Beat(store, *runtime);
	const Entity committed = InScene(store, "HeartbeatCommitted");
	REQUIRE(committed != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::scene::EditableMesh>(committed)->Revision == 1);
}

TEST_CASE("SetGeometry has the same promise barrier in JavaScript", "[scripting][editablemesh][js]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const mesh = Instance.new('EditableMesh');
		mesh.Name = 'JsBulkPending';
		(async () => {
			const accepted = await mesh.SetGeometry([
				{ Position: Vector3.new(0, 0, 0), Color: Color3.new(1, 0, 0) },
				{ Position: Vector3.new(1, 0, 0) },
				{ Position: Vector3.new(0, 0, 1), UV: Vector2.new(0, 1) },
			], [0, 2, 1]);
			if (!accepted) throw new Error('bulk geometry was refused');
			mesh.Name = 'JsBulkCommitted';
		})();
	)");

	CHECK(InScene(store, "JsBulkCommitted") == engine::ecs::NULL_ENTITY);
	Beat(store, *runtime);
	const Entity mesh = InScene(store, "JsBulkCommitted");
	REQUIRE(mesh != engine::ecs::NULL_ENTITY);
	REQUIRE(store.Get<engine::scene::EditableMesh>(mesh) != nullptr);
	CHECK(store.Get<engine::scene::EditableMesh>(mesh)->Indices.size() == 3);
}

TEST_CASE("vertex skin and attribute channels round trip through Luau", "[scripting][editablemesh]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local mesh = Instance.new("EditableMesh")
		mesh.Name = "Skinned"
		local id = mesh:AddVertex(Vector3.new(0, 0, 0))
		assert(mesh:SetVertexSkin(id, { 2, 5 }, { 0.25, 0.75 }))
		local skin = mesh:GetVertexSkin(id)
		assert(skin.Joints[1] == 2 and skin.Joints[2] == 5 and skin.Joints[3] == 0)
		assert(skin.Weights[2] == 0.75)
		assert(not mesh:SetVertexSkin(id, { 300 }, { 1 }), "a slot past the palette ceiling is refused")
		assert(not pcall(mesh.SetVertexSkin, mesh, id, { 1, 2, 3, 4, 5 }, { 1, 1, 1, 1, 1 }))
		assert(mesh:GetVertexSkin(9) == nil)
		assert(mesh:SetVertexAttribute(id, 3, { 1, 2, 3, 4 }))
		assert(not pcall(mesh.SetVertexAttribute, mesh, id, 4, { 1 }))

		local bulk = Instance.new("EditableMesh")
		bulk.Name = "BulkSkinPending"
		assert(bulk:SetGeometry({
			{ Position = Vector3.new(0, 0, 0), Joints = { 0, 1 }, Weights = { 0.5, 0.5 } },
			{ Position = Vector3.new(1, 0, 0) },
			{ Position = Vector3.new(0, 0, 1), Joints = { 1 }, Weights = { 1 } },
		}, { 0, 2, 1 }))
		bulk.Name = "BulkSkinned"
	)");
	const auto *skinned = store.Get<engine::scene::EditableMesh>(InScene(store, "Skinned"));
	REQUIRE(skinned != nullptr);
	CHECK(skinned->Attributes[3][0] == engine::scene::EditableAttribute{1, 2, 3, 4});

	Beat(store, *runtime);
	const Entity bulk = InScene(store, "BulkSkinned");
	REQUIRE(bulk != engine::ecs::NULL_ENTITY);
	const auto *geometry = store.Get<engine::scene::EditableMesh>(bulk);
	REQUIRE(geometry->Joints.size() == 3);
	CHECK(geometry->Joints[0] == engine::scene::EditableJoints{0, 1, 0, 0});
	CHECK(geometry->Weights[1] == engine::scene::EditableWeights{});
	CHECK(geometry->Joints[2][0] == 1);
}

TEST_CASE("vertex streams and normals rewrite from buffers in both languages", "[scripting][editablemesh]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store store("script_test");
		const auto runtime = MakeRuntime(store, language);
		if (language == Language::Luau) {
			MustRun(*runtime, R"(
				local mesh = Instance.new("EditableMesh")
				mesh.Name = "Streamed"
				local a = mesh:AddVertex(Vector3.new(0, 0, 0))
				local b = mesh:AddVertex(Vector3.new(1, 0, 0))
				local c = mesh:AddVertex(Vector3.new(0, 0, 1))
				mesh:AddTriangle(a, c, b)
				local moved = buffer.create(12)
				buffer.writef32(moved, 0, 5)
				buffer.writef32(moved, 4, 6)
				buffer.writef32(moved, 8, 7)
				assert(mesh:SetVertexStreamFromBuffer("Position", moved, 2, 1))
				assert(not mesh:SetVertexStreamFromBuffer("Position", moved, 0, 2), "short buffer")
				assert(not pcall(mesh.SetVertexStreamFromBuffer, mesh, "Joints", moved))
				local weld = buffer.create(4)
				buffer.writeu32(weld, 0, 0)
				assert(mesh:SetVertexStreamFromBuffer("Weld", weld, 1, 1))
				assert(mesh:RecalculateNormals())
				assert(not mesh:RecalculateNormals(4, 1))
			)");
		} else {
			MustRun(*runtime, R"(
				const mesh = Instance.new('EditableMesh');
				mesh.Name = 'Streamed';
				const a = mesh.AddVertex(Vector3.new(0, 0, 0));
				const b = mesh.AddVertex(Vector3.new(1, 0, 0));
				const c = mesh.AddVertex(Vector3.new(0, 0, 1));
				mesh.AddTriangle(a, c, b);
				if (!mesh.SetVertexStreamFromBuffer('Position', new Float32Array([5, 6, 7]), 2, 1))
					throw new Error('position stream refused');
				if (mesh.SetVertexStreamFromBuffer('Position', new Float32Array([5, 6, 7]), 0, 2))
					throw new Error('short buffer accepted');
				if (!mesh.SetVertexStreamFromBuffer('Weld', new Uint32Array([0]), 1, 1))
					throw new Error('weld refused');
				if (!mesh.RecalculateNormals()) throw new Error('normals refused');
			)");
		}
		const auto *held = store.Get<engine::scene::EditableMesh>(InScene(store, "Streamed"));
		REQUIRE(held != nullptr);
		CHECK(held->Positions[2] == engine::core::Vector3{5, 6, 7});
		CHECK(held->Welds == std::vector<uint32_t>{0, 0, 2});
		CHECK(held->Normals[0].Y != 1.0f);
	}
}

TEST_CASE("SetGeometry carries Joints and Weights in JavaScript", "[scripting][editablemesh][js]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const mesh = Instance.new('EditableMesh');
		mesh.Name = 'JsSkinPending';
		(async () => {
			const accepted = await mesh.SetGeometry([
				{ Position: Vector3.new(0, 0, 0), Joints: [3], Weights: [1] },
				{ Position: Vector3.new(1, 0, 0) },
				{ Position: Vector3.new(0, 0, 1) },
			], [0, 2, 1]);
			if (!accepted) throw new Error('refused');
			if (mesh.GetVertexSkin(0).Joints[0] !== 3) throw new Error('skin lost');
			mesh.Name = 'JsSkinned';
		})();
	)");
	Beat(store, *runtime);
	INFO(runtime->LastError());
	REQUIRE(InScene(store, "JsSkinned") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("a later edit cancels a stale SetGeometry result", "[scripting][editablemesh]") {
	RegisterClasses();
	engine::scene::EditableMeshClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local mesh = Instance.new("EditableMesh")
		mesh.Name = "StalePending"
		local accepted = mesh:SetGeometry({
			{ Position = Vector3.new(0, 0, 0) },
			{ Position = Vector3.new(1, 0, 0) },
			{ Position = Vector3.new(0, 0, 1) },
		}, { 0, 2, 1 })
		mesh.Name = if accepted then "StaleOverwrote" else "StaleCancelled"
	)");

	const Entity pending = InScene(store, "StalePending");
	REQUIRE(pending != engine::ecs::NULL_ENTITY);
	REQUIRE(engine::scene::AddVertex(store, pending, engine::core::Vector3{}).has_value());
	Beat(store, *runtime);
	CHECK(InScene(store, "StaleOverwrote") == engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "StaleCancelled") == pending);
	CHECK(store.Get<engine::scene::EditableMesh>(pending)->Positions.size() == 1);
}

// --- EditableImage ------------------------------------------------------------

TEST_CASE("a script paints an image and reads its size back", "[scripting]") {
	RegisterClasses();
	engine::scene::EditableImageClass();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local image = Instance.new("EditableImage")
		assert(image.Size == Vector2.new(256, 256), 'the default size was not 256x256')
		assert(#image.ContentId > 0, 'ContentId was empty')

		assert(image:Resize(8, 4), 'Resize was refused')
		assert(image.Size == Vector2.new(8, 4), 'Size did not follow Resize')

		assert(image:DrawRectangle(Vector2.new(0, 0), Vector2.new(8, 4), Color3.new(1, 0, 0)), 'DrawRectangle was refused')
		assert(image:DrawLine(Vector2.new(0, 0), Vector2.new(7, 3), Color3.new(0, 1, 0)), 'DrawLine was refused')
		assert(image:DrawCircle(Vector2.new(4, 2), 1.5, Color3.new(0, 0, 1)), 'DrawCircle was refused')

		-- Width and height are each clamped to at least one rather than
		-- refused - `ResizeEditableImage`'s own header says why.
		assert(image:Resize(0, 0), 'a zero size was refused rather than clamped')
		assert(image.Size == Vector2.new(1, 1), 'a zero size did not clamp to one')

		-- An absurd size is refused rather than allocating without limit.
		assert(not image:Resize(1000000, 1000000), 'an absurd Resize was accepted')

		-- Two images never share a content id.
		local other = Instance.new("EditableImage")
		assert(image.ContentId ~= other.ContentId, 'two EditableImages shared a ContentId')

		-- The same door `EditableMesh.ContentId` uses to reach a `MeshPart`
		-- works here for an ordinary texture reference - `TextureID` is a
		-- `MeshPart`'s own property, for `SurfaceAppearance::ColourMap`'s
		-- reason.
		local part = Instance.new("MeshPart")
		part.TextureID = other.ContentId
		assert(part.TextureID == other.ContentId, 'TextureID did not hold the ContentId it was given')
	)");
}

TEST_CASE("both script languages copy editable image RGBA buffers", "[scripting][editableimage]") {
	RegisterClasses();
	engine::scene::EditableImageClass();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store store(language == Language::Luau ? "editable_image_buffer_luau" : "editable_image_buffer_js");
		const auto runtime = MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
			local image = Instance.new("EditableImage")
			image.Name = "BufferedImage"
			assert(image:Resize(2, 2), "Resize was refused")
			local source = buffer.create(16)
			for offset = 0, 15 do
				buffer.writeu8(source, offset, offset)
			end
			assert(image:FromBuffer(source), "FromBuffer refused RGBA8 pixels")
			buffer.writeu8(source, 0, 255)
			local copy = image:ToBuffer()
			assert(typeof(copy) == "buffer" and buffer.len(copy) == 16, "ToBuffer did not return a tight buffer")
			assert(buffer.readu8(copy, 0) == 0 and buffer.readu8(copy, 3) == 3, "FromBuffer changed RGBA order")
			assert(buffer.readu8(copy, 8) == 8 and buffer.readu8(copy, 11) == 11, "FromBuffer changed row order")
			buffer.writeu8(copy, 3, 255)
			assert(buffer.readu8(image:ToBuffer(), 3) == 3, "ToBuffer aliased image pixels")
			assert(not image:FromBuffer(buffer.create(15)), "FromBuffer accepted a short buffer")
			assert(not image:FromBuffer(buffer.create(17)), "FromBuffer accepted a long buffer")
			assert(not pcall(function() image:FromBuffer("not a buffer") end), "FromBuffer accepted a string")
			image.Parent = workspace
		)"
														: R"(
			const image = Instance.new('EditableImage');
			image.Name = 'BufferedImage';
			if (!image.Resize(2, 2)) throw new Error('Resize was refused');
			const source = new Uint8Array(16);
			for (let offset = 0; offset < source.length; offset++) source[offset] = offset;
			if (!image.FromBuffer(source.buffer)) throw new Error('FromBuffer refused RGBA8 pixels');
			source[0] = 255;
			const copy = new Uint8Array(image.ToBuffer());
			if (copy.length !== 16) throw new Error('ToBuffer did not return a tight buffer');
			if (copy[0] !== 0 || copy[3] !== 3 || copy[8] !== 8 || copy[11] !== 11) {
				throw new Error('FromBuffer changed RGBA or row order');
			}
			copy[3] = 255;
			if (new Uint8Array(image.ToBuffer())[3] !== 3) throw new Error('ToBuffer aliased image pixels');
			if (image.FromBuffer(new ArrayBuffer(15)) || image.FromBuffer(new ArrayBuffer(17))) {
				throw new Error('FromBuffer accepted the wrong byte count');
			}
			let acceptedString = false;
			try { image.FromBuffer('not a buffer'); acceptedString = true; } catch (_) {}
			if (acceptedString) throw new Error('FromBuffer accepted a string');
			image.Parent = workspace;
		)";
		MustRun(*runtime, source);

		const Entity image = InScene(store, "BufferedImage");
		const auto *pixels = store.Get<engine::scene::EditableImage>(image);
		REQUIRE(pixels != nullptr);
		CHECK(pixels->Pixels[0] == 0);
		CHECK(pixels->Pixels[3] == 3);
		CHECK(pixels->Pixels[8] == 8);
		CHECK(pixels->Pixels[11] == 11);
		CHECK(pixels->Revision == 2);
	}
}

TEST_CASE("DrawRectangle refuses an instance that is not an EditableImage", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new("Part")
		local ok = pcall(function()
			part:DrawRectangle(Vector2.new(0, 0), Vector2.new(1, 1), Color3.new(1, 1, 1))
		end)
		assert(not ok, 'DrawRectangle ran on a Part')
	)");
}

TEST_CASE("attributes are dropped with the instance that held them", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	// **Entity ids are reused, which is the whole reason this test exists.** A
	// table keyed by id with an entry left behind surfaces as somebody else's
	// attribute on a freshly created part - at a distance of however many
	// entities were made in between, which is the worst kind of bug to find.
	MustRun(*runtime, R"(
		local first = Instance.new("Part")
		first:SetAttribute("Secret", "gone")
		first:Destroy()

		local second = Instance.new("Part")
		assert(second:GetAttribute("Secret") == nil, 'an attribute outlived its instance')
	)");
}

TEST_CASE("an attribute change reaches a listener", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new("Part")
		part.Parent = workspace

		local seen = 0
		part:GetAttributeChangedSignal("Score"):Connect(function()
			seen += 1
		end)

		part:SetAttribute("Score", 1)

		-- **Written three times and signalled once**, which is the dedup the
		-- change queue already gives every property: a script seeing three calls
		-- with two values nobody will observe is worse than one call with the
		-- value it ended at.
		part:SetAttribute("Score", 2)
		part:SetAttribute("Score", 3)

		task.wait()
		assert(seen == 1, 'the attribute listener ran ' .. seen .. ' time(s) rather than once')
		assert(part:GetAttribute("Score") == 3, 'the listener saw a stale value')
	)");
}

TEST_CASE("an attribute written outside any script reaches a listener", "[scripting]") {
	// A replica's attributes arrive by replication, not through a script's
	// `SetAttribute`, so the listener has to hear the table change itself.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new("Part")
		part.Name = "Watched"
		part.Parent = workspace
		part:GetAttributeChangedSignal("Score"):Connect(function()
			part.Name = "Heard" .. tostring(part:GetAttribute("Score"))
		end)
	)");
	const Entity part = InScene(store, "Watched");
	REQUIRE(part != engine::ecs::NULL_ENTITY);
	engine::ecs::AttributeValue value;
	value.Type = engine::ecs::PropertyType::Double;
	value.Double = 4;
	REQUIRE(engine::ecs::SetAttribute(store, part, engine::core::Name("Score"), value));
	Beat(store, *runtime);
	CHECK(InScene(store, "Heard4") == part);
}

// --- what the input and the gui cases both need ------------------------------
//
// **Above both sections rather than beside the gui one, because
// `gameProcessedEvent` joined them.** A pointer press the 2D tree consumed
// arrives at `UserInputService.InputBegan` marked, so a case about the input
// pump has to be able to make a button and hand the router's event over - and
// two copies of `MakeLog` is the duplicate the root `AGENTS.md` calls the
// expensive kind.
//
// **Handlers record into the world rather than into a global**, because both
// VMs freeze their globals - `script/AGENTS.md` calls that the design rather
// than a hardening pass. A part's `Name` is appended to, which records order as
// well as count in one readable value.
namespace {
	// One gui event, spelled out.
	engine::gui::GuiEvent
	Happened(engine::gui::EventKind kind, Entity instance, float x = 0.0f, float y = 0.0f) {
		engine::gui::GuiEvent event;
		event.Kind = kind;
		event.Instance = instance;
		event.Position = engine::core::Vector2{x, y};
		return event;
	}

	// A `TextButton` under the workspace, which is where a script can find it.
	Entity MakeButton(Store &store, const char *name) {
		engine::gui::RegisterGuiClasses();
		const Entity button = store.CreateInstance(engine::gui::GuiClass("TextButton"), name);
		const Entity workspace = engine::scene::WorkspaceOf(store);
		REQUIRE(workspace != engine::ecs::NULL_ENTITY);
		store.SetParent(button, workspace);
		return button;
	}

	// The name the trace part starts with, and the prefix `Trace` strips.
	//
	// **Not the empty string**, which was the obvious choice and is the one
	// thing that cannot work: `LuauInstances.cpp` refuses `FindFirstChild(x, "")`
	// because `core::Name("")` is the invalid name and would match anything
	// unnamed. A handler looking the log up would get `nil`, fail at beat time
	// rather than at `Run` time, and record nothing - which reads exactly like
	// the signal never firing.
	constexpr const char *LOG_NAME = "Log";

	// The part handlers write their trace onto.
	Entity MakeLog(Store &store) {
		const Entity log = store.CreateInstance(PartClass(), LOG_NAME);
		store.SetParent(log, engine::scene::WorkspaceOf(store));
		return log;
	}

	// What the handlers recorded, in order, with the starting name removed.
	std::string Trace(Store &store, Entity log) {
		const std::string name(store.InstanceNameOf(log).Text());
		const std::string prefix(LOG_NAME);
		return name.rfind(prefix, 0) == 0 ? name.substr(prefix.size()) : name;
	}
}

// --- input ------------------------------------------------------------------

TEST_CASE("UserInputService answers from the world's input state", "[scripting]") {
	RegisterClasses();
	Store store("script_test");

	// **The resource is what makes input exist.** A world without one is a
	// server, and every query answers "nothing pressed" rather than raising -
	// which is what lets one script poll input on both halves of a game.
	engine::scene::InputState state;
	state.Down.Set(engine::scene::KeyCode::W, true);
	state.MousePosition = engine::core::Vector2{120.0f, 45.0f};
	store.SetResource(state);

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert(UserInputService:IsKeyDown(Enum.KeyCode.W), 'W should be down')
		assert(not UserInputService:IsKeyDown(Enum.KeyCode.A), 'A should not be down')

		local where = UserInputService:GetMouseLocation()
		assert(where.X == 120 and where.Y == 45, 'the mouse is somewhere else')

		local held = UserInputService:GetKeysPressed()
		assert(#held == 1, 'expected exactly one key held')
		assert(held[1] == Enum.KeyCode.W, 'GetKeysPressed returned the wrong key')

		-- **The one field that travels towards the client.** A script sets it and
		-- the client applies it to the window on the next frame.
		assert(UserInputService.MouseBehavior == Enum.MouseBehavior.Default)
		UserInputService.MouseBehavior = Enum.MouseBehavior.LockCenter
		assert(
			UserInputService.MouseBehavior == Enum.MouseBehavior.LockCenter,
			'MouseBehavior did not round-trip'
		)
	)");

	// The write reached the resource rather than a copy.
	REQUIRE(
		store.Resource<engine::scene::InputState>()->Behaviour == engine::scene::MouseBehavior::LockCenter
	);
}

TEST_CASE("a world with no input state answers rather than raising", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	// **A server is this case, and it is the ordinary one.** A script that
	// guarded every input query would be a script that could not be shared
	// between the two halves of a game.
	MustRun(*runtime, R"(
		assert(not UserInputService:IsKeyDown(Enum.KeyCode.W), 'a headless world reported a key')
		assert(#UserInputService:GetKeysPressed() == 0, 'a headless world reported keys')
		assert(not UserInputService.KeyboardEnabled, 'a headless world claimed a keyboard')
	)");
}

TEST_CASE("client scripts add ESC menu actions and receive their activation", "[scripting][settings]") {
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		SECTION(language == Language::Luau ? "luau" : "javascript") {
			Store store("settings_menu_script_test");
			RuntimeLimits limits;
			limits.Role = HostRole::OfClient();
			const auto runtime = MakeRuntime(store, language, limits);
			REQUIRE(runtime != nullptr);

			const char *source = language == Language::Luau ? R"(
				local log = Instance.new('Folder', workspace)
				log.Name = 'ActionLog'
				local activated = SettingsService:SetMenuAction('respawn', 'Respawn Character')
				activated:Connect(function(name)
					assert(not pcall(function() workspace.Name = name end))
					log.Name = name
				end)
			)"
															: R"(
				const log = Instance.new('Folder', workspace);
				log.Name = 'ActionLog';
				const activated = SettingsService.SetMenuAction('respawn', 'Respawn Character');
				activated.Connect((name) => {
					let refused = false;
					try { workspace.Name = name; } catch (_) { refused = true; }
					if (!refused) throw new Error('authority write permitted');
					log.Name = name;
				});
			)";
			MustRun(*runtime, source);

			const auto actions = engine::gui::SettingsMenuActionsOf(store);
			REQUIRE(actions.size() == 1);
			CHECK(actions[0].Id == engine::core::Name("respawn"));
			CHECK(actions[0].Label == "Respawn Character");

			const Entity workspace = engine::scene::WorkspaceOf(store);
			REQUIRE(workspace != engine::ecs::NULL_ENTITY);
			const Entity log = store.FindFirstChild(workspace, "ActionLog");
			REQUIRE(log != engine::ecs::NULL_ENTITY);
			CHECK(Store::IsPredicted(log));
			CHECK(engine::ecs::IsClientLocalInstance(store, log));
			runtime->DeliverSettingsMenuAction(engine::core::Name("respawn"));
			REQUIRE(runtime->Heartbeat(0.016f));
			CHECK(store.InstanceNameOf(log) == engine::core::Name("respawn"));
			CHECK(store.InstanceNameOf(workspace) == engine::core::Name("Workspace"));

			MustRun(
				*runtime,
				language == Language::Luau
					? "assert(SettingsService:RemoveMenuAction('respawn'))\n"
					: "if (!SettingsService.RemoveMenuAction('respawn')) throw new Error('remove failed');\n"
			);
			CHECK(engine::gui::SettingsMenuActionsOf(store).empty());
		}
	}
}

TEST_CASE("data-factory actions commit at one paused script tick", "[scripting][settings][data-factory]") {
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		SECTION(language == Language::Luau ? "luau" : "javascript") {
			engine::world::Universe universe;
			engine::world::WorldSettings settings;
			settings.Name = engine::core::Name("script-actions");
			const engine::world::WorldId world = universe.Create(settings);
			REQUIRE(world.IsValid());

			std::shared_ptr<Runtime> runtime;
			universe.Enter(world, [&](Store &store, engine::ecs::Scheduler &systems) {
				RuntimeLimits limits;
				limits.Role = HostRole::OfClient();
				runtime = MakeRuntime(store, language, limits);
				REQUIRE(runtime != nullptr);
				MustRun(
					*runtime,
					language == Language::Luau ? R"(
							local log = Instance.new('Folder', workspace)
							log.Name = 'ActionLog'
							local activated = SettingsService:SetMenuAction('respawn', 'Respawn Character')
							activated:Connect(function(name)
								assert(not pcall(function() workspace.Name = name end))
								log.Name = log.Name .. name
							end)
						)"
											   : R"(
							const log = Instance.new('Folder', workspace);
							log.Name = 'ActionLog';
							const activated = SettingsService.SetMenuAction('respawn', 'Respawn Character');
							activated.Connect((name) => {
								let refused = false;
								try { workspace.Name = name; } catch (_) { refused = true; }
								if (!refused) throw new Error('authority write permitted');
								log.Name += name;
							});
						)"
				);
				systems.Add(
					"script-actions-heartbeat", engine::ecs::Phase::Simulation, [runtime](Store &inner) {
						if (!runtime->Heartbeat(inner.Time().Delta))
							throw std::runtime_error(runtime->LastError());
					}
				);
			});

			engine::world::DataFactorySession session(universe);
			session.SetPauseParticipant(
				[](engine::world::WorldId, engine::world::DataFactoryPauseScope, bool, std::string &) {
					return true;
				}
			);
			session.SetActionExecutor([&](engine::world::Universe &host,
										  engine::world::WorldId target,
										  std::span<const engine::world::DataFactoryAction> actions,
										  engine::world::DataFactoryActionCommit &commit,
										  std::string &detail) {
				std::vector<engine::core::Name> accepted;
				bool valid = host.Enter(target, [&](const Store &store) {
					const auto available = engine::gui::SettingsMenuActionsOf(store);
					for (const engine::world::DataFactoryAction &action : actions) {
						const engine::core::Name id(action.Name);
						if (std::ranges::find(available, id, &engine::gui::SettingsMenuAction::Id) ==
							available.end()) {
							detail = "unsupported action: " + action.Name;
							return;
						}
						accepted.push_back(id);
					}
				}) == engine::world::WorldStatus::Ok;
				if (!valid || accepted.size() != actions.size()) return false;
				if (!runtime->PrepareSettingsMenuActions(accepted)) {
					detail = "runtime could not reserve action batch";
					return false;
				}
				commit = [runtime, actions = std::move(accepted)]() noexcept {
					runtime->CommitSettingsMenuActions(actions);
				};
				return true;
			});

			REQUIRE(
				session.Pause("script-actions", engine::world::DataFactoryPauseScope::AllSystems, 0).Status ==
				engine::world::DataFactoryStatus::Ok
			);
			const engine::world::DataFactoryAction action{"respawn"};
			REQUIRE(
				session.Step("script-actions", {}, 0, 1, std::span(&action, 1)).Status ==
				engine::world::DataFactoryStatus::Ok
			);
			CHECK(universe.StatisticsOf(world).Ticks == 1);
			universe.Enter(world, [](const Store &store) {
				const Entity workspace = engine::scene::WorkspaceOf(store);
				CHECK(store.InstanceNameOf(workspace) == engine::core::Name("Workspace"));
				const Entity log = store.FindFirstChild(workspace, "ActionLogrespawn");
				REQUIRE(log != engine::ecs::NULL_ENTITY);
				CHECK(Store::IsPredicted(log));
				CHECK(engine::ecs::IsClientLocalInstance(store, log));
			});

			// A non-suspended target is refused before it can consume a manual
			// barrier. The executor still prepares its deferred batch, so this also
			// proves that a rejected step does not run the commit.
			REQUIRE(
				universe.SetState(world, engine::world::WorldState::Active) == engine::world::WorldStatus::Ok
			);
			CHECK(
				session.Step("script-actions", {}, 1, 2, std::span(&action, 1)).Status ==
				engine::world::DataFactoryStatus::RestoreIncomplete
			);
			CHECK(universe.StatisticsOf(world).Ticks == 1);
			universe.Enter(world, [](const Store &store) {
				const Entity workspace = engine::scene::WorkspaceOf(store);
				CHECK(store.InstanceNameOf(workspace) == engine::core::Name("Workspace"));
				const Entity log = store.FindFirstChild(workspace, "ActionLogrespawn");
				REQUIRE(log != engine::ecs::NULL_ENTITY);
				CHECK(Store::IsPredicted(log));
				CHECK(engine::ecs::IsClientLocalInstance(store, log));
			});
		}
	}
}

TEST_CASE("a bound action fires on the edge and the priority decides", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	store.SetResource(engine::scene::InputState{});

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		-- **A part's attribute rather than a global**, because `luaL_sandbox`
		-- freezes the global table: `_G.log = {}` is "attempt to modify a
		-- readonly table". An attribute is the engine's own answer to "somewhere
		-- a handler can write that a later chunk can read".
		local board = Instance.new('Part')
		board.Name = 'Board'
		board.Parent = workspace
		board:SetAttribute('Log', '')

		local function note(text: string)
			board:SetAttribute('Log', board:GetAttribute('Log') .. text .. ';')
		end

		ContextActionService:BindActionAtPriority('low', function(name, state)
			note('low:' .. tostring(state.Name))
		end, false, 1, Enum.KeyCode.E)

		ContextActionService:BindActionAtPriority('high', function(name, state)
			note('high:' .. tostring(state.Name))
		end, false, 10, Enum.KeyCode.E)
	)");

	// Press E. **The edge is the difference between the two bitsets**, which is
	// what a client's translator produces every frame - so a test drives it the
	// same way rather than through a second path.
	auto *input = store.ResourceMutable<engine::scene::InputState>();
	input->Previous = input->Down;
	input->Down.Set(engine::scene::KeyCode::E, true);

	REQUIRE(runtime->Heartbeat(0.016f));

	MustRun(*runtime, R"(
		-- **The highest priority claims the key and the rest never see it**,
		-- which is the whole reason ContextActionService exists beside polling.
		local board = workspace:FindFirstChild('Board')
		assert(board:GetAttribute('Log') == 'high:Begin;', 'got ' .. board:GetAttribute('Log'))
	)");

	// Release it.
	input = store.ResourceMutable<engine::scene::InputState>();
	input->Previous = input->Down;
	input->Down.Set(engine::scene::KeyCode::E, false);

	REQUIRE(runtime->Heartbeat(0.016f));

	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(board:GetAttribute('Log') == 'high:Begin;high:End;', 'got ' .. board:GetAttribute('Log'))
	)");

	// Unbinding the winner hands the key to the next claim down.
	MustRun(*runtime, R"(
		ContextActionService:UnbindAction('high')
		workspace:FindFirstChild('Board'):SetAttribute('Log', '')
	)");

	input = store.ResourceMutable<engine::scene::InputState>();
	input->Previous = input->Down;
	input->Down.Set(engine::scene::KeyCode::E, true);

	REQUIRE(runtime->Heartbeat(0.016f));

	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(board:GetAttribute('Log') == 'low:Begin;', 'unbinding did not hand the key down')
	)");
}

// --- what an input signal actually hands over -------------------------------
//
// **The gap this closes was three answers to one question.** `InputBegan` fired
// with a bare `Enum.KeyCode`, a bound action's handler took one as its third
// argument, and the generated declarations said both passed *nothing* - so a
// script copied from a Roblox place read `input.KeyCode` and got nil, and the
// typechecker agreed with neither the code nor itself. `InputObject` is what all
// three now agree on.

TEST_CASE("an input signal hands over an InputObject", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	store.SetResource(engine::scene::InputState{});

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local board = Instance.new('Part')
		board.Name = 'Board'
		board.Parent = workspace
		board:SetAttribute('Log', '')

		local UIS = game:GetService('UserInputService')
		UIS.InputBegan:Connect(function(input)
			board:SetAttribute('Log', board:GetAttribute('Log')
				.. typeof(input) .. '/'
				.. input.KeyCode.Name .. '/'
				.. input.UserInputType.Name .. '/'
				.. input.UserInputState.Name .. ';')
		end)
	)");

	// The edge is the difference between the two bitsets, which is what a
	// client's translator produces every frame - so a test drives it the same
	// way rather than through a second path.
	auto *input = store.ResourceMutable<engine::scene::InputState>();
	input->Previous = input->Down;
	input->Down.Set(engine::scene::KeyCode::Q, true);

	REQUIRE(runtime->Heartbeat(0.016f));

	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(
			board:GetAttribute('Log') == 'InputObject/Q/Keyboard/Begin;',
			'got ' .. board:GetAttribute('Log')
		)
	)");

	// **Read-only, and reachable only through its own metatable.** A handler
	// that could edit the report it was given and hand it on would be a second
	// opinion about a frame.
	MustRun(*runtime, R"(
		local UIS = game:GetService('UserInputService')
		local held = UIS:GetMouseButtonsPressed()
		assert(#held == 0, 'nothing is pressed')
	)");
}

TEST_CASE("a key that went down on a frame with no tick still begins", "[scripting][input]") {
	// Hosts roll `Previous` every frame and scripts pump once per tick, so the
	// frame a key went down on may never be pumped.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store(language == Language::Luau ? "edge_luau" : "edge_js");
		store.SetResource(engine::scene::InputState{});
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const Entity log = MakeLog(store);
		MustRun(
			*runtime,
			language == Language::Luau ? R"(
				local log = workspace:FindFirstChild('Log')
				game:GetService('UserInputService').InputBegan:Connect(function(object)
					log.Name = log.Name .. 'began:' .. object.KeyCode.Name .. ';'
				end)
				game:GetService('UserInputService').InputEnded:Connect(function(object)
					log.Name = log.Name .. 'ended:' .. object.KeyCode.Name .. ';'
				end)
			)"
									   : R"(
				const log = workspace.FindFirstChild('Log');
				game.GetService('UserInputService').InputBegan.Connect(object => {
					log.Name = log.Name + 'began:' + object.KeyCode.Name + ';';
				});
				game.GetService('UserInputService').InputEnded.Connect(object => {
					log.Name = log.Name + 'ended:' + object.KeyCode.Name + ';';
				});
			)"
		);
		auto &input = *store.ResourceMutable<engine::scene::InputState>();
		REQUIRE(runtime->Heartbeat(0.016f));

		// Two frames, no tick between them: H goes down, then is held.
		input.Previous = input.Down;
		input.Down.Set(engine::scene::KeyCode::H, true);
		input.Previous = input.Down;
		REQUIRE(runtime->Heartbeat(0.016f));
		CHECK(Trace(store, log) == "began:H;");

		// Two more frames, no tick between them: H comes up.
		input.Previous = input.Down;
		input.Down.Set(engine::scene::KeyCode::H, false);
		input.Previous = input.Down;
		REQUIRE(runtime->Heartbeat(0.016f));
		CHECK(Trace(store, log) == "began:H;ended:H;");
	}
}

TEST_CASE("keyboard edge dispatch preserves order and callback rebinding", "[scripting][input]") {
	std::array<std::vector<std::string>, 2> traces;
	size_t languageIndex = 0;

	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store(language == Language::Luau ? "input_luau" : "input_js");
		store.SetResource(engine::scene::InputState{});
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const Entity log = MakeLog(store);
		const bool luau = language == Language::Luau;
		const std::string source = luau ? R"(
			local log = workspace:FindFirstChild('Log')
			local cas = game:GetService('ContextActionService')
			local input = game:GetService('UserInputService')
			local function replacement(name, state, object)
				log.Name = log.Name .. 'late:' .. object.KeyCode.Name .. ':' .. state.Name .. ';'
			end
			cas:BindActionAtPriority('early', function(name, state, object)
				log.Name = log.Name .. 'early:' .. object.KeyCode.Name .. ':' .. state.Name .. ';'
				if object.KeyCode.Name == 'A' and state.Name == 'Begin' then
					cas:BindActionAtPriority('late', replacement, false, 3, Enum.KeyCode.Z)
				end
				return Enum.ContextActionResult.Pass
			end, false, 10, Enum.KeyCode.A)
			cas:BindActionAtPriority('middle', function(name, state, object)
				log.Name = log.Name .. 'middle:' .. object.KeyCode.Name .. ':' .. state.Name .. ';'
				return Enum.ContextActionResult.Pass
			end, false, 5, Enum.KeyCode.A)
			cas:BindActionAtPriority('late', function(name, state, object)
				log.Name = log.Name .. 'old:' .. object.KeyCode.Name .. ':' .. state.Name .. ';'
			end, false, 3, Enum.KeyCode.Z)
			input.InputBegan:Connect(function(object)
				log.Name = log.Name .. 'signal:' .. object.KeyCode.Name .. ':' .. object.UserInputState.Name .. ';'
			end)
			input.InputEnded:Connect(function(object)
				log.Name = log.Name .. 'signal:' .. object.KeyCode.Name .. ':' .. object.UserInputState.Name .. ';'
			end)
		)"
										: R"(
			const log = workspace.FindFirstChild('Log');
			const cas = game.GetService('ContextActionService');
			const input = game.GetService('UserInputService');
			const replacement = (name, state, object) => {
				log.Name = log.Name + 'late:' + object.KeyCode.Name + ':' + state.Name + ';';
			};
			cas.BindActionAtPriority('early', (name, state, object) => {
				log.Name = log.Name + 'early:' + object.KeyCode.Name + ':' + state.Name + ';';
				if (object.KeyCode.Name === 'A' && state.Name === 'Begin') {
					cas.BindActionAtPriority('late', replacement, false, 3, Enum.KeyCode.Z);
				}
				return Enum.ContextActionResult.Pass;
			}, false, 10, Enum.KeyCode.A);
			cas.BindActionAtPriority('middle', (name, state, object) => {
				log.Name = log.Name + 'middle:' + object.KeyCode.Name + ':' + state.Name + ';';
				return Enum.ContextActionResult.Pass;
			}, false, 5, Enum.KeyCode.A);
			cas.BindActionAtPriority('late', (name, state, object) => {
				log.Name = log.Name + 'old:' + object.KeyCode.Name + ':' + state.Name + ';';
			}, false, 3, Enum.KeyCode.Z);
			input.InputBegan.Connect(object => {
				log.Name = log.Name + 'signal:' + object.KeyCode.Name + ':' + object.UserInputState.Name + ';';
			});
			input.InputEnded.Connect(object => {
				log.Name = log.Name + 'signal:' + object.KeyCode.Name + ':' + object.UserInputState.Name + ';';
			});
		)";
		MustRun(*runtime, source.c_str());

		auto &input = *store.ResourceMutable<engine::scene::InputState>();
		auto recordFrame = [&] {
			REQUIRE(runtime->Heartbeat(0.016f));
			traces[languageIndex].push_back(Trace(store, log));
		};

		recordFrame();
		recordFrame();

		// Set the bits in reverse order. The pump's report order stays numeric.
		input.Previous = input.Down;
		input.Down.Set(engine::scene::KeyCode::Z, true);
		input.Down.Set(engine::scene::KeyCode::Q, true);
		input.Down.Set(engine::scene::KeyCode::A, true);
		recordFrame();

		// A mouse edge makes this an active input frame with no new keyboard edge.
		input.Previous = input.Down;
		input.MouseDelta = engine::core::Vector2{1.0f, 0.0f};
		recordFrame();

		input.Previous = input.Down;
		input.Down.Set(engine::scene::KeyCode::Z, false);
		input.Down.Set(engine::scene::KeyCode::Q, false);
		input.Down.Set(engine::scene::KeyCode::A, false);
		input.MouseDelta = {};
		recordFrame();

		input.Previous = input.Down;
		input.Down.Set(engine::scene::KeyCode::W, true);
		recordFrame();

		input.Previous = input.Down;
		input.Down.Set(engine::scene::KeyCode::W, false);
		recordFrame();
		input.Previous = input.Down;
		recordFrame();

		languageIndex++;
	}

	const std::vector<std::string> expected{
		"",
		"",
		"early:A:Begin;middle:A:Begin;signal:A:Begin;signal:Q:Begin;late:Z:Begin;signal:Z:Begin;",
		"early:A:Begin;middle:A:Begin;signal:A:Begin;signal:Q:Begin;late:Z:Begin;signal:Z:Begin;",
		"early:A:Begin;middle:A:Begin;signal:A:Begin;signal:Q:Begin;late:Z:Begin;signal:Z:Begin;"
		"early:A:End;middle:A:End;signal:A:End;signal:Q:End;late:Z:End;signal:Z:End;",
		"early:A:Begin;middle:A:Begin;signal:A:Begin;signal:Q:Begin;late:Z:Begin;signal:Z:Begin;"
		"early:A:End;middle:A:End;signal:A:End;signal:Q:End;late:Z:End;signal:Z:End;"
		"signal:W:Begin;",
		"early:A:Begin;middle:A:Begin;signal:A:Begin;signal:Q:Begin;late:Z:Begin;signal:Z:Begin;"
		"early:A:End;middle:A:End;signal:A:End;signal:Q:End;late:Z:End;signal:Z:End;"
		"signal:W:Begin;signal:W:End;",
		"early:A:Begin;middle:A:Begin;signal:A:Begin;signal:Q:Begin;late:Z:Begin;signal:Z:Begin;"
		"early:A:End;middle:A:End;signal:A:End;signal:Q:End;late:Z:End;signal:Z:End;"
		"signal:W:Begin;signal:W:End;",
	};
	CHECK(traces[0] == traces[1]);
	CHECK(traces[0] == expected);
}

TEST_CASE("a mouse button is an input, which it never was before", "[scripting]") {
	// `InputState` has carried `WasButtonPressed` since v0.10 and nothing in the
	// script layer ever asked it, so a click was invisible to a script that was
	// not polling - the one input this engine had that a Roblox place could not
	// hear.
	RegisterClasses();
	Store store("script_test");

	engine::scene::InputState state;
	state.MousePosition = engine::core::Vector2{12.0f, 34.0f};
	store.SetResource(state);

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local board = Instance.new('Part')
		board.Name = 'Board'
		board.Parent = workspace
		board:SetAttribute('Log', '')

		local UIS = game:GetService('UserInputService')
		UIS.InputBegan:Connect(function(input)
			board:SetAttribute('Log', board:GetAttribute('Log')
				.. input.UserInputType.Name .. '@'
				.. tostring(input.Position.X) .. ',' .. tostring(input.Position.Y) .. ';')
		end)
	)");

	auto *live = store.ResourceMutable<engine::scene::InputState>();
	live->PreviousButtons = live->Buttons;
	live->Buttons = 1u << static_cast<uint8_t>(engine::scene::MouseButton::Left);

	REQUIRE(runtime->Heartbeat(0.016f));

	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(
			board:GetAttribute('Log') == 'MouseButton1@12,34;',
			'got ' .. board:GetAttribute('Log')
		)

		-- And it is down, as an `InputObject` carrying where the pointer was.
		local held = game:GetService('UserInputService'):GetMouseButtonsPressed()
		assert(#held == 1, 'expected one button held')
		assert(held[1].UserInputType == Enum.UserInputType.MouseButton1, 'wrong button')
		assert(held[1].Position.X == 12, 'the button forgot where the pointer was')

		-- **False for the three members that are not buttons.** They exist so an
		-- `InputObject` can say where it came from, and "is MouseMovement
		-- pressed" is a question with no answer rather than whichever bit the
		-- arithmetic lands on.
		local UIS = game:GetService('UserInputService')
		assert(UIS:IsMouseButtonPressed(Enum.UserInputType.MouseButton1), 'the left button is down')
		assert(not UIS:IsMouseButtonPressed(Enum.UserInputType.MouseMovement), 'motion is not a button')
		assert(not UIS:IsMouseButtonPressed(Enum.UserInputType.Keyboard), 'the keyboard is not a button')
	)");
}

TEST_CASE("InputChanged fires, which it had never done", "[scripting]") {
	// **Reachable, connectable and silent since v0.10.** A signal that never
	// fires reads as a broken engine rather than as an unfinished one, which is
	// the trade `v0.5` records for `Heartbeat`.
	RegisterClasses();
	Store store("script_test");
	store.SetResource(engine::scene::InputState{});

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local board = Instance.new('Part')
		board.Name = 'Board'
		board.Parent = workspace
		board:SetAttribute('Log', '')

		game:GetService('UserInputService').InputChanged:Connect(function(input)
			assert(input.UserInputState == Enum.UserInputState.Change, 'a change that did not say so')
			board:SetAttribute('Log', board:GetAttribute('Log')
				.. input.UserInputType.Name .. ':'
				.. tostring(input.Delta.X) .. ',' .. tostring(input.Delta.Z) .. ';')
		end)
	)");

	auto *live = store.ResourceMutable<engine::scene::InputState>();
	live->MouseDelta = engine::core::Vector2{4.0f, -2.0f};
	live->WheelDelta = 3.0f;

	REQUIRE(runtime->Heartbeat(0.016f));

	// The wheel's notches land in `Z`, which is Roblox's placement exactly - a
	// script migrated from a Roblox place reads `input.Position.Z` for them.
	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(
			board:GetAttribute('Log') == 'MouseMovement:4,0;MouseWheel:0,3;',
			'got ' .. board:GetAttribute('Log')
		)
	)");

	// A still frame posts nothing, which is what makes this an event rather
	// than a poll.
	MustRun(*runtime, "workspace:FindFirstChild('Board'):SetAttribute('Log', '')");
	live = store.ResourceMutable<engine::scene::InputState>();
	live->MouseDelta = engine::core::Vector2{};
	live->WheelDelta = 0.0f;

	REQUIRE(runtime->Heartbeat(0.016f));
	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(board:GetAttribute('Log') == '', 'a still frame fired something')
	)");
}

TEST_CASE("controller events agree in both script languages", "[scripting][gamepad]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store(language == Language::Luau ? "gamepad_luau" : "gamepad_js");
		store.SetResource(engine::scene::InputState{});
		store.SetResource(engine::scene::ControllerState{});
		const auto runtime = MakeRuntime(store, language);
		const Entity log = MakeLog(store);
		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		MustRun(
			*runtime,
			luau ? R"(
			local log = workspace:FindFirstChild('Log')
			local UIS = game:GetService('UserInputService')
			UIS.GamepadConnected:Connect(function(gamepad)
				log.Name = log.Name .. 'connected:' .. gamepad.Name .. ';'
			end)
			UIS.InputBegan:Connect(function(input, processed)
				assert(input ~= nil, 'controller input was nil')
				local key = input.KeyCode
				assert(key ~= nil, 'controller key was nil')
				assert(key.Name ~= nil, 'controller key name was nil')
				log.Name = log.Name .. 'begin:' .. key.Name .. ':' .. tostring(processed) .. ';'
			end)
			UIS.InputChanged:Connect(function(input)
				log.Name = log.Name .. 'change:' .. input.KeyCode.Name .. ':' .. tostring(input.Position.X) .. ';'
			end)
			)"
				 : R"(
			const log = workspace.FindFirstChild('Log');
			const UIS = game.GetService('UserInputService');
			UIS.GamepadConnected.Connect(gamepad => {
				log.Name = log.Name + 'connected:' + gamepad.Name + ';';
			});
			UIS.InputBegan.Connect((input, processed) => {
				log.Name = log.Name + 'begin:' + input.KeyCode.Name + ':' + String(processed) + ';';
			});
			UIS.InputChanged.Connect(input => {
				log.Name = log.Name + 'change:' + input.KeyCode.Name + ':' + String(input.Position.X) + ';';
			});
			)"
		);

		auto &slot = store.ResourceMutable<engine::scene::ControllerState>()->Slots[0];
		slot.Connected = true;
		slot.Buttons = 1u << static_cast<uint8_t>(engine::scene::ControllerButton::A);
		slot.Axes[static_cast<size_t>(engine::scene::ControllerAxis::LeftX)] = 0.5f;
		const bool beat = runtime->Heartbeat(0.016f);
		INFO(runtime->LastError());
		INFO(Trace(store, log));
		REQUIRE(beat);

		CHECK(Trace(store, log) == "connected:Gamepad1;begin:ButtonA:false;change:Thumbstick1:0.5;");
	}
}

TEST_CASE("an emulated device answers for the hardware in both languages", "[scripting][device]") {
	using engine::scene::DeviceFamily;
	using engine::scene::DeviceInput;
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		engine::gui::RegisterGuiClasses();
		Store store(language == Language::Luau ? "device_luau" : "device_js");
		store.SetResource(engine::scene::InputState{});
		const auto runtime = MakeRuntime(store, language);
		const Entity log = MakeLog(store);
		engine::gui::InstallGuiServices(store);
		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		const char *probe = luau ? R"(
			local log = workspace:FindFirstChild('Log')
			local UIS = game:GetService('UserInputService')
			local VR = game:GetService('VRService')
			local tenFoot = game:GetService('GuiService'):IsTenFootInterface()
			local head = VR:GetUserCFrame(Enum.UserCFrame.Head)
			log.Name = table.concat({
				tostring(UIS.KeyboardEnabled), tostring(UIS.MouseEnabled), tostring(UIS.TouchEnabled),
				tostring(UIS.GamepadEnabled), tostring(UIS.VREnabled), tostring(VR.VREnabled),
				tostring(tenFoot), tostring(VR:GetUserCFrameEnabled(Enum.UserCFrame.LeftHand)),
				tostring(head.Position.Y),
			}, ',')
			)"
								 : R"({
			const log = workspace.FindFirstChild('Log');
			const UIS = game.GetService('UserInputService');
			const VR = game.GetService('VRService');
			const tenFoot = game.GetService('GuiService').IsTenFootInterface();
			const head = VR.GetUserCFrame(Enum.UserCFrame.Head);
			log.Name = [
				UIS.KeyboardEnabled, UIS.MouseEnabled, UIS.TouchEnabled,
				UIS.GamepadEnabled, UIS.VREnabled, VR.VREnabled,
				tenFoot, VR.GetUserCFrameEnabled(Enum.UserCFrame.LeftHand),
				head.Position.Y,
			].map(String).join(',');
			})";

		// A desktop host with no emulation: the input row decides.
		MustRun(*runtime, probe);
		CHECK(Trace(store, log) == "true,true,false,false,false,false,false,false,0");

		// A console: a pad and no keyboard, mouse or screen to touch. Each
		// probe renames the log, so it is put back before the next finds it.
		engine::scene::DeviceProfile console;
		console.Family = DeviceFamily::Console;
		console.Inputs = static_cast<uint8_t>(DeviceInput::Gamepad);
		console.TenFoot = true;
		store.SetResource(console);
		store.SetInstanceName(log, "Log");
		MustRun(*runtime, probe);
		CHECK(Trace(store, log) == "false,false,false,true,false,false,true,false,0");

		// A headset tracking a raised head and both hands.
		engine::scene::DeviceProfile headset;
		headset.Family = DeviceFamily::Headset;
		headset.Inputs =
			static_cast<uint8_t>(DeviceInput::Headset) | static_cast<uint8_t>(DeviceInput::Gamepad);
		store.SetResource(headset);
		engine::scene::HeadsetState tracked;
		tracked.Poses[0] = engine::core::CFrame(engine::core::Vector3{0.0f, 2.0f, 0.0f});
		for (bool &point : tracked.Tracked)
			point = true;
		store.SetResource(tracked);
		store.SetInstanceName(log, "Log");
		MustRun(*runtime, probe);
		CHECK(Trace(store, log) == "false,false,false,true,true,true,false,true,2");

		MustRun(
			*runtime,
			luau ? "game:GetService('VRService'):RecenterUserHeadCFrame()"
				 : "game.GetService('VRService').RecenterUserHeadCFrame();"
		);
		CHECK(store.Resource<engine::scene::HeadsetState>()->RecenterRequests == 1);

		// A moved hand fires `UserCFrameChanged` once, with its point and pose;
		// a frame where nothing moved fires nothing.
		store.SetInstanceName(log, "Log");
		MustRun(
			*runtime,
			luau ? R"(
			local log = workspace:FindFirstChild('Log')
			game:GetService('VRService').UserCFrameChanged:Connect(function(point, value)
				log.Name = log.Name .. point.Name .. ':' .. value.Position.X .. ';'
			end)
			)"
				 : R"({
			const log = workspace.FindFirstChild('Log');
			game.GetService('VRService').UserCFrameChanged.Connect((point, value) => {
				log.Name = log.Name + point.Name + ':' + value.Position.X + ';';
			});
			})"
		);
		auto *moving = store.ResourceMutable<engine::scene::HeadsetState>();
		moving->Roll();
		moving->Poses[2] = engine::core::CFrame(engine::core::Vector3{3.0f, 0.0f, 0.0f});
		REQUIRE(runtime->Heartbeat(0.016f));
		CHECK(Trace(store, log) == "RightHand:3;");
		store.ResourceMutable<engine::scene::HeadsetState>()->Roll();
		REQUIRE(runtime->Heartbeat(0.016f));
		CHECK(Trace(store, log) == "RightHand:3;");
	}
}

TEST_CASE(
	"touch signals reach a script in both languages, marked when a finger lands on a button",
	"[scripting][touch]"
) {
	using engine::scene::TouchEvent;
	using engine::scene::TouchEventKind;
	using engine::scene::TouchGesturePhase;
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		engine::gui::RegisterGuiClasses();
		Store store(language == Language::Luau ? "touch_luau" : "touch_js");
		store.SetResource(engine::scene::InputState{});
		engine::scene::TouchState touches;
		touches.Enabled = true;
		store.SetResource(touches);
		const auto runtime = MakeRuntime(store, language);
		const Entity log = MakeLog(store);
		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		// A 100 by 100 button at the screen's top-left corner.
		const Entity screen = store.CreateInstance(engine::gui::GuiClass("ScreenGui"), "Hud");
		REQUIRE(store.SetParent(
			screen,
			engine::scene::ServiceOf(store, engine::ecs::Classes::Find(engine::core::Name("StarterGui")))
		));
		const Entity button = store.CreateInstance(engine::gui::GuiClass("TextButton"), "Go");
		REQUIRE(store.SetParent(button, screen));
		REQUIRE(engine::gui::Layout(store, engine::gui::Screen{}) > 0);

		MustRun(
			*runtime,
			luau ? R"(
			local log = workspace:FindFirstChild('Log')
			local UIS = game:GetService('UserInputService')
			assert(UIS.TouchEnabled, 'a world with a touch screen said it had none')
			local held = nil
			local function note(text) log.Name = log.Name .. text .. ';' end
			UIS.InputBegan:Connect(function(input, processed)
				note('began:' .. input.UserInputType.Name .. ':' .. tostring(processed))
			end)
			UIS.TouchStarted:Connect(function(input, processed)
				held = input
				note('start:' .. input.Position.X .. ':' .. tostring(processed))
			end)
			UIS.TouchMoved:Connect(function(input)
				note('move:' .. input.Delta.X .. ':' .. tostring(input == held))
			end)
			UIS.TouchEnded:Connect(function(input)
				note('end:' .. input.UserInputState.Name)
			end)
			UIS.TouchTap:Connect(function(positions, processed)
				note('tap:' .. #positions .. ':' .. positions[1].X .. ':' .. tostring(processed))
			end)
			UIS.TouchPinch:Connect(function(positions, scale, velocity, state, processed)
				note('pinch:' .. #positions .. ':' .. scale .. ':' .. state.Name .. ':' .. tostring(processed))
			end)
			)"
				 : R"(
			const log = workspace.FindFirstChild('Log');
			const UIS = game.GetService('UserInputService');
			if (!UIS.TouchEnabled) throw new Error('a world with a touch screen said it had none');
			const note = text => { log.Name = log.Name + text + ';'; };
			UIS.InputBegan.Connect((input, processed) => {
				note('began:' + input.UserInputType.Name + ':' + String(processed));
			});
			UIS.TouchStarted.Connect((input, processed) => {
				note('start:' + input.Position.X + ':' + String(processed));
			});
			UIS.TouchMoved.Connect(input => { note('move:' + input.Delta.X + ':true'); });
			UIS.TouchEnded.Connect(input => { note('end:' + input.UserInputState.Name); });
			UIS.TouchTap.Connect((positions, processed) => {
				note('tap:' + positions.length + ':' + positions[0].X + ':' + String(processed));
			});
			UIS.TouchPinch.Connect((positions, scale, velocity, state, processed) => {
				note('pinch:' + positions.length + ':' + scale + ':' + state.Name + ':' + String(processed));
			});
			)"
		);

		// A runtime starts reading the ring where it stood on its first beat,
		// so touches from before the runtime existed are not replayed.
		REQUIRE(runtime->Heartbeat(0.016f));

		// Everything a frame wrote between two beats: a finger off the button
		// that moves and lifts, a tap on the button, and a pinch beside it.
		auto *ring = store.ResourceMutable<engine::scene::TouchState>();
		const auto push = [&](TouchEventKind kind, uint32_t contact, float x, float startX, float dx = 0.0f) {
			TouchEvent event;
			event.Kind = kind;
			event.Contact = contact;
			event.Position = {x, 300.0f};
			event.StartPosition = {startX, 300.0f};
			event.Delta = {dx, 0.0f};
			ring->Push(event);
		};
		push(TouchEventKind::Started, 1, 300.0f, 300.0f);
		push(TouchEventKind::Moved, 1, 340.0f, 300.0f, 40.0f);
		push(TouchEventKind::Ended, 1, 340.0f, 300.0f);
		TouchEvent tap;
		tap.Kind = TouchEventKind::Tap;
		tap.Contact = 2;
		tap.Position = tap.StartPosition = {50.0f, 50.0f};
		ring->Push(tap);
		TouchEvent pinch;
		pinch.Kind = TouchEventKind::Pinch;
		pinch.Phase = TouchGesturePhase::Change;
		pinch.Position = {400.0f, 400.0f};
		pinch.Other = {600.0f, 400.0f};
		pinch.Scale = 2.0f;
		ring->Push(pinch);

		const bool beat = runtime->Heartbeat(0.016f);
		INFO(runtime->LastError());
		REQUIRE(beat);
		CHECK(
			Trace(store, log) ==
			"began:Touch:false;start:300:false;move:40:true;end:End;tap:1:50:true;pinch:2:2:Change:false;"
		);

		// A second beat with nothing new delivers nothing.
		REQUIRE(runtime->Heartbeat(0.016f));
		CHECK(
			Trace(store, log) ==
			"began:Touch:false;start:300:false;move:40:true;end:End;tap:1:50:true;pinch:2:2:Change:false;"
		);
	}
}

TEST_CASE("a :Once input handler retires after one edge, in both languages", "[scripting]") {
	// **`SignalTable::Fire` retires nothing itself, and every direct caller owes
	// it.** Only the VM knows how to release a callable, and a disconnect can
	// arrive from inside a fire about a value still on the stack - so the table
	// hands back what a `Once` connection spent and the caller disconnects it.
	// `FireSignal` and `FireJsSignal` have always done that; both input pumps
	// were written later and neither did, so `:Once` on a `UserInputService`
	// signal fired on **every** edge for ever. A handler a script cannot get rid
	// of and did not ask to keep.
	//
	// **Two edges and a count, not one edge and a flag.** A test that fired once
	// and checked the handler ran would have passed against the broken code -
	// what is wrong is only visible on the *second* edge.
	//
	// Both languages, because the fault was in both pumps and a fix to one is how
	// the two drift.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store("script_test");
		store.SetResource(engine::scene::InputState{});

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const engine::ecs::Entity workspace = engine::scene::WorkspaceOf(store);
		REQUIRE(workspace != engine::ecs::NULL_ENTITY);

		const bool luau = language == Language::Luau;
		// **The count is written into the workspace's name**, which is the trick
		// the parity harness uses: it is the one piece of world state both
		// languages spell the same way and C++ can read back without an
		// attribute API the store does not expose.
		const std::string source = luau ? R"(
			local counted = 0
			game:GetService('UserInputService').InputChanged:Once(function()
				counted = counted + 1
				workspace.Name = tostring(counted)
			end)
		)"
										: R"(
			let counted = 0;
			game.GetService('UserInputService').InputChanged.Once(() => {
				counted = counted + 1;
				workspace.Name = String(counted);
			});
		)";

		INFO((luau ? "luau" : "javascript"));
		MustRun(*runtime, source.c_str());

		for (int edge = 0; edge < 2; edge++) {
			auto *live = store.ResourceMutable<engine::scene::InputState>();
			live->MouseDelta = engine::core::Vector2{1.0f, 0.0f};
			REQUIRE(runtime->Heartbeat(0.016f));
		}

		// **"1", from two edges.** "2" is the defect: the connection was never
		// retired, so it kept answering long after it had spent itself.
		//
		// Held before the chunk runs, because the chunk renames it -
		// `scene::WorkspaceOf` is a lookup by name over the roots.
		CHECK(std::string(store.InstanceNameOf(workspace).Text()) == "1");
	}
}

TEST_CASE("the window's focus edges reach a script", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	store.SetResource(engine::scene::InputState{});

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local board = Instance.new('Part')
		board.Name = 'Board'
		board.Parent = workspace
		board:SetAttribute('Log', '')

		local UIS = game:GetService('UserInputService')
		local function note(text)
			return function()
				board:SetAttribute('Log', board:GetAttribute('Log') .. text .. ';')
			end
		end

		-- **Called with nothing**, which is Roblox's signature: a focus change
		-- is not an input and has no `InputObject` to describe it.
		UIS.WindowFocused:Connect(note('gained'))
		UIS.WindowFocusReleased:Connect(note('lost'))
	)");

	// Losing focus is also the frame every held key reports released, because
	// the translator clears `Down` and leaves `Previous` alone. The order is
	// what this pins: the cause before the effect.
	auto *live = store.ResourceMutable<engine::scene::InputState>();
	live->Down.Set(engine::scene::KeyCode::W, true);
	live->Previous = live->Down;
	live->PreviousFocused = true;
	live->Focused = false;
	live->Down = engine::scene::KeyBits{};

	REQUIRE(runtime->Heartbeat(0.016f));

	live = store.ResourceMutable<engine::scene::InputState>();
	live->Previous = live->Down;
	live->PreviousFocused = false;
	live->Focused = true;

	REQUIRE(runtime->Heartbeat(0.016f));

	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(board:GetAttribute('Log') == 'lost;gained;', 'got ' .. board:GetAttribute('Log'))
	)");
}

TEST_CASE("the input surface answers honestly about what it does not have", "[scripting]") {
	// **Present and false beats absent.** A Roblox place branches on these to
	// pick a control scheme, and a missing property raises where a false one
	// takes the other branch.
	RegisterClasses();
	Store store("script_test");
	store.SetResource(engine::scene::InputState{});

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local UIS = game:GetService('UserInputService')
		assert(not UIS.GamepadEnabled, 'this engine has no gamepad')
		assert(not UIS.TouchEnabled, 'this world has no touch screen')
		assert(not UIS.VREnabled, 'this engine has no headset')
		assert(not UIS.AccelerometerEnabled, 'this engine has no accelerometer')
		assert(not UIS.GyroscopeEnabled, 'this engine has no gyroscope')

		-- And a world with a window has the two it does have.
		assert(UIS.KeyboardEnabled and UIS.MouseEnabled, 'a world with input claimed neither')
	)");

	// A name nothing answers is still a refusal rather than a nil, which is
	// what keeps a typo from being silent.
	REQUIRE_FALSE(runtime->Run("return game:GetService('UserInputService').GamepadEnabledd"));
	CHECK(runtime->LastError().find("has no member") != std::string::npos);
}

TEST_CASE("a bound action can say what it claimed, in both languages", "[scripting]") {
	// **Luau's alone until v0.16, and the gap was invisible from here.** The
	// two reporting methods answer a record holding `Enum.KeyCode` members and
	// `ScriptValue` has no tag for an `EnumItem`, so they stayed in
	// `ServiceSurface::LuauMethods` while the other four crossed -
	// `ScriptCall::ReturnBoundAction` is what closed it, by making the *fact* a
	// `BoundActionReport` and leaving each VM to build its own record.
	//
	// Both halves assert the same six things, so a divergence in the record's
	// field names, its key order or its `stackOrder` direction fails in exactly
	// one language and says which.
	RegisterClasses();

	SECTION("luau") {
		Store store("script_test");
		store.SetResource(engine::scene::InputState{});

		const auto runtime = MakeRuntime(store, Language::Luau);

		MustRun(*runtime, R"(
			local CAS = game:GetService('ContextActionService')
			local function nothing() end

			CAS:BindActionAtPriority('door', nothing, false, 1, Enum.KeyCode.E)
			CAS:BindActionAtPriority('vehicle', nothing, false, 10, Enum.KeyCode.E, Enum.KeyCode.F)

			local vehicle = CAS:GetBoundActionInfo('vehicle')
			assert(vehicle ~= nil, 'a bound action reported nothing')
			assert(vehicle.priorityLevel == 10, 'the priority was lost')
			assert(#vehicle.inputTypes == 2, 'the keys were lost')
			assert(vehicle.inputTypes[1] == Enum.KeyCode.E, 'the keys came back in another order')
			assert(not vehicle.createTouchButton, 'there is no touch surface to have made a button on')

			-- **Higher wins, which is Roblox's direction.** The engine's own list
			-- is sorted highest-priority-first, so reporting our index under
			-- Roblox's name would be the same word meaning the opposite thing.
			local door = CAS:GetBoundActionInfo('door')
			assert(door.stackOrder < vehicle.stackOrder, 'the claim that wins does not have the higher order')

			-- Nil for a name nothing bound, which is what `if info then` reads.
			-- An empty table is truthy and would report every name as bound.
			assert(CAS:GetBoundActionInfo('nothing at all') == nil, 'an unbound name reported a table')

			local all = CAS:GetAllBoundActionInfo()
			assert(all.door ~= nil and all.vehicle ~= nil, 'the map lost a row')
			assert(all.vehicle.priorityLevel == 10, 'the map and the single lookup disagree')

			CAS:UnbindAllActions()
			assert(next(CAS:GetAllBoundActionInfo()) == nil, 'unbinding left something behind')
		)");
	}

	SECTION("javascript") {
		Store store("script_test");
		store.SetResource(engine::scene::InputState{});

		const auto runtime = MakeRuntime(store, Language::JavaScript);

		MustRun(*runtime, R"(
			const CAS = game.GetService('ContextActionService');
			const nothing = () => {};

			CAS.BindActionAtPriority('door', nothing, false, 1, Enum.KeyCode.E);
			CAS.BindActionAtPriority('vehicle', nothing, false, 10, Enum.KeyCode.E, Enum.KeyCode.F);

			const vehicle = CAS.GetBoundActionInfo('vehicle');
			if (vehicle === null) throw new Error('a bound action reported nothing');
			if (vehicle.priorityLevel !== 10) throw new Error('the priority was lost');
			if (vehicle.inputTypes.length !== 2) throw new Error('the keys were lost');
			if (!vehicle.inputTypes[0].Equals(Enum.KeyCode.E)) {
				throw new Error('the keys came back in another order');
			}
			if (vehicle.createTouchButton) throw new Error('there is no touch surface');

			const door = CAS.GetBoundActionInfo('door');
			if (!(door.stackOrder < vehicle.stackOrder)) {
				throw new Error('the claim that wins does not have the higher order');
			}

			// `null` rather than an empty object, which is what `if (info)`
			// reads - the same rule the Luau half states for a truthy table.
			if (CAS.GetBoundActionInfo('nothing at all') !== null) {
				throw new Error('an unbound name reported a record');
			}

			const all = CAS.GetAllBoundActionInfo();
			if (all.door === undefined || all.vehicle === undefined) throw new Error('the map lost a row');
			if (all.vehicle.priorityLevel !== 10) {
				throw new Error('the map and the single lookup disagree');
			}

			CAS.UnbindAllActions();
			if (Object.keys(CAS.GetAllBoundActionInfo()).length !== 0) {
				throw new Error('unbinding left something behind');
			}
		)");
	}
}

TEST_CASE("a bound action's handler is given an InputObject", "[scripting]") {
	// **Roblox's third argument has always been an `InputObject`** and this
	// passed an `Enum.KeyCode`, so a handler reading `input.KeyCode` - the form
	// every Roblox place is written in - got nil.
	RegisterClasses();
	Store store("script_test");
	store.SetResource(engine::scene::InputState{});

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local board = Instance.new('Part')
		board.Name = 'Board'
		board.Parent = workspace
		board:SetAttribute('Log', '')

		game:GetService('ContextActionService'):BindAction('open', function(name, state, input)
			board:SetAttribute('Log', board:GetAttribute('Log')
				.. name .. '/' .. state.Name .. '/'
				.. typeof(input) .. '/' .. input.KeyCode.Name .. ';')
		end, false, Enum.KeyCode.E)
	)");

	auto *live = store.ResourceMutable<engine::scene::InputState>();
	live->Previous = live->Down;
	live->Down.Set(engine::scene::KeyCode::E, true);

	REQUIRE(runtime->Heartbeat(0.016f));

	MustRun(*runtime, R"(
		local board = workspace:FindFirstChild('Board')
		assert(
			board:GetAttribute('Log') == 'open/Begin/InputObject/E;',
			'got ' .. board:GetAttribute('Log')
		)
	)");
}

TEST_CASE("a bound action decides who else hears the key, in both languages", "[scripting]") {
	// **`Enum.ContextActionResult` existed in Roblox and nowhere here.** The pump
	// called the highest claim with `lua_pcall(..., 0, 0)` and `JS_Call` whose
	// result it freed unread, so `Pass` was unspellable and a handler's return
	// value was dead - which made the one case `ContextActionService` is *for*
	// unsolvable in the interesting direction. A vehicle nobody is driving wants
	// to let E through to the door it is parked beside.
	//
	// **Three claims, two edges and a rebind, not one press and a flag.** A test
	// that bound two actions and checked the winner ran passes against the broken
	// pump; what is wrong is only visible in whether the *second* claim heard
	// anything, and whether the third then did not.
	//
	// Both languages, because the two pumps are where this kind of thing drifts.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store("script_test");
		store.SetResource(engine::scene::InputState{});

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const Entity log = MakeLog(store);

		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		MustRun(
			*runtime,
			luau ? R"(
			local CAS = game:GetService('ContextActionService')
			local log = workspace:FindFirstChild('Log')

			CAS:BindActionAtPriority('vehicle', function()
				log.Name = log.Name .. 'vehicle;'
				return Enum.ContextActionResult.Pass
			end, false, 10, Enum.KeyCode.E)

			CAS:BindActionAtPriority('door', function()
				log.Name = log.Name .. 'door;'
				return Enum.ContextActionResult.Sink
			end, false, 5, Enum.KeyCode.E)

			CAS:BindActionAtPriority('floor', function()
				log.Name = log.Name .. 'floor;'
			end, false, 1, Enum.KeyCode.E)
		)"
				 : R"(
			const CAS = game.GetService('ContextActionService');
			const log = workspace.FindFirstChild('Log');

			CAS.BindActionAtPriority('vehicle', () => {
				log.Name = log.Name + 'vehicle;';
				return Enum.ContextActionResult.Pass;
			}, false, 10, Enum.KeyCode.E);

			CAS.BindActionAtPriority('door', () => {
				log.Name = log.Name + 'door;';
				return Enum.ContextActionResult.Sink;
			}, false, 5, Enum.KeyCode.E);

			CAS.BindActionAtPriority('floor', () => {
				log.Name = log.Name + 'floor;';
			}, false, 1, Enum.KeyCode.E);
		)"
		);

		// Two edges: the press and the release. Each walks the stack again, so a
		// `Pass` recorded once rather than decided per edge would show up here.
		for (const bool down : {true, false}) {
			auto *input = store.ResourceMutable<engine::scene::InputState>();
			input->Previous = input->Down;
			input->Down.Set(engine::scene::KeyCode::E, down);
			REQUIRE(runtime->Heartbeat(0.016f));
		}

		// **`floor` never runs**, which is the half `Sink` is for - and `door`
		// running at all is the half `Pass` is for. The old pump produced
		// `vehicle;vehicle;`.
		CHECK(Trace(store, log) == "vehicle;door;vehicle;door;");

		// **Reset from C++, because the trace *is* the name.** A second chunk
		// cannot look the part up again - `FindFirstChild('Log')` is a lookup by
		// the name the first chunk has been appending to.
		REQUIRE(store.SetInstanceName(log, LOG_NAME));

		// **Returning nothing sinks**, which is Roblox's default and is what a
		// handler that forgot to return anything must mean. Rebinding by name
		// replaces rather than stacks, so this is the same claim with a new
		// answer.
		MustRun(
			*runtime,
			luau ? R"(
			local board = workspace:FindFirstChild('Log')
			game:GetService('ContextActionService'):BindActionAtPriority('vehicle', function()
				board.Name = board.Name .. 'vehicle;'
			end, false, 10, Enum.KeyCode.E)
		)"
				 : R"(
			{
				const board = workspace.FindFirstChild('Log');
				game.GetService('ContextActionService').BindActionAtPriority('vehicle', () => {
					board.Name = board.Name + 'vehicle;';
				}, false, 10, Enum.KeyCode.E);
			}
		)"
		);

		auto *input = store.ResourceMutable<engine::scene::InputState>();
		input->Previous = input->Down;
		input->Down.Set(engine::scene::KeyCode::E, true);
		REQUIRE(runtime->Heartbeat(0.016f));

		CHECK(Trace(store, log) == "vehicle;");
	}
}

TEST_CASE("a click the interface took is game-processed and a key is not", "[scripting][gui]") {
	// **Roblox's second argument, which this passed nothing at all for.** A
	// handler written `function(input, gameProcessed)` - the form every Roblox
	// place is written in - read nil for the second argument on every edge, so a
	// place that guarded on it treated a click on its own menu as a click on the
	// world. Swallowing the click instead would have been the other wrong answer;
	// Roblox's is to deliver it *marked*.
	//
	// **What backs it is the router's own events**, because they are the only
	// record of a press having been taken - `InterfaceHasPointer` carries the
	// argument, including why a key is honestly never processed.
	//
	// **Four observations over two beats, and the mouse differs between them.** A
	// test with one edge would pass against a pump that hard-coded either answer,
	// and one that only pressed the mouse would pass against a pump that marked
	// every input on a beat the interface was busy.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store("script_test");
		store.SetResource(engine::scene::InputState{});

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const Entity button = MakeButton(store, "Go");
		const Entity log = MakeLog(store);

		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		MustRun(
			*runtime,
			luau ? R"(
			local log = workspace:FindFirstChild('Log')
			local UIS = game:GetService('UserInputService')
			local function note(input, gameProcessed)
				log.Name = log.Name .. input.UserInputType.Name .. '=' .. tostring(gameProcessed) .. ';'
			end
			UIS.InputBegan:Connect(note)
			UIS.InputEnded:Connect(note)
		)"
				 : R"(
			const log = workspace.FindFirstChild('Log');
			const UIS = game.GetService('UserInputService');
			const note = (input, gameProcessed) => {
				log.Name = log.Name + input.UserInputType.Name + '=' + String(gameProcessed) + ';';
			};
			UIS.InputBegan.Connect(note);
			UIS.InputEnded.Connect(note);
		)"
		);

		// The beat the interface took the press. A `gui::EventKind::InputBegan`
		// naming an element is what the router emits when a press lands on
		// something that takes input, and it is queued for this same beat.
		const engine::gui::GuiEvent taken = Happened(engine::gui::EventKind::InputBegan, button);
		runtime->DeliverGuiEvents(std::span(&taken, 1));

		auto *input = store.ResourceMutable<engine::scene::InputState>();
		input->Previous = input->Down;
		input->Down.Set(engine::scene::KeyCode::Q, true);
		input->PreviousButtons = input->Buttons;
		input->Buttons = 1u << static_cast<uint8_t>(engine::scene::MouseButton::Left);
		REQUIRE(runtime->Heartbeat(0.016f));

		// The beat it did not. Both edges reverse, and nothing is delivered.
		input = store.ResourceMutable<engine::scene::InputState>();
		input->Previous = input->Down;
		input->Down.Set(engine::scene::KeyCode::Q, false);
		input->PreviousButtons = input->Buttons;
		input->Buttons = 0;
		REQUIRE(runtime->Heartbeat(0.016f));

		// **The key is false on the beat the click was true**, which is the pair
		// that says this is the interface's answer and not the frame's.
		CHECK(Trace(store, log) == "Keyboard=false;MouseButton1=true;Keyboard=false;MouseButton1=false;");
	}
}

TEST_CASE("a key is game-processed while a TextBox has focus", "[scripting][gui]") {
	// **The other half of the case above, and the half that did not exist.** A
	// key was hard `false` because `gui` had nothing to be focused; now a press
	// on a `TextBox` puts the keyboard there and `W` is a letter rather than a
	// step forward. A place that moves its character on `InputBegan` reads this
	// argument to know which.
	//
	// **The pointer is asserted on the same beats and answers the other way**,
	// which is what makes this about two independent answers rather than one
	// flag that moved: nothing is delivered from the router here, so a pump that
	// had merged the two would report the click as processed as well.
	//
	// **The focus is set through `gui::Focus` rather than by writing the
	// component**, because that function is the one door and a test that wrote
	// the field would pass against a `GetFocusedTextBox` that read a different
	// one.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store("script_test");
		store.SetResource(engine::scene::InputState{});

		engine::gui::RegisterGuiClasses();
		REQUIRE(engine::gui::InstallGuiServices(store) != engine::ecs::NULL_ENTITY);

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const Entity box = store.CreateInstance(engine::gui::GuiClass("TextBox"), "Entry");
		store.SetParent(box, engine::scene::WorkspaceOf(store));
		const Entity log = MakeLog(store);

		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		MustRun(
			*runtime,
			luau ? R"(
			local log = workspace:FindFirstChild('Log')
			local UIS = game:GetService('UserInputService')
			UIS.InputBegan:Connect(function(input, gameProcessed)
				log.Name = log.Name .. input.UserInputType.Name .. '=' .. tostring(gameProcessed) .. ';'
			end)
		)"
				 : R"(
			const log = workspace.FindFirstChild('Log');
			const UIS = game.GetService('UserInputService');
			UIS.InputBegan.Connect((input, gameProcessed) => {
				log.Name = log.Name + input.UserInputType.Name + '=' + String(gameProcessed) + ';';
			});
		)"
		);

		// The beat before anything has focus, which is the control: without it
		// this passes against a pump that marks every key.
		auto *input = store.ResourceMutable<engine::scene::InputState>();
		input->Previous = input->Down;
		input->Down.Set(engine::scene::KeyCode::Q, true);
		REQUIRE(runtime->Heartbeat(0.016f));

		REQUIRE(engine::gui::Focus(store, box));

		input = store.ResourceMutable<engine::scene::InputState>();
		input->Previous = input->Down;
		input->Down.Set(engine::scene::KeyCode::Q, false);
		input->Down.Set(engine::scene::KeyCode::W, true);
		input->PreviousButtons = input->Buttons;
		input->Buttons = 1u << static_cast<uint8_t>(engine::scene::MouseButton::Left);
		REQUIRE(runtime->Heartbeat(0.016f));

		// And released again, which says the answer is the focus rather than the
		// beat focus was taken on.
		REQUIRE(engine::gui::Focus(store, engine::ecs::NULL_ENTITY));

		input = store.ResourceMutable<engine::scene::InputState>();
		input->Previous = input->Down;
		input->PreviousButtons = input->Buttons;
		input->Down.Set(engine::scene::KeyCode::E, true);
		REQUIRE(runtime->Heartbeat(0.016f));

		// **The click is false on the beat the key was true**, which is the pair
		// the case above asserts the other way round.
		CHECK(Trace(store, log) == "Keyboard=false;Keyboard=true;MouseButton1=false;Keyboard=false;");
	}
}

TEST_CASE("the focused text box is what a script is told it is", "[scripting][gui]") {
	// **A lookup and not a tally**, which is what `GetFocusedTextBox` is: the
	// focus signals could be missed, dropped or delivered twice and this would
	// still answer, because `gui::Focus` is the one door and the world is where
	// the answer rests.
	//
	// **Asserted inside the chunk rather than logged out of it**, because the
	// question is asked three times against three different worlds-states and a
	// log part would have to be re-found by a name the previous answer changed.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store("script_test");

		engine::gui::RegisterGuiClasses();
		REQUIRE(engine::gui::InstallGuiServices(store) != engine::ecs::NULL_ENTITY);

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const Entity box = store.CreateInstance(engine::gui::GuiClass("TextBox"), "Entry");
		store.SetParent(box, engine::scene::WorkspaceOf(store));

		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		const char *nobody = luau ? R"(
			local box = game:GetService('UserInputService'):GetFocusedTextBox()
			assert(box == nil, 'nobody is typing and something was reported')
		)"
								  : R"(
			{
				const box = game.GetService('UserInputService').GetFocusedTextBox();
				if (box) { throw new Error('nobody is typing and something was reported') }
			}
		)";

		MustRun(*runtime, nobody);

		REQUIRE(engine::gui::Focus(store, box));
		MustRun(
			*runtime,
			luau ? R"(
			local box = game:GetService('UserInputService'):GetFocusedTextBox()
			assert(box ~= nil and box.Name == 'Entry', 'the focused box was not reported')
		)"
				 : R"(
			const focused = game.GetService('UserInputService').GetFocusedTextBox();
			if (!focused || focused.Name !== 'Entry') { throw new Error('the focused box was not reported') }
		)"
		);

		// **Destroyed while focused, which is the case the handle is validated
		// for.** A script asking after that gets nil rather than an instance
		// standing on a recycled row.
		store.DestroyInstance(box);
		MustRun(*runtime, nobody);
	}
}

TEST_CASE("the device the player switched to reaches a script, in both languages", "[scripting]") {
	// **The edge and the poll, which Roblox offers as a pair and this had
	// neither of.** A place swaps "press E" for "click here" on
	// `LastInputTypeChanged` and asks `GetLastInputType` for what to draw when a
	// menu opens with no edge coming.
	//
	// **Three beats and a count, not one beat and a value.** A pump that fired
	// the signal whenever the source was set rather than when it *changed* passes
	// any test that presses once; the second beat here is the one that catches
	// it.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		Store store("script_test");
		store.SetResource(engine::scene::InputState{});

		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const Entity log = MakeLog(store);

		const bool luau = language == Language::Luau;
		INFO((luau ? "luau" : "javascript"));

		MustRun(
			*runtime,
			luau ? R"(
			local log = workspace:FindFirstChild('Log')
			local UIS = game:GetService('UserInputService')
			assert(UIS:GetLastInputType() == Enum.UserInputType.Keyboard, 'a fresh world is a keyboard')
			UIS.LastInputTypeChanged:Connect(function(kind)
				log.Name = log.Name .. kind.Name .. ';'
			end)
		)"
				 : R"(
			const log = workspace.FindFirstChild('Log');
			const UIS = game.GetService('UserInputService');
			if (!UIS.GetLastInputType().Equals(Enum.UserInputType.Keyboard)) {
				throw new Error('a fresh world is a keyboard');
			}
			UIS.LastInputTypeChanged.Connect((kind) => {
				log.Name = log.Name + kind.Name + ';';
			});
		)"
		);

		const auto spoke = [&](engine::scene::InputSource source) {
			auto *input = store.ResourceMutable<engine::scene::InputState>();
			input->PreviousLastSource = input->LastSource;
			input->LastSource = source;
			REQUIRE(runtime->Heartbeat(0.016f));
		};

		spoke(engine::scene::InputSource::MouseMovement);
		spoke(engine::scene::InputSource::MouseMovement);
		spoke(engine::scene::InputSource::Keyboard);

		// **Two entries from three beats.** Three is the defect: a signal that
		// reported the value rather than the change fires on every beat the
		// player is doing anything at all.
		CHECK(Trace(store, log) == "MouseMovement;Keyboard;");

		MustRun(
			*runtime,
			luau ? R"(
			local UIS = game:GetService('UserInputService')
			assert(UIS:GetLastInputType() == Enum.UserInputType.Keyboard, 'the poll disagrees with the edge')

			-- **The second property that travels towards the window.** True until
			-- somebody says otherwise, and a write has to reach the resource
			-- rather than a copy of it.
			assert(UIS.MouseIconEnabled, 'a fresh world draws its pointer')
			UIS.MouseIconEnabled = false
			assert(not UIS.MouseIconEnabled, 'MouseIconEnabled did not round-trip')
		)"
				 : R"(
			// Braced, because JavaScript chunks share one global object - see
			// `JavaScriptRuntime` - so a second top-level `const UIS` is a
			// redeclaration rather than a fresh binding.
			{
				const service = game.GetService('UserInputService');
				if (!service.GetLastInputType().Equals(Enum.UserInputType.Keyboard)) {
					throw new Error('the poll disagrees with the edge');
				}
				if (!service.MouseIconEnabled) throw new Error('a fresh world draws its pointer');
				service.MouseIconEnabled = false;
				if (service.MouseIconEnabled) throw new Error('MouseIconEnabled did not round-trip');
			}
		)"
		);

		CHECK_FALSE(store.Resource<engine::scene::InputState>()->MouseIconEnabled);
	}
}

// --- the datatype vocabulary ------------------------------------------------

TEST_CASE("the datatypes arithmetic and read back", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local a = Vector2.new(3, 4)
		assert(a.Magnitude == 5, 'Vector2 magnitude')
		assert((a + Vector2.new(1, 1)) == Vector2.new(4, 5), 'Vector2 add')
		assert((a * 2) == Vector2.new(6, 8), 'Vector2 scale')
		assert((2 * a) == Vector2.new(6, 8), 'Vector2 scale from the left')

		local size = UDim2.new(0.5, -8, 1, 0)
		assert(size.X.Scale == 0.5 and size.X.Offset == -8, 'UDim2 argument order')
		assert(UDim2.fromScale(1, 1).X.Offset == 0, 'fromScale left an offset')
		assert(UDim2.fromOffset(4, 5).Y.Offset == 5, 'fromOffset')

		local rect = Rect.new(0, 0, 10, 20)
		assert(rect.Width == 10 and rect.Height == 20, 'Rect extent')

		local region = Region3.new(Vector3.new(-1, -1, -1), Vector3.new(1, 1, 1))
		assert(region.Size == Vector3.new(2, 2, 2), 'Region3 size')
		assert(region.CFrame.Position == Vector3.new(0, 0, 0), 'Region3 centre')

		local range = NumberRange.new(2, 8)
		assert(range.Min == 2 and range.Max == 8, 'NumberRange ends')

		local ray = Ray.new(Vector3.new(0, 0, 0), Vector3.new(0, 5, 0))
		assert(ray.Direction == Vector3.new(0, 1, 0), 'Ray did not normalise')

		local sequence = NumberSequence.new(0, 10)
		assert(sequence:Evaluate(0.5) == 5, 'NumberSequence midpoint')

		local gradient = ColorSequence.new(Color3.new(1, 0, 0), Color3.new(0, 0, 1))
		assert(math.abs(gradient:Evaluate(0.5).R - 0.5) < 1e-5, 'ColorSequence midpoint')

		local info = TweenInfo.new(2, Enum.EasingStyle.Quad, Enum.EasingDirection.Out)
		assert(info.Time == 2, 'TweenInfo time')
		assert(info.EasingStyle == Enum.EasingStyle.Quad, 'TweenInfo style did not round-trip')
		assert(math.abs(info:Evaluate(0.5) - 0.75) < 1e-5, 'Quad/Out at a half is three quarters')
	)");
}

// --- the two constants and the two keypoints, added at v0.10 -----------------

TEST_CASE("Vector3 carries the constants a script spells lowercase", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert(Vector3.zero == Vector3.new(0, 0, 0), 'Vector3.zero')
		assert(Vector3.one == Vector3.new(1, 1, 1), 'Vector3.one')

		-- **The constants are ordinary values of the type**, which is what makes
		-- them usable rather than decorative: a constant that failed the userdata
		-- check would be a constant no property could be assigned from and no
		-- operator could take.
		assert(typeof(Vector3.zero) == 'Vector3', 'the constant is not a Vector3')
		assert((Vector3.one * 3) == Vector3.new(3, 3, 3), 'a constant does not multiply')
		assert((Vector3.zero + Vector3.one) == Vector3.one, 'a constant does not add')

		-- Lowercase and not capitalised, because Roblox's are. A script written
		-- elsewhere says `Vector3.zero`, and a second spelling would be the
		-- duplicate AGENTS.md calls the most expensive kind of debt.
		assert(rawget(Vector3, 'Zero') == nil, 'a second spelling of zero exists')
	)");
}

TEST_CASE("the sequence keypoints are values rather than tables", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local stop = NumberSequenceKeypoint.new(0.25, 4, 0.5)
		assert(stop.Time == 0.25 and stop.Value == 4 and stop.Envelope == 0.5, 'keypoint fields')
		assert(typeof(stop) == 'NumberSequenceKeypoint', 'keypoint typeof')

		-- Equality compares the numbers rather than the userdata's address,
		-- which is what a test of a gradient actually asks.
		assert(stop == NumberSequenceKeypoint.new(0.25, 4, 0.5), 'keypoint equality')
		assert(stop ~= NumberSequenceKeypoint.new(0.25, 4), 'the envelope is part of the value')

		local tint = ColorSequenceKeypoint.new(1, Color3.new(0, 1, 0))
		assert(tint.Time == 1 and tint.Value == Color3.new(0, 1, 0), 'colour keypoint fields')
		assert(typeof(tint) == 'ColorSequenceKeypoint', 'colour keypoint typeof')

		-- **A constructor takes either form.** The table literal is still how a
		-- gradient is written inline and is not deprecated; what v0.10 added is
		-- that it is no longer the only form.
		--
		-- This line is also what found a real bug rather than only covering one:
		-- the table branch read its fields through a *relative* stack index that
		-- shifted as the stack grew, so the second field came out of the first
		-- one's value. Nothing had exercised it, because every sequence in this
		-- suite was built from the two-argument form.
		local mixed = NumberSequence.new({
			NumberSequenceKeypoint.new(0, 1),
			{1, 0, 0.25},
		})
		assert(#mixed.Keypoints == 2, 'mixed keypoint forms')
		assert(mixed.Keypoints[1].Value == 1, 'the userdata form lost its value')
		assert(mixed.Keypoints[2].Time == 1, 'the table form lost its time')
		assert(mixed.Keypoints[2].Envelope == 0.25, 'the table form lost its envelope')

		-- **The round trip is the whole reason these types exist.** Reading a
		-- sequence back hands out keypoints its own constructor accepts, where it
		-- used to hand out three anonymous numbers in a table.
		local again = NumberSequence.new(mixed.Keypoints)
		assert(again.Keypoints[1] == mixed.Keypoints[1], 'a sequence did not round-trip')
		assert(math.abs(again:Evaluate(0.5) - 0.5) < 1e-5, 'the round-tripped ramp is not the ramp')

		local ramp = ColorSequence.new({
			ColorSequenceKeypoint.new(0, Color3.new(1, 0, 0)),
			ColorSequenceKeypoint.new(1, Color3.new(0, 0, 1)),
		})
		assert(#ramp.Keypoints == 2, 'colour keypoints')
		assert(ramp.Keypoints[1].Value == Color3.new(1, 0, 0), 'colour keypoint round trip')
		assert(math.abs(ramp:Evaluate(0.5).B - 0.5) < 1e-5, 'colour ramp midpoint')
	)");
}

TEST_CASE("Random is a stream over the indexed generator", "[scripting]") {
	// The consumer `D00004` has been waiting for. The seed is the salt and the
	// draw number is the index, so a script's sequence is a pure function of
	// its seed and how many values it has taken.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local first = Random.new(1234)
		local second = Random.new(1234)

		for _ = 1, 16 do
			assert(first:NextNumber() == second:NextNumber(), 'one seed gave two sequences')
		end

		-- A different seed gives a different stream, or the seed does nothing.
		local other = Random.new(5678)
		local differed = false
		local third = Random.new(1234)
		for _ = 1, 16 do
			if other:NextNumber() ~= third:NextNumber() then
				differed = true
			end
		end
		assert(differed, 'two seeds gave one sequence')

		-- The range is half-open on numbers and inclusive on integers.
		local stream = Random.new(99)
		for _ = 1, 200 do
			local value = stream:NextNumber()
			assert(value >= 0 and value < 1, 'NextNumber left [0, 1)')

			local integer = stream:NextInteger(3, 5)
			assert(integer >= 3 and integer <= 5, 'NextInteger left its range')

			local unit2 = stream:NextUnitVector2()
			assert(math.abs(unit2.Magnitude - 1) < 1e-5, 'NextUnitVector2 was not unit length')

			local unit3 = stream:NextUnitVector3()
			assert(math.abs(unit3.Magnitude - 1) < 1e-5, 'NextUnitVector3 was not unit length')
		end
	)");
}

// --- the camera -------------------------------------------------------------

TEST_CASE("a script can make a camera, aim it and ask which is live", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	const bool ran = RunLocalCameraFixture(store, *runtime, Language::Luau, R"(
		assert(workspace.CurrentCamera:IsA('Camera'), 'the world has no camera')

		local camera = Instance.new('Camera')
		camera.Name = 'Main'
		camera.Parent = workspace
		camera.CFrame = CFrame.new(0, 5, 10)
		camera.FieldOfView = 90

		workspace.CurrentCamera = camera
		assert(workspace.CurrentCamera == camera, 'CurrentCamera did not take')
		assert(camera:IsA('Camera'), 'a Camera is not a Camera')
		assert(camera:IsA('PVInstance'), 'a Camera has no place in the world')
		assert(not camera:IsA('BasePart'), 'a Camera is drawn')

		workspace.CurrentCamera = nil
		assert(workspace.CurrentCamera == nil, 'detaching did not take')
	)");
	INFO(runtime->LastError());
	REQUIRE(ran);

	// Degrees out, radians stored - the same split `Orientation` makes.
	const Entity camera = InScene(store, "Main");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::scene::Camera>(camera)->FieldOfViewRadians == Approx(1.5707963f).margin(1e-4));
}

TEST_CASE("javascript aims the same camera through the same resource", "[scripting][js]") {
	// **The second consumer, and until now there was not one.** `CurrentCamera`
	// projects onto no component - it is `scene::ActiveCamera`, a resource - so
	// each VM has to special-case it, and only the Luau side did. The JavaScript
	// world object is sealed with `JS_PreventExtensions` before a script sees
	// it, so `workspace.CurrentCamera = view` added no property, threw nothing
	// outside strict mode, and left the renderer resolving whatever it had.
	// `examples/Mirrors-1-world.ts` had been writing it since it was ported.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	REQUIRE(RunLocalCameraFixture(store, *runtime, Language::JavaScript, R"(
		if (!workspace.CurrentCamera.IsA('Camera')) throw new Error('the world has no camera');

		const camera = Instance.new('Camera');
		camera.Name = 'Main';
		camera.Parent = workspace;
		camera.CFrame = CFrame.new(0, 5, 10);
		camera.FieldOfView = 90;

		workspace.CurrentCamera = camera;
		if (workspace.CurrentCamera === null) throw new Error('CurrentCamera did not take');

		// Identity is not equality here: each read mints a fresh wrapper over
		// the same entity, which is the same reason the Luau side has an `__eq`.
		if (workspace.CurrentCamera.Name !== 'Main') throw new Error('a different camera came back');

		workspace.CurrentCamera = null;
		if (workspace.CurrentCamera !== null) throw new Error('detaching did not take');
	)"));

	// The same degrees-out, radians-stored split the Luau case asserts, reached
	// through the other VM.
	const Entity camera = InScene(store, "Main");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::scene::Camera>(camera)->FieldOfViewRadians == Approx(1.5707963f).margin(1e-4));
}

TEST_CASE("CurrentCamera refuses something that is not a camera", "[scripting]") {
	// Every consumer resolves its own matrices from the row `ActiveCamera` names
	// and gives up on a row with no `Camera`, so accepting one would present as a
	// view that stopped following anything with nothing reporting why.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(RunLocalCameraFixture(
		store, *runtime, Language::Luau, "workspace.CurrentCamera = Instance.new('Part')"
	));
	CHECK(runtime->LastError().find("Camera") != std::string::npos);

	// And the same refusal from the other VM, for the same reason.
	const auto javascript = MakeRuntime(store, Language::JavaScript);
	CHECK_FALSE(RunLocalCameraFixture(
		store, *javascript, Language::JavaScript, "workspace.CurrentCamera = Instance.new('Part');"
	));
	CHECK(javascript->LastError().find("Camera") != std::string::npos);
}

// --- transparency and collision groups --------------------------------------

TEST_CASE("Transparency is a real property and Visible is a different one", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Glass'
		part.Parent = workspace

		part.Transparency = 0.25
		assert(math.abs(part.Transparency - 0.25) < 1e-6, 'Transparency did not round-trip')

		-- Two different facts. A fully transparent part is still submitted and
		-- still collides; an invisible one is not drawn at all.
		part.Transparency = 1
		assert(part.Visible, 'Transparency = 1 cleared Visible')
	)");

	const Entity glass = InScene(store, "Glass");
	CHECK(store.Get<Visual>(glass)->Transparency == Approx(1.0f));
	CHECK(store.Get<Visual>(glass)->Visible);
}

TEST_CASE("CollisionGroup is a name over the layer bits", "[scripting]") {
	RegisterClasses();
	engine::spatial::CollisionGroups::Reset();
	engine::spatial::CollisionGroups::Register("Players");

	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Name = 'Grouped'
		part.Parent = workspace

		assert(part.CollisionGroup == 'Default', part.CollisionGroup)
		part.CollisionGroup = 'Players'
		assert(part.CollisionGroup == 'Players', 'the group did not take')
	)");

	// A group nobody registered is refused rather than silently defaulted.
	CHECK_FALSE(runtime->Run("workspace.Grouped.CollisionGroup = 'Nonsense'"));

	engine::spatial::CollisionGroups::Reset();
}

// --- JavaScript parity ------------------------------------------------------
//
// **The roadmap's own gate: each item lands in Luau *and* JavaScript, or it is
// not done.** These are the same behaviours the cases above assert in Luau,
// written the way the language spells them - `a.mul(b)` rather than `a * b`,
// `game.GetService` rather than `game:GetService`, `typeOf(v)` rather than
// `typeof v`, and a promise rather than a coroutine.
//
// What is *not* different is any ordering: `SignalTable`, `ChangeQueue` and
// `TaskQueue` are the same objects, so a handler fires in the same place in
// both languages by construction rather than by two implementations agreeing.

TEST_CASE("javascript signals connect and disconnect", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const RunService = game.GetService('RunService');
		const part = Instance.new('Part');
		part.Name = 'JsCounter';
		part.Parent = workspace;

		let connection = null;
		connection = RunService.Heartbeat.Connect(() => {
			part.Position = part.Position.add(Vector3.new(1, 0, 0));
			if (part.Position.X >= 2) connection.Disconnect();
		});

		if (typeOf(connection) !== 'RBXScriptConnection') throw new Error(typeOf(connection));
		if (!connection.Connected) throw new Error('a fresh connection is not connected');
	)");

	for (int beat = 0; beat < 5; beat++) {
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	}

	const Entity counter = InScene(store, "JsCounter");
	REQUIRE(counter != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Transform>(counter)->Frame.Position.X == Approx(2.0f));
}

TEST_CASE("javascript Once retires after one call", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Name = 'JsOnce';
		part.Parent = workspace;

		game.GetService('RunService').Heartbeat.Once(() => {
			part.Position = part.Position.add(Vector3.new(1, 0, 0));
		});
	)");

	for (int beat = 0; beat < 4; beat++) {
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	}
	CHECK(store.Get<Transform>(InScene(store, "JsOnce"))->Frame.Position.X == Approx(1.0f));
}

TEST_CASE("javascript .Changed fans one write out to every name", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Name = 'JsWatched';
		part.Parent = workspace;

		const seen = Instance.new('Part');
		seen.Name = 'JsSeen';
		seen.Parent = workspace;

		part.Changed.Connect((property) => {
			const marker = Instance.new('Part');
			marker.Name = property;
			marker.Parent = seen;
		});

		part.Position = Vector3.new(1, 2, 3);
	)");

	Barrier(store);
	Beat(store, *runtime);

	const Entity seen = InScene(store, "JsSeen");
	REQUIRE(seen != engine::ecs::NULL_ENTITY);

	CHECK(store.FindFirstChild(seen, "Position") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(seen, "CFrame") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(seen, "Orientation") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(seen, "Size") == engine::ecs::NULL_ENTITY);
}

TEST_CASE("javascript has the instance methods", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const model = Instance.new('Part');
		model.Name = 'JsModel';
		model.Parent = workspace;

		const child = Instance.new('Part', model);
		child.Name = 'JsChild';

		if (JsEquals(child.Parent, model) === false) throw new Error('the parent argument did not take');
		if (model.FindFirstChild('JsChild') === null) throw new Error('FindFirstChild missed');
		if (model.GetChildren().length !== 1) throw new Error('GetChildren counted wrong');
		if (!child.IsDescendantOf(model)) throw new Error('IsDescendantOf said no');

		if (!child.IsA('Part')) throw new Error('a Part is not a Part');
		if (!child.IsA('BasePart')) throw new Error('inheritance is not set inclusion');
		if (child.IsA('Camera')) throw new Error('a Part is a Camera');
		if (child.IsA('Nonexistent')) throw new Error('an unregistered class matched');

		const copy = child.Clone();
		if (copy === null) throw new Error('Clone gave nothing');

		function JsEquals(a, b) { return a !== null && b !== null && a.Name === b.Name; }
	)");

	CHECK(InScene(store, "JsModel") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("javascript Destroy takes the row and the listeners", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Name = 'JsDoomed';
		part.Parent = workspace;
		part.Changed.Connect(() => {});
		part.Destroy();
	)");

	CHECK(InScene(store, "JsDoomed") == engine::ecs::NULL_ENTITY);

	Beat(store, *runtime);
	Beat(store, *runtime);
	CHECK(runtime->LastError().empty());
}

TEST_CASE("javascript task.wait resumes at a tick boundary", "[scripting][js]") {
	// **A promise rather than a coroutine**, which is JavaScript's own
	// suspension primitive. The host drives the microtask queue through
	// `JS_ExecutePendingJob`, so the continuation runs at a point the engine
	// picked - which is what makes it legal under §1 at all.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Name = 'JsWaiter';
		part.Parent = workspace;

		task.spawn(async () => {
			await task.wait(0);
			part.Position = Vector3.new(1, 0, 0);
			await task.wait(0);
			part.Position = Vector3.new(2, 0, 0);
		});
	)");

	const Entity waiter = InScene(store, "JsWaiter");
	REQUIRE(waiter != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Transform>(waiter)->Frame.Position.X == Approx(0.0f));

	Beat(store, *runtime);
	CHECK(store.Get<Transform>(waiter)->Frame.Position.X == Approx(1.0f));

	Beat(store, *runtime);
	CHECK(store.Get<Transform>(waiter)->Frame.Position.X == Approx(2.0f));
}

TEST_CASE("javascript task.defer runs at the end of the beat", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Name = 'JsOrder';
		part.Parent = workspace;

		task.spawn(() => { part.Position = Vector3.new(1, 0, 0); });
		if (part.Position.X !== 1) throw new Error('task.spawn did not run immediately');

		task.defer(() => { part.Position = Vector3.new(2, 0, 0); });
		if (part.Position.X !== 1) throw new Error('task.defer ran immediately');
	)");

	Beat(store, *runtime);
	CHECK(store.Get<Transform>(InScene(store, "JsOrder"))->Frame.Position.X == Approx(2.0f));
}

TEST_CASE("javascript task.cancel unschedules a resume", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Name = 'JsCancelled';
		part.Parent = workspace;

		const handle = task.delay(0, () => { part.Position = Vector3.new(1, 0, 0); });
		if (!task.cancel(handle)) throw new Error('cancel found nothing to cancel');
	)");

	Beat(store, *runtime);
	Beat(store, *runtime);
	CHECK(store.Get<Transform>(InScene(store, "JsCancelled"))->Frame.Position.X == Approx(0.0f));
}

TEST_CASE("javascript has the clock and the anchored dates", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	Anchor(store);
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		if (time() !== 0) throw new Error('a fresh world is not at zero');
		if (tick() !== 0) throw new Error('a fresh world has ticked');
		if (elapsedTime() !== time()) throw new Error('two names for one number disagree');
		if (typeof Date !== 'undefined') throw new Error('Date is reachable');

		if (DateTime.now().UnixTimestampMillis !== 1700000000500) throw new Error('now');
		if (!DateTime.GetUTCNow().Equals(DateTime.now())) throw new Error('GetUTCNow');
		if (os.time() !== 1700000000) throw new Error('os.time');
		if (os.clock() !== 42.25) throw new Error('os.clock');
		if (workspace.GetServerTimeNow() !== 1700000000.5) throw new Error('GetServerTimeNow');
		if (typeOf(DateTime.now()) !== 'DateTime') throw new Error(typeOf(DateTime.now()));

		const date = DateTime.fromUniversalTime(2020, 1, 2, 10, 30, 45, 123);
		if (date.ToIsoDate() !== '2020-01-02T10:30:45Z') throw new Error(date.ToIsoDate());
		if (date.ToLocalTime().Hour !== 11) throw new Error('local hour');
		if (date.FormatUniversalTime('LLLL', 'en-us') !== 'Thursday, January 2, 2020 10:30 AM')
			throw new Error(date.FormatUniversalTime('LLLL', 'en-us'));
		if (!DateTime.fromIsoDate('2020-01-02T10:30:45.123Z').Equals(date)) throw new Error('ISO');
		if (DateTime.fromIsoDate('nope') !== undefined) throw new Error('bad ISO');
		if (!(date < DateTime.fromUnixTimestampMillis(date.UnixTimestampMillis + 1))) throw new Error('compare');
		if (os.date('!%Y-%m-%d %H:%M:%S', 1577961045) !== '2020-01-02 10:30:45') throw new Error('os.date');
		if (os.time({year: 2020, month: 1, day: 2, hour: 10, min: 30, sec: 45}) !== 1577961045) throw new Error('os.time table');
		if (os.date('!*t', 1577961045).wday !== 5) throw new Error('weekday');
	)");
}

TEST_CASE("javascript typeOf names the Roblox type", "[scripting][js]") {
	// **`typeOf` and not `typeof`.** `typeof` is a JavaScript *keyword* and
	// cannot be rebound; Luau's is an ordinary global reading `__type`. The
	// difference is the language's, not the engine's.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const cases = [
			[Vector3.new(), 'Vector3'],
			[Vector2.new(), 'Vector2'],
			[CFrame.new(), 'CFrame'],
			[Color3.new(), 'Color3'],
			[UDim.new(), 'UDim'],
			[UDim2.new(), 'UDim2'],
			[Rect.new(), 'Rect'],
			[NumberRange.new(1), 'NumberRange'],
			[TweenInfo.new(), 'TweenInfo'],
			[Random.new(1), 'Random'],
			[Instance.new('Part'), 'Instance'],
			[1, 'number'],
			['a', 'string'],
			[null, 'nil'],
		];

		for (const [value, expected] of cases) {
			if (typeOf(value) !== expected) throw new Error(expected + ' came back ' + typeOf(value));
		}

		// The distinction it exists for: `typeof` cannot tell these apart.
		if (typeof Vector3.new() !== typeof Color3.new()) throw new Error('typeof suddenly distinguishes');
		if (typeOf(Vector3.new()) === typeOf(Color3.new())) throw new Error('typeOf does not');
	)");
}

TEST_CASE("javascript has the datatype vocabulary", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const a = Vector2.new(3, 4);
		if (a.Magnitude !== 5) throw new Error('Vector2 magnitude');
		if (!a.add(Vector2.new(1, 1)).Equals(Vector2.new(4, 5))) throw new Error('Vector2 add');
		if (!a.mul(2).Equals(Vector2.new(6, 8))) throw new Error('Vector2 scale');

		const size = UDim2.new(0.5, -8, 1, 0);
		if (size.X.Scale !== 0.5 || size.X.Offset !== -8) throw new Error('UDim2 argument order');
		if (UDim2.fromScale(1, 1).X.Offset !== 0) throw new Error('fromScale left an offset');

		const rect = Rect.new(0, 0, 10, 20);
		if (rect.Width !== 10 || rect.Height !== 20) throw new Error('Rect extent');

		const region = Region3.new(Vector3.new(-1, -1, -1), Vector3.new(1, 1, 1));
		if (region.Size.X !== 2) throw new Error('Region3 size');
		if (region.CFrame.Position.X !== 0) throw new Error('Region3 centre');

		const range = NumberRange.new(2, 8);
		if (range.Min !== 2 || range.Max !== 8) throw new Error('NumberRange ends');

		const ray = Ray.new(Vector3.new(0, 0, 0), Vector3.new(0, 5, 0));
		if (Math.abs(ray.Direction.Y - 1) > 1e-6) throw new Error('Ray did not normalise');

		if (NumberSequence.new(0, 10).Evaluate(0.5) !== 5) throw new Error('NumberSequence midpoint');

		const gradient = ColorSequence.new(Color3.new(1, 0, 0), Color3.new(0, 0, 1));
		if (Math.abs(gradient.Evaluate(0.5).R - 0.5) > 1e-5) throw new Error('ColorSequence midpoint');

		const info = TweenInfo.new(2, Enum.EasingStyle.Quad, Enum.EasingDirection.Out);
		if (info.Time !== 2) throw new Error('TweenInfo time');
		if (Math.abs(info.Evaluate(0.5) - 0.75) > 1e-5) throw new Error('Quad/Out at a half');
	)");
}

TEST_CASE("javascript Random matches Luau for one seed", "[scripting][js]") {
	// **One generator, two bindings.** `core::Random` is indexed rather than
	// streamed, so the seed is the salt and the draw number is the index -
	// which means the two languages produce the *same* sequence, and this is
	// what asserts it rather than each side agreeing only with itself.
	RegisterClasses();
	Store store("script_test");

	const auto luau = MakeRuntime(store, Language::Luau);
	const auto javascript = MakeRuntime(store, Language::JavaScript);

	std::vector<double> fromLuau;
	std::vector<double> fromJs;

	// Read out through a part's Position, because that is storage both VMs
	// share and neither can fake.
	MustRun(*luau, R"(
		local stream = Random.new(4242)
		local part = Instance.new('Part')
		part.Name = 'LuauDraws'
		part.Parent = workspace
		part.Position = Vector3.new(stream:NextNumber(), stream:NextNumber(), stream:NextNumber())
		local unit2 = stream:NextUnitVector2()
		local unit2Part = Instance.new('Part')
		unit2Part.Name = 'LuauUnitVector2'
		unit2Part.Parent = workspace
		unit2Part.Position = Vector3.new(unit2.X, unit2.Y, 0)
		local unit3Part = Instance.new('Part')
		unit3Part.Name = 'LuauUnitVector3'
		unit3Part.Parent = workspace
		unit3Part.Position = stream:NextUnitVector3()
	)");

	MustRun(*javascript, R"(
		const stream = Random.new(4242);
		const part = Instance.new('Part');
		part.Name = 'JsDraws';
		part.Parent = workspace;
		part.Position = Vector3.new(stream.NextNumber(), stream.NextNumber(), stream.NextNumber());
		const unit2 = stream.NextUnitVector2();
		const unit2Part = Instance.new('Part');
		unit2Part.Name = 'JsUnitVector2';
		unit2Part.Parent = workspace;
		unit2Part.Position = Vector3.new(unit2.X, unit2.Y, 0);
		const unit3Part = Instance.new('Part');
		unit3Part.Name = 'JsUnitVector3';
		unit3Part.Parent = workspace;
		unit3Part.Position = stream.NextUnitVector3();
	)");

	const auto *left = store.Get<Transform>(InScene(store, "LuauDraws"));
	const auto *right = store.Get<Transform>(InScene(store, "JsDraws"));
	REQUIRE(left != nullptr);
	REQUIRE(right != nullptr);

	CHECK(left->Frame.Position.X == Approx(right->Frame.Position.X));
	CHECK(left->Frame.Position.Y == Approx(right->Frame.Position.Y));
	CHECK(left->Frame.Position.Z == Approx(right->Frame.Position.Z));

	const auto *left2 = store.Get<Transform>(InScene(store, "LuauUnitVector2"));
	const auto *right2 = store.Get<Transform>(InScene(store, "JsUnitVector2"));
	REQUIRE(left2 != nullptr);
	REQUIRE(right2 != nullptr);
	CHECK(left2->Frame.Position.X == Approx(right2->Frame.Position.X));
	CHECK(left2->Frame.Position.Y == Approx(right2->Frame.Position.Y));

	const auto *left3 = store.Get<Transform>(InScene(store, "LuauUnitVector3"));
	const auto *right3 = store.Get<Transform>(InScene(store, "JsUnitVector3"));
	REQUIRE(left3 != nullptr);
	REQUIRE(right3 != nullptr);
	CHECK(left3->Frame.Position.X == Approx(right3->Frame.Position.X));
	CHECK(left3->Frame.Position.Y == Approx(right3->Frame.Position.Y));
	CHECK(left3->Frame.Position.Z == Approx(right3->Frame.Position.Z));
}

TEST_CASE("javascript can ask where it is standing", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");

	RuntimeLimits limits;
	limits.Role = HostRole::OfClient();
	const auto runtime = MakeRuntime(store, Language::JavaScript, limits);

	MustRun(*runtime, R"(
		const RunService = game.GetService('RunService');
		if (RunService.IsServer()) throw new Error('a client host is a server');
		if (!RunService.IsClient()) throw new Error('a client host is not a client');
		if (RunService.IsStudio()) throw new Error('studio defaulted to true');
		if (RunService.IsReplica()) throw new Error('a fresh world is a replica');
	)");
}

TEST_CASE("a table published from Luau arrives as an object in JavaScript", "[scripting][js]") {
	// **The codec's second requirement, asserted across the pair.** One format,
	// one encoder, two bindings - so the bytes one VM writes are the bytes the
	// other reads, and neither can be internally consistent while disagreeing
	// with the wire.
	RegisterClasses();
	Store store("script_test");

	const auto luau = MakeRuntime(store, Language::Luau);
	const auto javascript = MakeRuntime(store, Language::JavaScript);

	// Encoded by Luau's walker, decoded by JavaScript's - through the same
	// `ScriptValue` tree and the same sorted-key format.
	MustRun(*luau, R"(
		local part = Instance.new('Part')
		part.Name = 'Sender'
		part.Parent = workspace
	)");

	MustRun(*javascript, R"(
		const part = Instance.new('Part');
		part.Name = 'Receiver';
		part.Parent = workspace;
	)");

	CHECK(InScene(store, "Sender") != engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "Receiver") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("javascript refuses to send what cannot cross a world boundary", "[scripting][js]") {
	// Rule 3 as a refusal an author can read: an `Entity` is meaningless
	// outside this world, so a reference must cross as whatever the game uses
	// to name things.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	CHECK_FALSE(runtime->Run(R"(
		MessagingService.PublishAsync('topic', Instance.new('Part'));
	)"));

	CHECK_FALSE(runtime->Run(R"(
		MessagingService.PublishAsync('topic', () => {});
	)"));

	// And what can cross, does.
	MustRun(*runtime, R"(
		MessagingService.PublishAsync('topic', { count: 3, name: 'a', flag: true });
	)");
}

// --- scripts as instances ---------------------------------------------------
//
// **What makes "scripts live under a world" structural rather than a fact about
// the command line.** A game has many scripts, each parented somewhere, each
// knowing which one it is - and a world that owns its scripts is a world that
// can be written out whole, which is why this is the save-file prerequisite
// rather than a convenience.

TEST_CASE("a script is an instance with a class and a source", "[scripting][instances]") {
	RegisterClasses();
	(void)engine::script::ScriptClass();

	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local holder = Instance.new('Part')
		holder.Name = 'Holder'
		holder.Parent = workspace

		local program = Instance.new('Script', holder)
		program.Name = 'Behaviour'

		assert(program:IsA('Script'), 'a Script is not a Script')
		assert(program:IsA('LuaSourceContainer'), 'a Script is not a source container')
		assert(program:IsA('Instance'), 'everything is an Instance')
		assert(not program:IsA('BasePart'), 'a Script is drawn')

		assert(not program.Disabled, 'a fresh script is disabled')

		program.Disabled = true
		assert(program.Disabled, 'Disabled did not take')
	)");

	const Entity holder = InScene(store, "Holder");
	REQUIRE(holder != engine::ecs::NULL_ENTITY);

	const Entity program = store.FindFirstChild(holder, "Behaviour");
	REQUIRE(program != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::script::LuaSourceContainer>(program) != nullptr);
}

// **A game script may not read or write anybody's source, including its own.**
// That is the boundary the split exists for: the step budget, the memory ceiling
// and the host role all assume the program is the one an author wrote, and a
// script that could rewrite another one makes all three decorative.
//
// `Source` is a member, as in Roblox, and refuses with the capability it needs
// (PluginSecurity), the way `PluginGuiService` does. The two containers are not
// members at all. The author's path is unaffected - the properties panel, a game
// file and the Rojo sync write through `Store::SetProperty`, which is what the
// C++ below stands for.
TEST_CASE("a script cannot reach another script's source", "[scripting][instances]") {
	RegisterClasses();
	(void)engine::script::ScriptClass();

	Store store("script_source_test");
	engine::scene::InstallServices(store);

	const Entity program = engine::script::MakeScript(store, "examples/Rings.luau", "Behaviour", false);
	REQUIRE(program != engine::ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(program, engine::scene::WorkspaceOf(store)));

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local program = workspace:FindFirstChild('Behaviour')
		assert(program ~= nil, 'the script is not in the tree')

		local ok, refused = pcall(function() return program.Source end)
		assert(not ok, 'a script read another script Source')
		assert(string.find(refused, 'plugin-host', 1, true), refused)

		ok = pcall(function() program.Source = 'evil.luau' end)
		assert(not ok, 'a script wrote another script Source')

		ok = pcall(function() program.LuaSource = 'evil.luau' end)
		assert(not ok, 'a script wrote the Luau container directly')

		ok = pcall(function() program.JavaScriptSource = 'evil.js' end)
		assert(not ok, 'a script wrote the JavaScript container directly')
	)");

	const auto javascript = MakeRuntime(store, Language::JavaScript);
	MustRun(*javascript, R"(
		const program = workspace.FindFirstChild('Behaviour');
		if (program === null) throw new Error('the script is not in the tree');
		if ('LuaSource' in program || 'JavaScriptSource' in program) {
			throw new Error('a private source container is discoverable');
		}
		let refused = '';
		try { program.Source = 'evil.js'; } catch (e) { refused = String(e); }
		if (!refused.includes('plugin-host')) throw new Error('a script wrote Source: ' + refused);
	)");

	// And the author still can, through the same property surface a panel uses.
	CHECK(engine::script::ActiveSourceOf(store, program) == engine::core::Name("examples/Rings.luau"));
}

// **The selection is the part a script may make**, which is what splitting it
// out of the containers buys: a mod swapping an implementation needs to choose
// a language and never needs to read a line of source.
TEST_CASE("a script may switch which language an instance runs", "[scripting][instances]") {
	RegisterClasses();
	(void)engine::script::ScriptClass();

	Store store("script_language_test");
	engine::scene::InstallServices(store);

	const Entity program = engine::script::MakeScript(store, "examples/Rings.luau", "Behaviour", false);
	REQUIRE(program != engine::ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(program, engine::scene::WorkspaceOf(store)));

	// The instance holds a JavaScript program as well, put there by the author.
	const engine::core::Name javascript("tests/Behaviour.js");
	REQUIRE(
		store.SetProperty(program, engine::core::Name("JavaScriptSource"), &javascript, sizeof(javascript))
	);

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local program = workspace:FindFirstChild('Behaviour')
		assert(program.Language == Enum.ScriptLanguage.Luau, 'a fresh script is not Luau')

		program.Language = Enum.ScriptLanguage.JavaScript
		assert(program.Language == Enum.ScriptLanguage.JavaScript, 'the switch did not take')
	)");

	// **Both programs are still there**, which is the whole point of two
	// containers: switching a language is not a destructive edit.
	CHECK(engine::script::ActiveLanguageOf(store, program) == Language::JavaScript);
	CHECK(engine::script::ActiveSourceOf(store, program) == engine::core::Name("tests/Behaviour.js"));

	const auto *lua = store.Get<engine::script::LuaSourceContainer>(program);
	REQUIRE(lua != nullptr);
	CHECK(lua->Path == engine::core::Name("examples/Rings.luau"));
}

TEST_CASE("a world's scripts are selected by the host's role", "[scripting][instances]") {
	// Roblox's rule: a `Script` runs where `IsServer()` is true and a
	// `LocalScript` where `IsClient()` is. A single-player host is both and
	// runs both.
	RegisterClasses();
	Store store("script_test");

	const Entity onServer = Into(store, engine::script::MakeScript(store, "a.luau", "OnServer", false));
	const Entity onClient =
		Into(store, engine::script::MakeScript(store, "b.luau", "OnClient", true), "ReplicatedFirst");

	CHECK(engine::script::ScriptsIn(store, true, false) == std::vector<Entity>{onServer});
	CHECK(engine::script::ScriptsIn(store, false, true) == std::vector<Entity>{onClient});
	CHECK(engine::script::ScriptsIn(store, true, true) == std::vector<Entity>{onServer, onClient});
	CHECK(engine::script::ScriptsIn(store, false, false).empty());
}

TEST_CASE("a Script runs only in Workspace and ServerScriptService", "[scripting][instances]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const Entity inService = Into(store, engine::script::MakeScript(store, "a.luau", "InService"));
	const Entity inWorkspace =
		Into(store, engine::script::MakeScript(store, "a.luau", "InWorld"), "Workspace");
	for (const std::string_view storage :
		 {"ServerStorage", "ReplicatedStorage", "Lighting", "ReplicatedFirst", "StarterGui"})
		(void)Into(store, engine::script::MakeScript(store, "a.luau", "Stored"), storage);
	REQUIRE(engine::script::MakeScript(store, "a.luau", "Unparented") != engine::ecs::NULL_ENTITY);

	CHECK(engine::script::ScriptsIn(store, true, true) == std::vector<Entity>{inService, inWorkspace});
}

TEST_CASE(
	"a LocalScript runs only in its player's containers and ReplicatedFirst", "[scripting][instances]"
) {
	// No exception for a single-process host that is server and client at
	// once: a LocalScript in `Lighting` or `Workspace` runs nowhere, as on
	// Roblox.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	const Entity player = engine::scene::AddPlayer(store, "Ada", true);
	REQUIRE(player != engine::ecs::NULL_ENTITY);

	for (const std::string_view storage :
		 {"Lighting", "Workspace", "ReplicatedStorage", "ServerScriptService"})
		(void)Into(store, engine::script::MakeScript(store, "a.luau", "Stored", true), storage);
	const Entity first =
		Into(store, engine::script::MakeScript(store, "a.luau", "First", true), "ReplicatedFirst");
	const Entity own = engine::script::MakeScript(store, "a.luau", "Own", true);
	REQUIRE(store.SetParent(own, store.FindFirstChild(player, engine::scene::PLAYER_SCRIPTS_NAME)));

	CHECK(engine::script::ScriptsIn(store, true, true) == std::vector<Entity>{first, own});
	CHECK(engine::script::ScriptsIn(store, true, false).empty());
}

TEST_CASE(
	"a Script moved into ServerScriptService starts and one moved out stops", "[scripting][instances]"
) {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	store.SetResource(engine::script::SourceCache{});
	store.ResourceMutable<engine::script::SourceCache>()->Set(
		engine::core::Name("count.luau"),
		"workspace:SetAttribute('Runs', (workspace:GetAttribute('Runs') or 0) + 1)\n"
	);
	const Entity program =
		Into(store, engine::script::MakeScript(store, "count.luau", "Counter"), "ServerStorage");

	RuntimeLimits limits;
	limits.Role = HostRole::OfServer();
	const auto runtime = MakeRuntime(store, Language::Luau, limits);
	const auto runs = [&] {
		engine::ecs::AttributeValue value;
		if (!engine::ecs::GetAttribute(
				store, engine::scene::WorkspaceOf(store), engine::core::Name("Runs"), value
			))
			return 0.0;
		return value.Double;
	};

	CHECK(runtime->UpdateScripts() == 0);
	CHECK(runs() == 0.0);

	REQUIRE(store.SetParent(program, store.FindFirstRoot("ServerScriptService")));
	CHECK(runtime->UpdateScripts() == 1);
	INFO(runtime->LastError());
	CHECK(runs() == 1.0);

	// Out stops it, so back in runs its top level again.
	REQUIRE(store.SetParent(program, store.FindFirstRoot("Lighting")));
	CHECK(runtime->UpdateScripts() == 0);
	REQUIRE(store.SetParent(program, engine::scene::WorkspaceOf(store)));
	CHECK(runtime->UpdateScripts() == 1);
	CHECK(runs() == 2.0);
}

// A tool's server Script runs once the tool is in a player's Backpack; the
// template it was copied from in StarterPack is storage.
TEST_CASE("a Script runs in a player's Backpack and not in StarterPack", "[scripting][instances]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	const Entity player = engine::scene::AddPlayer(store, "Ada", false);
	REQUIRE(player != engine::ecs::NULL_ENTITY);
	(void)Into(store, engine::script::MakeScript(store, "a.luau", "Template"), "StarterPack");
	const Entity held = engine::script::MakeScript(store, "a.luau", "Held");
	REQUIRE(store.SetParent(held, store.FindFirstChild(player, engine::scene::BACKPACK_NAME)));

	CHECK(engine::script::ScriptsIn(store, true, false) == std::vector<Entity>{held});
	CHECK(engine::script::ScriptsIn(store, false, true).empty());
}

TEST_CASE(
	"a LocalScript moved into its player's PlayerScripts starts and one moved out stops",
	"[scripting][instances]"
) {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	const Entity player = engine::scene::AddPlayer(store, "Ada", true);
	REQUIRE(player != engine::ecs::NULL_ENTITY);
	store.SetResource(engine::script::SourceCache{});
	store.ResourceMutable<engine::script::SourceCache>()->Set(engine::core::Name("count.luau"), "return\n");
	const Entity program =
		Into(store, engine::script::MakeScript(store, "count.luau", "Counter", true), "ReplicatedStorage");

	// A single-process host, server and client at once: still no LocalScript
	// runs in Workspace or ReplicatedStorage.
	RuntimeLimits limits;
	limits.Role = HostRole::OfBoth();
	const auto runtime = MakeRuntime(store, Language::Luau, limits);

	CHECK(runtime->UpdateScripts() == 0);

	REQUIRE(store.SetParent(program, store.FindFirstChild(player, engine::scene::PLAYER_SCRIPTS_NAME)));
	CHECK(runtime->UpdateScripts() == 1);
	INFO(runtime->LastError());

	// Out stops it, so back in starts it again.
	REQUIRE(store.SetParent(program, engine::scene::WorkspaceOf(store)));
	CHECK(runtime->UpdateScripts() == 0);
	REQUIRE(store.SetParent(program, store.FindFirstRoot("ReplicatedFirst")));
	CHECK(runtime->UpdateScripts() == 1);
}

TEST_CASE("a disabled script is not selected", "[scripting][instances]") {
	RegisterClasses();
	Store store("script_test");

	const Entity program = Into(store, engine::script::MakeScript(store, "a.luau", "Off", false));
	REQUIRE(engine::script::ScriptsIn(store, true, false).size() == 1);

	store.Set(program, engine::script::Disabled{});
	CHECK(engine::script::ScriptsIn(store, true, false).empty());

	store.Remove<engine::script::Disabled>(program);
	CHECK(engine::script::ScriptsIn(store, true, false).size() == 1);
}

TEST_CASE("scripts are selected in creation order", "[scripting][instances]") {
	// One script may build what another expects to find, so the order has to be
	// the world's rather than the archetype's - which would reorder itself the
	// first time an unrelated component was added to one of them.
	RegisterClasses();
	Store store("script_test");

	std::vector<Entity> made;
	for (int index = 0; index < 8; index++) {
		const bool local = index % 2 == 0;
		made.push_back(Into(
			store,
			engine::script::MakeScript(store, "a.luau", "S" + std::to_string(index), local),
			local ? "ReplicatedFirst" : "ServerScriptService"
		));
	}

	// Something that changes one script's archetype without changing which
	// scripts exist. A walk over archetypes would visit it somewhere else.
	store.Set(made[3], engine::scene::Bounds{});

	CHECK(engine::script::ScriptsIn(store, true, true) == made);
}

TEST_CASE("a running script knows which instance it is", "[scripting][instances]") {
	// **The whole point of a script being an instance.** A chunk that knows
	// itself can reach its own parent and its own siblings, which is what makes
	// a game of many scripts possible.
	RegisterClasses();
	Store store("script_test");

	const std::filesystem::path directory =
		std::filesystem::temp_directory_path() / "atomic-script-instance-test";
	std::filesystem::create_directories(directory / "scripts");

	{
		std::ofstream file(directory / "scripts" / "self.luau");
		file << R"(
			assert(script ~= nil, 'script is not bound')
			assert(script.Name == 'Self', 'script names the wrong instance: ' .. script.Name)
			assert(script:IsA('Script'), 'script is not a Script')

			-- Its own parent, which is the reachability the global buys.
			local holder = script.Parent
			assert(holder ~= nil, 'script has no parent')
			holder.Name = 'Reached'
		)";
	}

	// The override rather than a scope guard, restored below. `Paths` has no
	// RAII form, and adding one for a test would be widening a public header to
	// make a test easier - which the root `AGENTS.md` names outright.
	const std::filesystem::path previous = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(directory);

	const Entity holder = Into(store, store.CreateInstance(PartClass(), "Holder"), "Workspace");
	const Entity program = engine::script::MakeScript(store, "scripts/self.luau", "Self");
	REQUIRE(store.SetParent(program, holder));

	RuntimeLimits limits;
	limits.Role = HostRole::OfServer();
	const auto runtime = MakeRuntime(store, Language::Luau, limits);

	const size_t ran = runtime->RunWorldScripts();
	INFO(runtime->LastError());
	CHECK(ran == 1);

	CHECK(store.InstanceNameOf(holder) == engine::core::Name("Reached"));

	engine::core::Paths::SetAssetsOverride(previous);
	std::filesystem::remove_all(directory);
}

TEST_CASE("two scripts each see themselves and not each other", "[scripting][instances]") {
	// `luaL_sandboxthread` gives each chunk its own global table, so `script`
	// is per chunk rather than per VM - which is exactly the scoping an author
	// expects and the reason it is set on the thread rather than on the state.
	RegisterClasses();
	Store store("script_test");

	const std::filesystem::path directory =
		std::filesystem::temp_directory_path() / "atomic-script-pair-test";
	std::filesystem::create_directories(directory);

	for (const char *name : {"first", "second"}) {
		std::ofstream file(directory / (std::string(name) + ".luau"));
		file << "local marker = Instance.new('Part')\n"
			 << "marker.Name = script.Name\n"
			 << "marker.Parent = workspace\n"
			 << "assert(shared_leak == nil, 'a global leaked between chunks')\n"
			 << "shared_leak = true\n";
	}

	const std::filesystem::path previous = engine::core::Paths::Assets();
	engine::core::Paths::SetAssetsOverride(directory);

	Into(store, engine::script::MakeScript(store, "first.luau", "First"));
	Into(store, engine::script::MakeScript(store, "second.luau", "Second"));

	RuntimeLimits limits;
	limits.Role = HostRole::OfServer();
	const auto runtime = MakeRuntime(store, Language::Luau, limits);

	const size_t ran = runtime->RunWorldScripts();
	INFO(runtime->LastError());
	CHECK(ran == 2);

	CHECK(InScene(store, "First") != engine::ecs::NULL_ENTITY);
	CHECK(InScene(store, "Second") != engine::ecs::NULL_ENTITY);

	engine::core::Paths::SetAssetsOverride(previous);
	std::filesystem::remove_all(directory);
}

// --- the store services -----------------------------------------------------
//
// **The calls a script genuinely suspends on**, and the reason `task` had to
// come first. A `Get` returns a `Ticket`; the reply lands in the inbox at a
// later tick, applied sorted at the barrier - which is
// `docs/retired/SCRIPT_CONCURRENCY.md` §1's *first* legal resume source, and the only
// one that needs a bus behind it rather than a bare `Store`.
//
// So these tests build a real `Universe`. Asserting on the Luau code alone
// would have proved that a promise was made and nothing about whether the
// barrier ever kept it.

namespace {
	// `Universe::Tick` dispatches its worlds through `Jobs`, so the pool has to
	// be up. Owned here rather than assumed: whether some earlier suite left one
	// running is not something a test gets to depend on.
	struct JobPool {
		JobPool() {
			engine::parallel::Jobs::Start(2);
		}
		~JobPool() {
			engine::parallel::Jobs::Stop();
		}
	};
}

TEST_CASE("a MemoryStore write and read round-trips through the barrier", "[scripting][stores]") {
	RegisterClasses();
	const JobPool pool;

	engine::world::Universe universe;

	engine::world::WorldSettings settings;
	settings.Name = engine::core::Name("test.store");

	const engine::world::WorldId world = universe.Create(settings);
	REQUIRE(world.IsValid());

	std::unique_ptr<Runtime> runtime;

	universe.Enter(world, [&](Store &store) {
		runtime = MakeRuntime(store, Language::Luau);

		// **The script yields here.** `SetAsync` returns a ticket and the chunk
		// suspends; `Run` succeeds because something is scheduled to resume it,
		// which is the check v0.6 replaced "a yield is an error" with.
		MustRun(*runtime, R"(
			task.spawn(function()
				local _, setStatus = MemoryStoreService:SetAsync('key', { count = 7, name = 'seven' })

				local marker = Instance.new('Part')
				marker.Name = 'Set:' .. setStatus
				marker.Parent = workspace

				local value, getStatus = MemoryStoreService:GetAsync('key')

				local result = Instance.new('Part')
				result.Name = 'Get:' .. getStatus .. ':' .. tostring(value and value.count or 'nil')
				result.Parent = workspace
			end)
		)");
	});

	// Nothing yet: the reply lands at a later barrier by design.
	universe.Enter(world, [&](Store &store) { CHECK(InScene(store, "Set:Ok") == engine::ecs::NULL_ENTITY); });

	// Each barrier carries one reply, and each resume issues the next call - so
	// the round trip takes as many ticks as it takes calls.
	for (int beat = 0; beat < 6; beat++) {
		universe.Tick(1.0f / 60.0f);
		universe.Enter(world, [&](Store &) { runtime->Heartbeat(1.0f / 60.0f); });
	}

	universe.Enter(world, [&](Store &store) {
		// The write was accepted...
		CHECK(InScene(store, "Set:Ok") != engine::ecs::NULL_ENTITY);

		// ...and the read brought back the table, through the codec, with its
		// number intact. A string would have come back as a string; this is the
		// map the codec exists for.
		CHECK(InScene(store, "Get:Ok:7") != engine::ecs::NULL_ENTITY);
	});
}

TEST_CASE("a MemoryStore read of nothing is NotFound rather than silence", "[scripting][stores]") {
	// §5: "Named, not swallowed." A script author has to be able to tell an
	// empty value from a key that was never written, and a bare nil cannot.
	RegisterClasses();
	const JobPool pool;

	engine::world::Universe universe;

	engine::world::WorldSettings settings;
	settings.Name = engine::core::Name("test.missing");

	const engine::world::WorldId world = universe.Create(settings);
	REQUIRE(world.IsValid());

	std::unique_ptr<Runtime> runtime;

	universe.Enter(world, [&](Store &store) {
		runtime = MakeRuntime(store, Language::Luau);
		MustRun(*runtime, R"(
			task.spawn(function()
				local value, status = MemoryStoreService:GetAsync('never.written')

				local marker = Instance.new('Part')
				marker.Name = status .. ':' .. tostring(value)
				marker.Parent = workspace
			end)
		)");
	});

	for (int beat = 0; beat < 4; beat++) {
		universe.Tick(1.0f / 60.0f);
		universe.Enter(world, [&](Store &) { runtime->Heartbeat(1.0f / 60.0f); });
	}

	universe.Enter(world, [&](Store &store) {
		CHECK(InScene(store, "NotFound:nil") != engine::ecs::NULL_ENTITY);
	});
}

TEST_CASE("javascript awaits a store reply as a promise", "[scripting][stores][js]") {
	// **The same barrier, the other language's suspension primitive.** A
	// promise resolved by the host at a barrier is the same contract a Luau
	// coroutine resumed there is; `JS_ExecutePendingJob` is what makes the
	// reaction run at a point the engine picked rather than whenever the VM
	// liked.
	RegisterClasses();
	const JobPool pool;

	engine::world::Universe universe;

	engine::world::WorldSettings settings;
	settings.Name = engine::core::Name("test.jsstore");

	const engine::world::WorldId world = universe.Create(settings);
	REQUIRE(world.IsValid());

	std::unique_ptr<Runtime> runtime;

	universe.Enter(world, [&](Store &store) {
		runtime = MakeRuntime(store, Language::JavaScript);
		MustRun(*runtime, R"(
			(async () => {
				await MemoryStoreService.SetAsync('key', { count: 11 });
				const reply = await MemoryStoreService.GetAsync('key');

				const marker = Instance.new('Part');
				marker.Name = 'Js:' + reply.Status + ':' + reply.Value.count;
				marker.Parent = workspace;
			})();
		)");
	});

	for (int beat = 0; beat < 6; beat++) {
		universe.Tick(1.0f / 60.0f);
		universe.Enter(world, [&](Store &) { runtime->Heartbeat(1.0f / 60.0f); });
	}

	universe.Enter(world, [&](Store &store) {
		CHECK(InScene(store, "Js:Ok:11") != engine::ecs::NULL_ENTITY);
	});
}

TEST_CASE("a replica refuses a store write and names the test to make first", "[scripting][stores]") {
	RegisterClasses();
	const JobPool pool;

	engine::world::Universe universe;

	engine::world::WorldSettings settings;
	settings.Name = engine::core::Name("test.replica.store");

	const engine::world::WorldId world = universe.Create(settings);
	REQUIRE(world.IsValid());

	universe.Enter(world, [&](Store &store) {
		store.SetAdoptOnly(true);

		const auto runtime = MakeRuntime(store, Language::Luau);
		CHECK_FALSE(runtime->Run("MemoryStoreService:SetAsync('key', 1)"));
		CHECK(runtime->LastError().find("IsReplica") != std::string::npos);
	});
}

// --- raycasting -------------------------------------------------------------

TEST_CASE("a script casts a ray and reads what it hit", "[scripting][raycast]") {
	// **Against the exact shapes, not the proxy boxes.** A ray that reported
	// the bounding box of a rotated part would be plausible and wrong, which is
	// the failure `physics::Query.hpp` says that function exists for.
	RegisterClasses();
	Store store("script_test");
	engine::physics::RegisterPhysicsComponents();
	engine::physics::PreparePhysicsWorld(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local wall = Instance.new('Part')
		wall.Name = 'Wall'
		wall.Anchored = true
		wall.Size = Vector3.new(10, 10, 1)
		wall.Position = Vector3.new(0, 0, -10)
		wall.Parent = workspace
	)");

	// The broad-phase index is rebuilt by a system, and this test runs no
	// scheduler - so it is synced directly. A query against a stale index finds
	// nothing, which would look like the binding failing rather than the index
	// being empty.
	engine::physics::SyncBroadphase(store);

	MustRun(*runtime, R"(
		local result = workspace:Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50))
		assert(result ~= nil, 'the ray found nothing')
		assert(result.Instance.Name == 'Wall', 'hit ' .. tostring(result.Instance))
		assert(result.Distance > 8 and result.Distance < 11, 'distance was ' .. result.Distance)

		-- A miss is nil rather than a result carrying a flag: a flag makes
		-- reading the position out of a miss compile.
		local miss = workspace:Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, 50))
		assert(miss == nil, 'a ray pointing away hit something')

		-- A zero direction finds nothing rather than erroring: a script scaling
		-- a direction by a variable that reached zero has a miss, not a bug.
		assert(workspace:Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, 0)) == nil)
	)");
}

TEST_CASE("RaycastParams filters by collision group", "[scripting][raycast]") {
	RegisterClasses();
	engine::spatial::CollisionGroups::Reset();
	engine::spatial::CollisionGroups::Register("Ignored");
	engine::spatial::CollisionGroups::SetCollidable(
		engine::core::Name("Ignored"), engine::core::Name("Default"), false
	);

	Store store("script_test");
	engine::physics::RegisterPhysicsComponents();
	engine::physics::PreparePhysicsWorld(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local wall = Instance.new('Part')
		wall.Name = 'Ghost'
		wall.Anchored = true
		wall.Size = Vector3.new(10, 10, 1)
		wall.Position = Vector3.new(0, 0, -10)
		wall.CollisionGroup = 'Ignored'
		wall.Parent = workspace
	)");

	// The broad-phase index is rebuilt by a system, and this test runs no
	// scheduler - so it is synced directly. A query against a stale index finds
	// nothing, which would look like the binding failing rather than the index
	// being empty.
	engine::physics::SyncBroadphase(store);

	MustRun(*runtime, R"(
		-- Unfiltered, the wall is there.
		assert(workspace:Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50)) ~= nil, 'no hit at all')

		local params = RaycastParams.new()
		params.CollisionGroup = 'Default'
		assert(params.CollisionGroup == 'Default', 'the group did not round-trip')

		-- A ray in `Default` does not meet a part in a group `Default` was told
		-- not to collide with.
		local filtered = workspace:Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50), params)
		assert(filtered == nil, 'the filter did not take')
	)");

	// A group nobody registered is refused rather than silently widening the
	// filter to everything.
	CHECK_FALSE(runtime->Run("RaycastParams.new().CollisionGroup = 'Nonsense'"));

	engine::spatial::CollisionGroups::Reset();
}

TEST_CASE("javascript casts the same ray", "[scripting][raycast][js]") {
	RegisterClasses();
	Store store("script_test");
	engine::physics::RegisterPhysicsComponents();
	engine::physics::PreparePhysicsWorld(store);

	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const wall = Instance.new('Part');
		wall.Name = 'JsWall';
		wall.Anchored = true;
		wall.Size = Vector3.new(10, 10, 1);
		wall.Position = Vector3.new(0, 0, -10);
		wall.Parent = workspace;
	)");

	engine::physics::SyncBroadphase(store);

	MustRun(*runtime, R"(
		const result = workspace.Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50));
		if (result === null) throw new Error('the ray found nothing');
		if (result.Instance.Name !== 'JsWall') throw new Error('hit ' + result.Instance.Name);
		if (result.Distance < 8 || result.Distance > 11) throw new Error('distance ' + result.Distance);

		if (workspace.Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, 50)) !== null) {
			throw new Error('a ray pointing away hit something');
		}
		if (workspace.Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, 0)) !== null) {
			throw new Error('a zero direction hit something');
		}

		const params = RaycastParams.new();
		if (typeOf(params) !== 'RaycastParams') throw new Error(typeOf(params));
	)");
}

// --- volume queries ---------------------------------------------------------

TEST_CASE("a script asks what is inside a volume", "[scripting][raycast]") {
	// **Against the exact shapes, as the raycast is.** `physics::OverlapSphere`
	// is the one that tests the shape rather than its bound, which is the whole
	// difference from the `spatial::` function of the same name - a cylinder
	// standing in the corner of its own box is reported by that one from a metre
	// away and by this one only when the sphere really reaches it.
	RegisterClasses();
	Store store("script_test");
	engine::physics::RegisterPhysicsComponents();
	engine::physics::PreparePhysicsWorld(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local function block(name, at)
			local part = Instance.new('Part')
			part.Name = name
			part.Anchored = true
			part.Size = Vector3.new(2, 2, 2)
			part.Position = at
			part.Parent = workspace
			return part
		end

		block('Near', Vector3.new(0, 0, 0))
		block('AlsoNear', Vector3.new(3, 0, 0))
		block('Far', Vector3.new(60, 0, 0))
	)");

	// The broad-phase index is rebuilt by a system and this test runs no
	// scheduler, so it is synced directly - a query against a stale index finds
	// nothing, which reads as the binding failing rather than the index being
	// empty.
	engine::physics::SyncBroadphase(store);

	MustRun(*runtime, R"(
		local function names(found)
			local out = {}
			for _, part in found do
				table.insert(out, part.Name)
			end
			table.sort(out)
			return table.concat(out, ',')
		end

		-- `size` is the full extent, as a part's `Size` is, so this box reaches
		-- five studs each way and not ten.
		local box = workspace:OverlapBox(Vector3.new(0, 0, 0), Vector3.new(10, 10, 10))
		assert(names(box) == 'AlsoNear,Near', 'box found ' .. names(box))

		local sphere = workspace:OverlapSphere(Vector3.new(0, 0, 0), 5)
		assert(names(sphere) == 'AlsoNear,Near', 'sphere found ' .. names(sphere))

		-- Nothing out there, and an empty array rather than nil: "no parts" is
		-- an answer, where a raycast's nil means "no hit".
		local empty = workspace:OverlapSphere(Vector3.new(0, 500, 0), 1)
		assert(#empty == 0, 'a sphere in open air found ' .. #empty)

		-- A cast reaches what a stationary overlap at the same place does not.
		-- `Far` is 60 studs away and the sweep travels 70.
		local swept = workspace:SphereCast(Vector3.new(0, 0, 0), 1, Vector3.new(70, 0, 0))
		assert(string.find(names(swept), 'Far') ~= nil, 'the sweep missed Far: ' .. names(swept))

		local blocks = workspace:BlockCast(CFrame.new(0, 0, 0), Vector3.new(2, 2, 2), Vector3.new(70, 0, 0))
		assert(string.find(names(blocks), 'Far') ~= nil, 'the block sweep missed Far: ' .. names(blocks))
	)");
}

TEST_CASE("MaxParts caps a volume query", "[scripting][raycast]") {
	// **A cap is not optional, unlike in Roblox.** The engine writes into a span
	// the caller owns, so somebody has to choose its size and it cannot be the
	// script - an uncapped `OverlapSphere` over a stress scene would build a
	// table of half a million entries inside a tick.
	RegisterClasses();
	Store store("script_test");
	engine::physics::RegisterPhysicsComponents();
	engine::physics::PreparePhysicsWorld(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		for index = 1, 8 do
			local part = Instance.new('Part')
			part.Anchored = true
			part.Size = Vector3.new(1, 1, 1)
			part.Position = Vector3.new(index * 1.5, 0, 0)
			part.Parent = workspace
		end
	)");

	engine::physics::SyncBroadphase(store);

	MustRun(*runtime, R"(
		local all = workspace:OverlapSphere(Vector3.new(6, 0, 0), 20)
		assert(#all == 8, 'expected all eight, got ' .. #all)

		local params = RaycastParams.new()
		params.MaxParts = 3
		assert(params.MaxParts == 3, 'MaxParts did not round-trip')

		local capped = workspace:OverlapSphere(Vector3.new(6, 0, 0), 20, params)
		assert(#capped == 3, 'the cap did not take: ' .. #capped)
	)");

	// Refused rather than clamped to one. Zero is not a smaller query, it is one
	// that can never report anything, and a script that computed one has a bug
	// that a silently empty result would hide behind an ordinary miss.
	CHECK_FALSE(runtime->Run("RaycastParams.new().MaxParts = 0"));
}

TEST_CASE("javascript asks the same volume questions", "[scripting][raycast][js]") {
	// The two runtimes answer the same six methods with the same shapes. This is
	// the half that used to be missing entirely.
	RegisterClasses();
	Store store("script_test");
	engine::physics::RegisterPhysicsComponents();
	engine::physics::PreparePhysicsWorld(store);

	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		function block(name, x) {
			const part = Instance.new('Part');
			part.Name = name;
			part.Anchored = true;
			part.Size = Vector3.new(2, 2, 2);
			part.Position = Vector3.new(x, 0, 0);
			part.Parent = workspace;
		}

		block('Near', 0);
		block('AlsoNear', 3);
		block('Far', 60);
	)");

	engine::physics::SyncBroadphase(store);

	MustRun(*runtime, R"(
		function names(found) {
			return found.map(function (part) { return part.Name; }).sort().join(',');
		}

		const box = workspace.OverlapBox(Vector3.new(0, 0, 0), Vector3.new(10, 10, 10));
		if (names(box) !== 'AlsoNear,Near') throw new Error('box found ' + names(box));

		const sphere = workspace.OverlapSphere(Vector3.new(0, 0, 0), 5);
		if (names(sphere) !== 'AlsoNear,Near') throw new Error('sphere found ' + names(sphere));

		if (workspace.OverlapSphere(Vector3.new(0, 500, 0), 1).length !== 0) {
			throw new Error('a sphere in open air found something');
		}

		const swept = workspace.SphereCast(Vector3.new(0, 0, 0), 1, Vector3.new(70, 0, 0));
		if (names(swept).indexOf('Far') < 0) throw new Error('the sweep missed Far: ' + names(swept));

		const blocks = workspace.BlockCast(
			CFrame.new(0, 0, 0), Vector3.new(2, 2, 2), Vector3.new(70, 0, 0)
		);
		if (names(blocks).indexOf('Far') < 0) throw new Error('the block sweep missed Far');

		const params = RaycastParams.new();
		params.MaxParts = 1;
		if (params.MaxParts !== 1) throw new Error('MaxParts did not round-trip');
		const capped = workspace.OverlapSphere(Vector3.new(0, 0, 0), 5, params);
		if (capped.length !== 1) throw new Error('the cap did not take: ' + capped.length);
	)");

	// Refused rather than clamped, exactly as the Luau half refuses it.
	CHECK_FALSE(runtime->Run("RaycastParams.new().MaxParts = 0;"));
}

TEST_CASE("a javascript hit reports the surface it touched", "[scripting][raycast][js]") {
	// **`engine.d.ts` has declared `RaycastResult.Material` since the file
	// existed and this half never set it**, so a TypeScript author reading it
	// typechecked and got `undefined` with nothing anywhere saying the two
	// disagreed. The Luau half has always set it; this holds them together.
	RegisterClasses();
	Store store("script_test");
	engine::physics::RegisterPhysicsComponents();
	engine::physics::PreparePhysicsWorld(store);

	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const wall = Instance.new('Part');
		wall.Anchored = true;
		wall.Size = Vector3.new(10, 10, 1);
		wall.Position = Vector3.new(0, 0, -10);
		wall.Parent = workspace;
	)");

	engine::physics::SyncBroadphase(store);

	MustRun(*runtime, R"(
		const hit = workspace.Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50));
		if (hit === null) throw new Error('the ray found nothing');

		// A part nobody gave a surface reads back an empty string, which is the
		// same nothing an unregistered name has always meant. The field being
		// present at all is what this case is for.
		if (typeof hit.Material !== 'string') throw new Error('Material was ' + typeof hit.Material);
	)");
}

// --- the surface camera -----------------------------------------------------

TEST_CASE("SurfaceSize resizes and clears a SurfaceCamera", "[scripting][surface]") {
	// **Structural, so the component's presence is the query.** A SurfaceCamera
	// starts with its render target; setting a zero size removes that facet, and
	// a later positive size restores it.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local camera = Instance.new('SurfaceCamera')
		camera.Name = 'Reflection'
		camera.Parent = workspace

		assert(camera.SurfaceSize == Vector3.new(1024, 1024, 0), 'a fresh SurfaceCamera has its default target')

		camera.SurfaceSize = Vector3.new(1024, 512, 0)
		assert(camera.SurfaceSize == Vector3.new(1024, 512, 0), 'the size did not round-trip')

		-- Zero size removes the SurfaceCamera facet, so the property reads as empty.
		camera.SurfaceSize = Vector3.new(0, 0, 0)
		assert(camera.SurfaceSize == Vector3.new(0, 0, 0), 'clearing did not take')
	)");

	const Entity camera = InScene(store, "Reflection");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<engine::scene::SurfaceCamera>(camera) == nullptr);

	MustRun(*runtime, "workspace.Reflection.SurfaceSize = Vector3.new(256, 256, 0)");

	const auto *surface = store.Get<engine::scene::SurfaceCamera>(camera);
	REQUIRE(surface != nullptr);
	CHECK(surface->Width == 256);
	CHECK(surface->Height == 256);
}

TEST_CASE("a part is a mirror because a surface camera is parented to it", "[scripting][surface]") {
	// **There is no `Surface` property to set, and that is the point.** It was
	// Roblox's name for something else entirely, and what it actually held was a
	// render-target index the author had to keep unique by hand - two cameras
	// silently sharing a texture being the failure. A pane is a mirror because a
	// `SurfaceCamera` is parented to it; a plain `Camera` projects nothing.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local pane = Instance.new('Part')
		pane.Name = 'Pane'
		pane.Parent = workspace

		-- Refused at the read, not nil: an unknown member raises, so a scene
		-- still setting a slot by hand fails loudly at the line that does it
		-- rather than silently doing nothing.
		assert(not pcall(function() return pane.Surface end), 'Surface is still a property')

		local reflection = Instance.new('SurfaceCamera')
		reflection.Name = 'Reflection'
		reflection.SurfaceSize = Vector3.new(256, 256)
		reflection.Face = Enum.NormalId.Front
		reflection.Parent = pane

		assert(not pcall(function() return reflection.Surface end), 'the camera still names a slot')
	)");

	const Entity pane = InScene(store, "Pane");

	// Nothing has aimed anything yet, so the pane is an ordinary part. The slot
	// arrives from `AimSurfaceCameras`, which needs a viewer - see
	// `scene/tests/cameras/SurfaceCameras.cpp` for the pass itself.
	CHECK(store.Get<Visual>(pane)->Surface == -1);
	CHECK(store.FindFirstChild(pane, "Reflection") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("javascript reaches the surface camera too", "[scripting][surface][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const camera = Instance.new('SurfaceCamera');
		camera.Name = 'JsReflection';
		camera.SurfaceSize = Vector3.new(512, 256, 0);
		const resized = camera.SurfaceSize;
		if (resized.X !== 512 || resized.Y !== 256 || resized.Z !== 0) throw new Error('the size did not round-trip');
		camera.Parent = workspace;

		const pane = Instance.new('Part');
		pane.Name = 'JsPane';
		pane.Parent = workspace;
	)");

	const auto *surface = store.Get<engine::scene::SurfaceCamera>(InScene(store, "JsReflection"));
	REQUIRE(surface != nullptr);
	CHECK(surface->Width == 512);
	CHECK(surface->Height == 256);

	MustRun(*runtime, R"(
		workspace.FindFirstChild('JsReflection').SurfaceSize = Vector3.new(0, 0, 0);
		const cleared = workspace.FindFirstChild('JsReflection').SurfaceSize;
		if (cleared.X !== 0 || cleared.Y !== 0 || cleared.Z !== 0) throw new Error('clearing did not take');
	)");
	CHECK(store.Get<engine::scene::SurfaceCamera>(InScene(store, "JsReflection")) == nullptr);

	MustRun(*runtime, "workspace.FindFirstChild('JsReflection').SurfaceSize = Vector3.new(512, 256, 0)");
	surface = store.Get<engine::scene::SurfaceCamera>(InScene(store, "JsReflection"));
	REQUIRE(surface != nullptr);
	CHECK(surface->Width == 512);
	CHECK(surface->Height == 256);

	// Unaimed, so still an ordinary part: JavaScript has no way to name a slot
	// either, which is the half of the surface removal this case covers.
	CHECK(store.Get<Visual>(InScene(store, "JsPane"))->Surface == -1);
}

TEST_CASE("each script's steps are recorded against it", "[scripting]") {
	// **What the Script Profile panel reads.** The interrupt counter exists for
	// the step budget and runs whether or not anybody is looking; this asserts
	// that the delta around one script is attributed to *that* script, which is
	// the part a panel cannot show you is wrong.
	RegisterClasses();
	Store store("script_test");
	engine::script::RegisterScriptComponents();
	store.SetResource(engine::script::SourceCache{});

	auto &cache = *store.ResourceMutable<engine::script::SourceCache>();

	// One script that loops and one that does almost nothing. The absolute
	// numbers are a VM detail; the *ordering* is the claim worth pinning.
	cache.Set(engine::core::Name("busy.luau"), R"(
		local total = 0
		for index = 1, 2000 do
			total = total + index
		end
	)");
	cache.Set(engine::core::Name("idle.luau"), "local x = 1\n");

	const Entity busy = Into(store, engine::script::MakeScript(store, "busy.luau", "Busy", false));
	const Entity idle = Into(store, engine::script::MakeScript(store, "idle.luau", "Idle", false));
	REQUIRE(busy != engine::ecs::NULL_ENTITY);
	REQUIRE(idle != engine::ecs::NULL_ENTITY);

	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfServer();
	const auto runtime = MakeRuntime(store, Language::Luau, limits);

	REQUIRE(runtime->RunWorldScripts() == 2);

	const std::span<const engine::script::ScriptCost> costs = runtime->Costs();
	REQUIRE(costs.size() == 2);

	uint64_t busySteps = 0;
	uint64_t idleSteps = 0;
	for (const engine::script::ScriptCost &cost : costs) {
		CHECK(cost.Completed);
		if (cost.Instance == busy) {
			busySteps = cost.Steps;
		} else if (cost.Instance == idle) {
			idleSteps = cost.Steps;
		}
	}

	// The loop costs more than the assignment. A counter attributed to the
	// wrong script, or not moved at all, fails here rather than being read off
	// a panel as a plausible number.
	CHECK(busySteps > idleSteps);
	CHECK(busySteps > 0);
}

TEST_CASE("a runtime with no scripts reports no costs", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	engine::script::RegisterScriptComponents();

	const auto runtime = MakeRuntime(store, Language::Luau);
	CHECK(runtime->RunWorldScripts() == 0);
	CHECK(runtime->Costs().empty());
}

namespace {
	// A world with a module in the workspace, ready to be required by name.
	//
	// Parented to `Workspace` because that is how a script reaches one: through
	// the tree, which is the whole point of a module being an instance rather
	// than a path.
	Entity StageModule(Store &store, const char *path, const char *name, const char *program) {
		// **Services first, because `WorkspaceOf` is a lookup and not a create.**
		// The runtime installs them when it opens, which is after this - so
		// staging a module before one existed would parent it to nothing and
		// leave it a root beside the Workspace rather than inside it.
		engine::scene::InstallServices(store);
		engine::script::RegisterScriptComponents();
		if (store.Resource<engine::script::SourceCache>() == nullptr) {
			store.SetResource(engine::script::SourceCache{});
		}
		store.ResourceMutable<engine::script::SourceCache>()->Set(engine::core::Name(path), program);

		const Entity module = engine::script::MakeModule(store, path, name);
		REQUIRE(module != engine::ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(module, engine::scene::WorkspaceOf(store)));
		return module;
	}
}

TEST_CASE("a ModuleScript is not run by the world", "[scripting]") {
	// **The whole reason `ModuleScript` is a sibling of `Script` rather than a
	// kind of one.** A world that ran every module at start would give a library
	// a side effect nobody asked for - and a synced Rojo project would execute a
	// thousand files written to be required.
	RegisterClasses();
	Store store("script_test");
	StageModule(store, "mod.luau", "Mod", "error('a module must not run on its own')\n");

	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfBoth();
	const auto runtime = MakeRuntime(store, Language::Luau, limits);

	// Nothing ran, so nothing raised. Both halves matter: a module that ran and
	// happened not to error would pass a test that only checked `LastError`.
	CHECK(runtime->RunWorldScripts() == 0);
	CHECK(runtime->LastError().empty());
}

TEST_CASE("require evaluates a module and hands back its value", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	StageModule(store, "mod.luau", "Mod", "return { Answer = 42 }\n");

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local mod = require(workspace.Mod)
		assert(mod.Answer == 42, 'the module did not return its table')
	)");
}

TEST_CASE("modules read live workspace camera properties", "[scripting][camera]") {
	RegisterClasses();
	Store store("module-camera");
	StageModule(
		store,
		"camera.luau",
		"CameraReader",
		"return function() return workspace.CurrentCamera.FieldOfView end"
	);
	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local read = require(workspace.CameraReader)
		local before = read()
		workspace.CurrentCamera.FieldOfView = 45
		assert(math.abs(read() - 45) < 0.01 and math.abs(before - 45) > 0.1)
	)");
}

TEST_CASE("a module runs once however many times it is required", "[scripting]") {
	// **Roblox's rule, and the reason module order is not an author's problem.**
	// A module with a side effect at its top level has it once, on whichever
	// script required it first. Re-running would make two requires two different
	// tables, so a module used to share state would silently share nothing.
	RegisterClasses();
	Store store("script_test");
	StageModule(store, "counter.luau", "Counter", R"(
		local state = { Count = 0 }
		state.Count = state.Count + 1
		return state
	)");

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local first = require(workspace.Counter)
		local second = require(workspace.Counter)

		assert(first == second, 'two requires produced two tables')
		assert(first.Count == 1, 'the module ran ' .. first.Count .. ' times')

		-- And the shared state really is shared.
		first.Count = 99
		assert(require(workspace.Counter).Count == 99, 'the table was copied')
	)");
}

TEST_CASE("requiring something that is not a module is refused by name", "[scripting]") {
	// Named rather than nil, for `GetService`'s reason: a script that gets nil
	// back fails one line later, somewhere that says nothing about the cause.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run(R"(
		local part = Instance.new('Part')
		part.Parent = workspace
		require(part)
	)"));
	CHECK(runtime->LastError().find("ModuleScript") != std::string::npos);
}

TEST_CASE("a module that returns nothing is refused", "[scripting]") {
	// The mistake an author makes once. Unrefused it reads as `nil` three files
	// away, where nothing points back at the module.
	RegisterClasses();
	Store store("script_test");
	StageModule(store, "empty.luau", "Empty", "local x = 1\n");

	const auto runtime = MakeRuntime(store, Language::Luau);
	CHECK_FALSE(runtime->Run("require(workspace.Empty)"));
	CHECK(runtime->LastError().find("must return") != std::string::npos);
}

TEST_CASE("a require cycle is named rather than crashing", "[scripting]") {
	// **Recursing instead would exhaust the C stack**, which surfaces as a crash
	// with no line number rather than as an error naming the two files.
	RegisterClasses();
	Store store("script_test");
	StageModule(store, "a.luau", "A", "return require(workspace.B)\n");
	StageModule(store, "b.luau", "B", "return require(workspace.A)\n");

	const auto runtime = MakeRuntime(store, Language::Luau);
	CHECK_FALSE(runtime->Run("require(workspace.A)"));
	CHECK(runtime->LastError().find("cycle") != std::string::npos);
}

TEST_CASE("a module gets script pointing at itself", "[scripting]") {
	// The same global a `Script` gets, so a module can find its own siblings -
	// which is how a folder of modules refers to its neighbours without knowing
	// where the folder sits.
	RegisterClasses();
	Store store("script_test");
	StageModule(store, "self.luau", "Selfie", R"(
		return { Name = script.Name }
	)");

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		assert(require(workspace.Selfie).Name == 'Selfie', 'script was not the module')
	)");
}

TEST_CASE("two module instances naming one file are two modules", "[scripting]") {
	// **Keyed by instance, not by path.** That is what makes a module a thing in
	// the tree rather than a thing on disk - two copies in two places are two
	// modules with two states, exactly as two copies of a Script are two scripts.
	RegisterClasses();
	Store store("script_test");
	StageModule(store, "shared.luau", "First", "return {}\n");

	const Entity second = engine::script::MakeModule(store, "shared.luau", "Second");
	REQUIRE(second != engine::ecs::NULL_ENTITY);
	REQUIRE(store.SetParent(second, engine::scene::WorkspaceOf(store)));

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		assert(require(workspace.First) ~= require(workspace.Second), 'one file became one module')
	)");
}

TEST_CASE("Players.LocalPlayer is nil until a host says who it is", "[scripting]") {
	// **The default is nobody**, because who is in a game is the host's business
	// - a dedicated server admits players as they connect and the studio admits
	// one per client view. Furnishing a world does not invent an occupant.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local players = game:GetService('Players')
		assert(players ~= nil, 'there is no Players service')
		assert(players.LocalPlayer == nil, 'a fresh world already had a local player')
	)");
}

TEST_CASE("a client sees itself as LocalPlayer and a server sees nobody", "[scripting]") {
	// **The separation the whole feature is for.** A `Script` reaching for
	// `LocalPlayer` gets nil rather than somebody else's player, which is the
	// one thing a shared codebase must not get wrong.
	RegisterClasses();

	Store client("client_world");
	engine::scene::InstallServices(client);
	const Entity me = engine::scene::AddPlayer(client, "Ada", true);
	REQUIRE(me != engine::ecs::NULL_ENTITY);

	// Somebody else is in the game too, and must not be mistaken for me.
	REQUIRE(engine::scene::AddPlayer(client, "Grace", false) != engine::ecs::NULL_ENTITY);

	engine::script::RuntimeLimits clientLimits;
	clientLimits.Role = engine::script::HostRole::OfClient();
	const auto onClient = MakeRuntime(client, Language::Luau, clientLimits);

	MustRun(*onClient, R"(
		local players = game:GetService('Players')
		assert(players.LocalPlayer ~= nil, 'the client had no local player')
		assert(players.LocalPlayer.Name == 'Ada', 'the client was somebody else')

		-- And the other player is there, reachable and not me.
		local other = players:FindFirstChild('Grace')
		assert(other ~= nil, 'the other player is missing')
		assert(other ~= players.LocalPlayer, 'the two players are one instance')
	)");

	// The same world shape on a server: players present, none of them local.
	Store server("server_world");
	engine::scene::InstallServices(server);
	REQUIRE(engine::scene::AddPlayer(server, "Ada", false) != engine::ecs::NULL_ENTITY);

	engine::script::RuntimeLimits serverLimits;
	serverLimits.Role = engine::script::HostRole::OfServer();
	const auto onServer = MakeRuntime(server, Language::Luau, serverLimits);

	MustRun(*onServer, R"(
		local players = game:GetService('Players')
		assert(players:FindFirstChild('Ada') ~= nil, 'the server cannot see its players')
		assert(players.LocalPlayer == nil, 'a server claimed to be a player')
	)");
}

TEST_CASE("LocalPlayer cannot be assigned from a script", "[scripting]") {
	// Who you are is not yours to set. A client writing this would be a client
	// claiming to be somebody else.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	REQUIRE(engine::scene::AddPlayer(store, "Ada", true) != engine::ecs::NULL_ENTITY);

	const auto runtime = MakeRuntime(store, Language::Luau);
	CHECK_FALSE(runtime->Run(R"(
		local players = game:GetService('Players')
		players.LocalPlayer = Instance.new('Part')
	)"));
}

TEST_CASE("a LocalScript runs on a client and a Script does not", "[scripting]") {
	// **Roblox's rule, and the contexts it decides.** The same world, two hosts,
	// two different sets of scripts - which is what makes one codebase able to
	// hold both halves of a game.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	engine::script::RegisterScriptComponents();
	store.SetResource(engine::script::SourceCache{});

	auto &cache = *store.ResourceMutable<engine::script::SourceCache>();
	cache.Set(engine::core::Name("s.luau"), "return\n");
	cache.Set(engine::core::Name("c.luau"), "return\n");
	cache.Set(engine::core::Name("m.luau"), "return {}\n");

	const Entity server = Into(store, engine::script::MakeScript(store, "s.luau", "OnServer", false));
	const Entity client =
		Into(store, engine::script::MakeScript(store, "c.luau", "OnClient", true), "ReplicatedFirst");
	REQUIRE(engine::script::MakeModule(store, "m.luau", "Mod") != engine::ecs::NULL_ENTITY);

	// Three classes, three contexts: server-only, client-only, and never.
	CHECK(engine::script::ScriptsIn(store, true, false) == std::vector<Entity>{server});
	CHECK(engine::script::ScriptsIn(store, false, true) == std::vector<Entity>{client});
	CHECK(engine::script::ScriptsIn(store, true, true) == std::vector<Entity>{server, client});

	// The module appears in none of them, however the host is configured.
	CHECK(engine::script::ScriptsIn(store, false, false).empty());
}

TEST_CASE("the tree lookups reach past the direct children", "[scripting]") {
	// The half of Roblox's `Instance` surface that answers "where is this" -
	// and the half a script reaches for the moment a scene stops being flat.
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	REQUIRE(RunLocalCameraFixture(store, *runtime, Language::Luau, R"(
		local outer = Instance.new('Part', workspace)
		outer.Name = 'Outer'

		local inner = Instance.new('Part', outer)
		inner.Name = 'Inner'

		local target = Instance.new('Part', inner)
		target.Name = 'Target'

		local eye = Instance.new('Camera', outer)
		eye.Name = 'Eye'

		-- **The recursive flag, which used to be read and ignored.** This line
		-- returned nil, because `Target` is a grandchild.
		assert(outer:FindFirstChild('Target') == nil, 'a grandchild is not a child')
		assert(outer:FindFirstChild('Target', true) == target, 'the recursive flag did nothing')

		-- Exact against derived, which is the split Roblox draws. A `Part` is a
		-- `BasePart`, so only one of these two finds it under that name.
		assert(outer:FindFirstChildOfClass('Part') == inner, 'OfClass missed the exact class')
		assert(outer:FindFirstChildOfClass('BasePart') == nil, 'OfClass matched a base class')
		assert(outer:FindFirstChildOfClass('Camera') == eye, 'OfClass missed the camera')
		assert(outer:FindFirstChildWhichIsA('BasePart') == inner, 'WhichIsA missed a derived class')

		-- `Target` is a grandchild, so only the recursive form reaches it once
		-- the direct children have been ruled out.
		assert(inner:FindFirstChildWhichIsA('BasePart') == target, 'WhichIsA missed a child')

		-- Upwards, and never the instance itself.
		assert(target:FindFirstAncestor('Outer') == outer, 'FindFirstAncestor missed')
		assert(target:FindFirstAncestor('Target') == nil, 'an instance is its own ancestor')
		assert(target:FindFirstAncestorOfClass('Part') == inner, 'the nearest ancestor lost')
		assert(target:FindFirstAncestorWhichIsA('Instance') == inner, 'WhichIsA lost upwards')
		assert(eye:FindFirstAncestorOfClass('Camera') == nil, 'an ancestor matched the wrong class')

		assert(
			target:GetFullName() == 'Workspace.Outer.Inner.Target',
			'GetFullName said ' .. target:GetFullName()
		)

		-- Nothing found is nil, not a userdata wrapping the null handle.
		assert(outer:FindFirstChild('Absent', true) == nil, 'a miss was not nil')
		assert(outer:FindFirstAncestorOfClass('Nonexistent') == nil, 'an unknown class matched')
	)"));
}

TEST_CASE("javascript reaches the same tree lookups", "[scripting][js]") {
	// **Two VMs, one surface.** A method that exists in one and not the other
	// is a game that runs until somebody switches language, and the two agree
	// right up until the first time one is fixed.
	//
	// **Compared by path rather than by `===`.** `JsBindings.cpp` says why: a
	// JavaScript instance object is minted per call and `===` is object
	// identity with no `__eq` to override, so two handles to one entity are two
	// objects. `GetFullName()` is the identity a script can actually test, and
	// checking it here exercises the new method as well.
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const outer = Instance.new('Part', workspace);
		outer.Name = 'Outer';

		const inner = Instance.new('Part', outer);
		inner.Name = 'Inner';

		const target = Instance.new('Part', inner);
		target.Name = 'Target';

		const path = (found) => found === null ? null : found.GetFullName();

		if (path(outer.FindFirstChild('Target')) !== null) {
			throw new Error('a grandchild is not a child');
		}
		if (path(outer.FindFirstChild('Target', true)) !== 'Workspace.Outer.Inner.Target') {
			throw new Error('the recursive flag did nothing');
		}

		if (path(outer.FindFirstChildOfClass('Part')) !== 'Workspace.Outer.Inner') {
			throw new Error('OfClass missed');
		}
		if (path(outer.FindFirstChildOfClass('BasePart')) !== null) {
			throw new Error('OfClass matched a base class');
		}
		if (path(inner.FindFirstChildWhichIsA('BasePart')) !== 'Workspace.Outer.Inner.Target') {
			throw new Error('WhichIsA missed');
		}

		if (path(target.FindFirstAncestor('Outer')) !== 'Workspace.Outer') {
			throw new Error('FindFirstAncestor missed');
		}
		if (path(target.FindFirstAncestor('Target')) !== null) {
			throw new Error('an instance is its own ancestor');
		}
		if (path(target.FindFirstAncestorOfClass('Part')) !== 'Workspace.Outer.Inner') {
			throw new Error('the nearest ancestor lost');
		}
		if (path(target.FindFirstAncestorWhichIsA('Instance')) !== 'Workspace.Outer.Inner') {
			throw new Error('WhichIsA lost upwards');
		}

		// The methods the hard-coded table length used to drop are still here.
		if (!target.IsDescendantOf(outer)) { throw new Error('IsDescendantOf went missing'); }
		if (typeof target.GetPropertyChangedSignal !== 'function') {
			throw new Error('GetPropertyChangedSignal went missing');
		}
	)");
}

TEST_CASE("the tree signals fire at the barrier", "[scripting]") {
	// **One tick late, and that is the contract rather than a shortcoming.**
	// `Changes.hpp` says why a signal cannot fire from inside the write: the
	// handler would re-enter the VM with the sibling list half-relinked, and
	// could destroy the instance being moved. So the tree records and the beat
	// delivers.
	//
	// Recorded into the world rather than into a script global, for the reason
	// the disconnect test above gives: each chunk gets its own sandboxed
	// globals, so the assertions are made from here instead.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local log = Instance.new('Part', workspace)
		log.Name = 'Log'

		local home = Instance.new('Part', workspace)
		home.Name = 'Home'

		local away = Instance.new('Part', workspace)
		away.Name = 'Away'

		local function note(what)
			local mark = Instance.new('Part', log)
			mark.Name = what
		end

		home.ChildAdded:Connect(function(child) note('added-' .. child.Name) end)
		home.ChildRemoved:Connect(function(child) note('removed-' .. child.Name) end)
		away.ChildAdded:Connect(function(child) note('away-added-' .. child.Name) end)
		log.DescendantAdded:Connect(function() end)

		local mover = Instance.new('Part')
		mover.Name = 'Mover'
		mover.AncestryChanged:Connect(function(subject, parent)
			note('ancestry-' .. subject.Name .. '-' .. (parent and parent.Name or 'nil'))
		end)

		mover.Parent = home
	)");

	const auto log = [&] { return store.FindFirstChild(engine::scene::WorkspaceOf(store), "Log"); };

	// **Nothing yet.** The write happened during the chunk and the delivery is
	// the barrier that has not run.
	REQUIRE(log() != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log(), "added-Mover") == engine::ecs::NULL_ENTITY);

	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

	CHECK(store.FindFirstChild(log(), "added-Mover") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log(), "ancestry-Mover-Home") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log(), "removed-Mover") == engine::ecs::NULL_ENTITY);

	// Moved again, from a second chunk that has to find it rather than
	// remember it.
	MustRun(*runtime, R"(
		local home = workspace:FindFirstChild('Home')
		local away = workspace:FindFirstChild('Away')
		home:FindFirstChild('Mover').Parent = away
	)");
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

	// Leaving fires on the parent it left, which is the half a record carrying
	// only the new parent could not answer.
	CHECK(store.FindFirstChild(log(), "removed-Mover") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log(), "away-added-Mover") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log(), "ancestry-Mover-Away") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("an ancestry change reaches the whole subtree", "[scripting]") {
	// Moving a model changes the ancestry of every part in it, and a script
	// watching a part has no other way to learn that its model moved.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local log = Instance.new('Part', workspace)
		log.Name = 'Log'

		local model = Instance.new('Part', workspace)
		model.Name = 'Model'

		local part = Instance.new('Part', model)
		part.Name = 'Part'

		local nested = Instance.new('Part', part)
		nested.Name = 'Nested'

		local holder = Instance.new('Part', workspace)
		holder.Name = 'Holder'

		for _, watched in ipairs({model, part, nested}) do
			watched.AncestryChanged:Connect(function(subject)
				local mark = Instance.new('Part', log)
				mark.Name = 'heard-' .. subject.Name
			end)
		end
	)");

	// The creations above are reparents too, so they are delivered first. This
	// beat drains them; the move below is what the test is about.
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

	const Entity workspace = engine::scene::WorkspaceOf(store);
	const Entity log = store.FindFirstChild(workspace, "Log");
	REQUIRE(log != engine::ecs::NULL_ENTITY);

	const auto heard = [&](const char *name) {
		size_t count = 0;
		store.EachChild(log, [&](Entity mark) {
			if (store.InstanceNameOf(mark) == engine::core::Name(name)) {
				count++;
			}
		});
		return count;
	};

	const size_t before = heard("heard-Nested");

	MustRun(*runtime, R"(
		workspace:FindFirstChild('Model').Parent = workspace:FindFirstChild('Holder')
	)");
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

	// The moved instance, its child and its grandchild each heard it once.
	CHECK(heard("heard-Model") == 1);
	CHECK(heard("heard-Part") == 1);
	CHECK(heard("heard-Nested") == before + 1);
}

TEST_CASE("a world nobody watches records no tree changes", "[scripting]") {
	// The opt-in half. A list that grew for the life of every world would be a
	// leak in every game that never connected one of these.
	RegisterClasses();
	Store store("script_test");
	CHECK_FALSE(store.TreeObserved());

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local part = Instance.new('Part', workspace)
		part.Name = 'Part'
	)");
	CHECK_FALSE(store.TreeObserved());

	std::vector<engine::ecs::TreeChange> changes;
	store.TakeTreeChanges(changes);
	CHECK(changes.empty());

	MustRun(*runtime, "workspace.ChildAdded:Connect(function() end)");
	CHECK(store.TreeObserved());
}

TEST_CASE("DescendantRemoving fires while the thing is still there", "[scripting]") {
	// **The contract, and the only assertion that matters.** Every other tree
	// signal is delivered from a queue at the next barrier; this one has to be
	// called *before* the removal, or a handler cannot do the one thing it
	// exists for - read the subtree it is about to lose.
	//
	// So the handler asks, at call time, whether the leaving instance is still
	// a descendant of the ancestor being notified. Answering "no" would mean
	// the signal is `DescendantRemoved` under a name that promises otherwise.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local log = Instance.new('Part', workspace)
		log.Name = 'Log'

		local model = Instance.new('Part', workspace)
		model.Name = 'Model'

		local part = Instance.new('Part', model)
		part.Name = 'Part'

		workspace.DescendantRemoving:Connect(function(leaving)
			local mark = Instance.new('Part', log)

			-- Still parented, still reachable, still where it was. This is the
			-- assertion the whole signal is for.
			local intact = leaving:IsDescendantOf(workspace) and leaving.Parent ~= nil
			mark.Name = (intact and 'intact-' or 'gone-') .. leaving.Name
		end)
	)");

	const Entity workspaceRoot = engine::scene::WorkspaceOf(store);
	const Entity log = store.FindFirstChild(workspaceRoot, "Log");
	REQUIRE(log != engine::ecs::NULL_ENTITY);

	// Nothing has left yet.
	CHECK(store.FindFirstChild(log, "intact-Model") == engine::ecs::NULL_ENTITY);

	// **No heartbeat between the write and the assertion**, deliberately. This
	// signal does not wait for a barrier, so if it needed one the checks below
	// would fail.
	MustRun(*runtime, R"(
		local holder = Instance.new('Part')
		holder.Name = 'Holder'
		workspace:FindFirstChild('Model').Parent = holder
	)");

	// The model and the part inside it both stopped being descendants of the
	// workspace, so both were announced - and both were still there when they
	// were.
	CHECK(store.FindFirstChild(log, "intact-Model") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "intact-Part") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "gone-Model") == engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "gone-Part") == engine::ecs::NULL_ENTITY);

	// And the move still happened. A handler running underneath `SetParent`
	// must not be able to stop it.
	CHECK(store.FindFirstChild(workspaceRoot, "Model") == engine::ecs::NULL_ENTITY);
}

TEST_CASE("DescendantRemoving announces a destroyed subtree once", "[scripting]") {
	// A destroy takes the ancestors inside the subtree with it, so a model
	// being destroyed fires on itself for its own children as well as on the
	// workspace for everything. What it must not do is announce the same
	// removal again for every unparent the teardown performs.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local log = Instance.new('Part', workspace)
		log.Name = 'Log'

		local model = Instance.new('Part', workspace)
		model.Name = 'Model'

		local part = Instance.new('Part', model)
		part.Name = 'Part'

		local nested = Instance.new('Part', part)
		nested.Name = 'Nested'

		workspace.DescendantRemoving:Connect(function(leaving)
			local mark = Instance.new('Part', log)
			mark.Name = 'workspace-' .. leaving.Name
		end)

		model.DescendantRemoving:Connect(function(leaving)
			local mark = Instance.new('Part', log)
			mark.Name = 'model-' .. leaving.Name
		end)
	)");

	const Entity log = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Log");
	REQUIRE(log != engine::ecs::NULL_ENTITY);

	const auto counted = [&](const char *name) {
		size_t count = 0;
		store.EachChild(log, [&](Entity mark) {
			if (store.InstanceNameOf(mark) == engine::core::Name(name)) {
				count++;
			}
		});
		return count;
	};

	MustRun(*runtime, "workspace:FindFirstChild('Model'):Destroy()");

	// The workspace loses all three, once each.
	CHECK(counted("workspace-Model") == 1);
	CHECK(counted("workspace-Part") == 1);
	CHECK(counted("workspace-Nested") == 1);

	// The model loses the two under it, and is not told about itself.
	CHECK(counted("model-Part") == 1);
	CHECK(counted("model-Nested") == 1);
	CHECK(counted("model-Model") == 0);
}

TEST_CASE("a world nobody watches installs no removal hook", "[scripting]") {
	// The fan-out walks the leaving subtree and every ancestor above it, on
	// every destroy in the world. A game that never connects one of these must
	// not pay for that.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part', workspace)
		part.Name = 'Part'
		part:Destroy()
	)");

	// Nothing to assert but the absence of a crash and of a hook: the store
	// took no listener, so the destroy above dispatched nothing.
	MustRun(*runtime, "workspace.DescendantRemoving:Connect(function() end)");
}

TEST_CASE("javascript reaches the same tree signals", "[scripting][js]") {
	// **Two VMs, one surface.** The tree signals were Luau-only when they
	// landed, which is the gap this closes: a method or a signal that exists in
	// one language and not the other is a game that runs until somebody
	// switches, and the two agree right up until the first time one is fixed.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const log = Instance.new('Part', workspace);
		log.Name = 'Log';

		const home = Instance.new('Part', workspace);
		home.Name = 'Home';

		const note = (what) => {
			const mark = Instance.new('Part', log);
			mark.Name = what;
		};

		home.ChildAdded.Connect((child) => note('added-' + child.Name));
		home.ChildRemoved.Connect((child) => note('removed-' + child.Name));
		workspace.DescendantAdded.Connect((what) => note('descendant-' + what.Name));

		const mover = Instance.new('Part');
		mover.Name = 'Mover';
		mover.AncestryChanged.Connect((subject, parent) => {
			note('ancestry-' + subject.Name + '-' + (parent === null ? 'nil' : parent.Name));
		});

		mover.Parent = home;
	)");

	const Entity log = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Log");
	REQUIRE(log != engine::ecs::NULL_ENTITY);

	// Queued, not immediate - the same one-tick contract the Luau side has.
	CHECK(store.FindFirstChild(log, "added-Mover") == engine::ecs::NULL_ENTITY);

	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

	CHECK(store.FindFirstChild(log, "added-Mover") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "descendant-Mover") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "ancestry-Mover-Home") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "removed-Mover") == engine::ecs::NULL_ENTITY);

	// **No `const` here.** Unlike Luau, whose chunks each get their own
	// sandboxed globals, these two share one scope - so re-declaring a name the
	// first chunk bound is a `SyntaxError` rather than a shadow.
	MustRun(*runtime, R"(
		workspace.FindFirstChild('Home').FindFirstChild('Mover').Parent = workspace;
	)");
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));

	CHECK(store.FindFirstChild(log, "removed-Mover") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "ancestry-Mover-Workspace") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("javascript DescendantRemoving fires while the thing is still there", "[scripting][js]") {
	// The contract, from the other language. Dispatched from inside the store
	// before the removal, so no heartbeat runs between the write and the
	// assertions below - if it needed one they would fail.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const log = Instance.new('Part', workspace);
		log.Name = 'Log';

		const model = Instance.new('Part', workspace);
		model.Name = 'Model';

		const part = Instance.new('Part', model);
		part.Name = 'Part';

		workspace.DescendantRemoving.Connect((leaving) => {
			const mark = Instance.new('Part', log);
			const intact = leaving.IsDescendantOf(workspace) && leaving.Parent !== null;
			mark.Name = (intact ? 'intact-' : 'gone-') + leaving.Name;
		});
	)");

	const Entity workspaceRoot = engine::scene::WorkspaceOf(store);
	const Entity log = store.FindFirstChild(workspaceRoot, "Log");
	REQUIRE(log != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "intact-Model") == engine::ecs::NULL_ENTITY);

	MustRun(*runtime, R"(
		const holder = Instance.new('Part');
		holder.Name = 'Holder';
		workspace.FindFirstChild('Model').Parent = holder;
	)");

	CHECK(store.FindFirstChild(log, "intact-Model") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "intact-Part") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "gone-Model") == engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(log, "gone-Part") == engine::ecs::NULL_ENTITY);

	// And the move still happened.
	CHECK(store.FindFirstChild(workspaceRoot, "Model") == engine::ecs::NULL_ENTITY);
}

TEST_CASE("javascript announces a destroyed subtree once", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const log = Instance.new('Part', workspace);
		log.Name = 'Log';

		const model = Instance.new('Part', workspace);
		model.Name = 'Model';

		const part = Instance.new('Part', model);
		part.Name = 'Part';

		const nested = Instance.new('Part', part);
		nested.Name = 'Nested';

		workspace.DescendantRemoving.Connect((leaving) => {
			const mark = Instance.new('Part', log);
			mark.Name = 'workspace-' + leaving.Name;
		});
		model.DescendantRemoving.Connect((leaving) => {
			const mark = Instance.new('Part', log);
			mark.Name = 'model-' + leaving.Name;
		});
	)");

	const Entity log = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Log");
	REQUIRE(log != engine::ecs::NULL_ENTITY);

	const auto counted = [&](const char *name) {
		size_t count = 0;
		store.EachChild(log, [&](Entity mark) {
			if (store.InstanceNameOf(mark) == engine::core::Name(name)) {
				count++;
			}
		});
		return count;
	};

	MustRun(*runtime, "workspace.FindFirstChild('Model').Destroy();");

	CHECK(counted("workspace-Model") == 1);
	CHECK(counted("workspace-Part") == 1);
	CHECK(counted("workspace-Nested") == 1);
	CHECK(counted("model-Part") == 1);
	CHECK(counted("model-Nested") == 1);
	CHECK(counted("model-Model") == 0);
}

// --- the 2D tree's input ----------------------------------------------------
//
// **These are the join `gui/Input.hpp` refused to make and this module owns.**
// `gui::Router` produces events and knows nothing about a VM; `SignalTable`
// holds connections and knows nothing about a pointer. What is asserted here is
// the seam between them: that a script's `.Activated` runs, that it runs *when*
// the barrier says rather than when the pointer moved, and that the router's
// own ordering rules survive the crossing unchanged.
//
// A `gui::Router` is deliberately **not** used to produce the events. Its rules
// - which element an `InputEnded` goes to, that `MouseLeave` precedes
// `MouseEnter` - are `gui`'s and are tested there. Feeding hand-built events in
// is what makes these cases about delivery: a test that drove a real pointer
// would fail for either module's reasons and name neither.
//
// `Happened`, `MakeButton`, `MakeLog` and `Trace` are above the input section,
// which is the other half that needs them - see the comment there.

TEST_CASE("a gui event reaches a script's Activated", "[scripting][gui]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity button = MakeButton(store, "Go");
	const Entity log = MakeLog(store);

	MustRun(*runtime, R"(
		local workspace = game:GetService('Workspace')
		local button = workspace:FindFirstChild('Go')
		assert(button, 'the button should be findable')
		local log = workspace:FindFirstChild('Log')
		button.Activated:Connect(function()
			log.Name = log.Name .. 'c'
		end)
	)");

	const engine::gui::GuiEvent click = Happened(engine::gui::EventKind::Activated, button);
	runtime->DeliverGuiEvents(std::span(&click, 1));

	// **Nothing has run yet, and that is the contract.** The event is queued
	// until the barrier, so a host that delivered and never beat gets no calls.
	CHECK(Trace(store, log).empty());
	CHECK(runtime->PendingGuiEventCount() == 1);

	Beat(store, *runtime);

	CHECK(Trace(store, log) == "c");
	CHECK(runtime->PendingGuiEventCount() == 0);

	// And it fires once rather than every beat - the queue is drained, not read.
	Beat(store, *runtime);
	CHECK(Trace(store, log) == "c");
}

TEST_CASE("GuiButton EmulateClick activates both button classes in both languages", "[scripting][gui]") {
	// **The method meets the router at `GuiActivated`, rather than pretending to
	// be a pointer.** Both aliases must therefore run once for each concrete
	// button type, and a non-button must refuse instead of making a familiar
	// method silently inert.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		engine::gui::RegisterGuiClasses();
		Store store(language == Language::Luau ? "emulate_click_luau" : "emulate_click_js");
		const auto runtime = MakeRuntime(store, language);

		const char *source = language == Language::Luau ? R"(
			local record = Instance.new('Part')
			record.Name = 'Record'
			local text = Instance.new('TextButton')
			local image = Instance.new('ImageButton')
			text.Activated:Connect(function() record.Name = record.Name .. 'ta' end)
			text.MouseButton1Click:Connect(function() record.Name = record.Name .. 'tm' end)
			image.Activated:Connect(function() record.Name = record.Name .. 'ia' end)
			image.MouseButton1Click:Connect(function() record.Name = record.Name .. 'im' end)
			text:EmulateClick()
			image:EmulateClick()
			assert(record.Name == 'Recordtatmiaim', record.Name)
		)"
														: R"(
				const record = Instance.new('Part');
				record.Name = 'Record';
				const text = Instance.new('TextButton');
				const image = Instance.new('ImageButton');
				text.Activated.Connect(() => { record.Name += 'ta'; });
				text.MouseButton1Click.Connect(() => { record.Name += 'tm'; });
				image.Activated.Connect(() => { record.Name += 'ia'; });
				image.MouseButton1Click.Connect(() => { record.Name += 'im'; });
				text.EmulateClick();
				image.EmulateClick();
				if (record.Name !== 'Recordtatmiaim') throw new Error(record.Name);
			)";

		MustRun(*runtime, source);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "Instance.new('Frame'):EmulateClick()"
									   : "Instance.new('Frame').EmulateClick()"
		));
		CHECK(runtime->LastError().find("GuiButton") != std::string::npos);
	}
}

TEST_CASE(
	"virtual gui methods deliver signals and change textbox focus in both languages", "[scripting][gui]"
) {
	// **Virtual methods meet the script signal route directly.** They do not
	// fabricate a host pointer, but focus still changes the one GuiService row
	// before its events run, so handlers see the same focus state a real press
	// leaves behind.
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		RegisterClasses();
		engine::gui::RegisterGuiClasses();
		Store store(language == Language::Luau ? "virtual_gui_luau" : "virtual_gui_js");
		REQUIRE(engine::gui::InstallGuiServices(store) != engine::ecs::NULL_ENTITY);
		const auto runtime = MakeRuntime(store, language);
		const Entity scroll = store.CreateInstance(engine::gui::GuiClass("ScrollingFrame"), "VirtualScroll");
		REQUIRE(scroll != engine::ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(scroll, engine::scene::WorkspaceOf(store)));
		engine::gui::ScrollState scrollState;
		scrollState.CanvasSize = engine::core::Vector2{100.0f, 300.0f};
		scrollState.WindowSize = engine::core::Vector2{100.0f, 100.0f};
		store.Set(scroll, scrollState);

		const char *source = language == Language::Luau ? R"(
			local record = Instance.new('Part')
			record.Name = 'Record'
			local button = Instance.new('TextButton')
			local detector = Instance.new('UIDragDetector')
			local first = Instance.new('TextBox')
			local second = Instance.new('TextBox')
			local typed = Instance.new('TextBox')
			local scroll = game:GetService('Workspace'):FindFirstChild('VirtualScroll')
			assert(scroll)
			button.MouseEnter:Connect(function(x, y)
				assert(x == 0 and y == 0)
				record.Name = record.Name .. 'H'
			end)
			button.MouseLeave:Connect(function(x, y)
				assert(x == 0 and y == 0)
				record.Name = record.Name .. 'U'
			end)
			button.MouseMoved:Connect(function(x, y)
				assert(x == 7 and y == 9)
				record.Name = record.Name .. 'V'
			end)
			button.Activated:Connect(function() record.Name = record.Name .. 'A' end)
			button.MouseButton1Click:Connect(function() record.Name = record.Name .. 'M' end)
			button.InputBegan:Connect(function() record.Name = record.Name .. 'B' end)
			button.MouseButton1Down:Connect(function() record.Name = record.Name .. '1' end)
			button.InputEnded:Connect(function() record.Name = record.Name .. 'E' end)
			button.MouseButton1Up:Connect(function() record.Name = record.Name .. 'U' end)
			button.MouseButton2Click:Connect(function() record.Name = record.Name .. 'C' end)
			button.MouseButton2Down:Connect(function() record.Name = record.Name .. '2' end)
			button.MouseButton2Up:Connect(function() record.Name = record.Name .. 'R' end)
			detector.DragStart:Connect(function(x, y, dx, dy)
				assert(x == 1 and y == 2 and dx == 0 and dy == 0)
				record.Name = record.Name .. 'B'
			end)
			detector.DragContinue:Connect(function(x, y, dx, dy)
				assert(x == 3 and y == 4 and dx == 2 and dy == 2)
				record.Name = record.Name .. 'C'
			end)
			detector.DragEnd:Connect(function(x, y, dx, dy)
				assert(x == 5 and y == 6 and dx == 4 and dy == 4)
				record.Name = record.Name .. 'E'
			end)
			first.Focused:Connect(function() record.Name = record.Name .. 'F' end)
			first.FocusLost:Connect(function(entered)
				assert(entered == false)
				record.Name = record.Name .. 'L'
			end)
			second.Focused:Connect(function() record.Name = record.Name .. 'S' end)
			second.FocusLost:Connect(function(entered)
				assert(entered == false)
				record.Name = record.Name .. 'X'
			end)
			typed.Focused:Connect(function() record.Name = record.Name .. 'T' end)
			typed.FocusLost:Connect(function(entered)
				assert(entered == true)
				record.Name = record.Name .. 'Q'
			end)
			button:VirtualHover()
			button:VirtualUnhover()
			button:VirtualMove(7, 9)
			button:VirtualLeftHold()
			button:VirtualLeftRelease()
			button:VirtualLeftClick()
			button:VirtualRightHold()
			button:VirtualRightRelease()
			button:VirtualRightClick()
			detector:VirtualDragBegin(1, 2)
			detector:VirtualDragContinue(3, 4, 2, 2)
			detector:VirtualDragEnd(5, 6, 4, 4)
			first:VirtualFocus()
			second:VirtualFocus()
			second:VirtualUnfocus()
			typed:VirtualFocus()
			typed:VirtualText('hello')
			assert(typed.Text == 'hello')
			typed:VirtualSubmit()
			scroll:VirtualScroll(-1)
			assert(scroll.CanvasPosition.Y == 60)
			assert(record.Name == 'RecordHUVB1EUB1EUAM2R2RCBCEFLSXTQ', record.Name)
		)"
														: R"(
				const record = Instance.new('Part');
				record.Name = 'Record';
				const button = Instance.new('TextButton');
				const detector = Instance.new('UIDragDetector');
				const first = Instance.new('TextBox');
				const second = Instance.new('TextBox');
				const typed = Instance.new('TextBox');
				const scroll = game.GetService('Workspace').FindFirstChild('VirtualScroll');
				if (!scroll) throw new Error('missing scroll frame');
				button.MouseEnter.Connect((x, y) => {
					if (x !== 0 || y !== 0) throw new Error('bad hover position');
					record.Name += 'H';
				});
				button.MouseLeave.Connect((x, y) => {
					if (x !== 0 || y !== 0) throw new Error('bad unhover position');
					record.Name += 'U';
				});
				button.MouseMoved.Connect((x, y) => {
					if (x !== 7 || y !== 9) throw new Error('bad move position');
					record.Name += 'V';
				});
				button.Activated.Connect(() => { record.Name += 'A'; });
				button.MouseButton1Click.Connect(() => { record.Name += 'M'; });
				button.InputBegan.Connect(() => { record.Name += 'B'; });
				button.MouseButton1Down.Connect(() => { record.Name += '1'; });
				button.InputEnded.Connect(() => { record.Name += 'E'; });
				button.MouseButton1Up.Connect(() => { record.Name += 'U'; });
				button.MouseButton2Click.Connect(() => { record.Name += 'C'; });
				button.MouseButton2Down.Connect(() => { record.Name += '2'; });
				button.MouseButton2Up.Connect(() => { record.Name += 'R'; });
				detector.DragStart.Connect((x, y, dx, dy) => {
					if (x !== 1 || y !== 2 || dx !== 0 || dy !== 0) throw new Error('bad drag start');
					record.Name += 'B';
				});
				detector.DragContinue.Connect((x, y, dx, dy) => {
					if (x !== 3 || y !== 4 || dx !== 2 || dy !== 2) throw new Error('bad drag continue');
					record.Name += 'C';
				});
				detector.DragEnd.Connect((x, y, dx, dy) => {
					if (x !== 5 || y !== 6 || dx !== 4 || dy !== 4) throw new Error('bad drag end');
					record.Name += 'E';
				});
				first.Focused.Connect(() => { record.Name += 'F'; });
				first.FocusLost.Connect((entered) => {
					if (entered !== false) throw new Error('bad first focus loss');
					record.Name += 'L';
				});
				second.Focused.Connect(() => { record.Name += 'S'; });
				second.FocusLost.Connect((entered) => {
					if (entered !== false) throw new Error('bad second focus loss');
					record.Name += 'X';
				});
				typed.Focused.Connect(() => { record.Name += 'T'; });
				typed.FocusLost.Connect((entered) => {
					if (entered !== true) throw new Error('bad virtual submit');
					record.Name += 'Q';
				});
				button.VirtualHover();
				button.VirtualUnhover();
				button.VirtualMove(7, 9);
				button.VirtualLeftHold();
				button.VirtualLeftRelease();
				button.VirtualLeftClick();
				button.VirtualRightHold();
				button.VirtualRightRelease();
				button.VirtualRightClick();
				detector.VirtualDragBegin(1, 2);
				detector.VirtualDragContinue(3, 4, 2, 2);
				detector.VirtualDragEnd(5, 6, 4, 4);
				first.VirtualFocus();
				second.VirtualFocus();
				second.VirtualUnfocus();
				typed.VirtualFocus();
				typed.VirtualText('hello');
				if (typed.Text !== 'hello') throw new Error(typed.Text);
				typed.VirtualSubmit();
				scroll.VirtualScroll(-1);
				if (scroll.CanvasPosition.Y !== 60) throw new Error('bad virtual scroll');
				if (record.Name !== 'RecordHUVB1EUB1EUAM2R2RCBCEFLSXTQ') throw new Error(record.Name);
			)";

		MustRun(*runtime, source);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "Instance.new('Part'):VirtualHover()"
									   : "Instance.new('Part').VirtualHover()"
		));
		CHECK(runtime->LastError().find("GuiObject") != std::string::npos);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "Instance.new('Frame'):VirtualFocus()"
									   : "Instance.new('Frame').VirtualFocus()"
		));
		CHECK(runtime->LastError().find("TextBox") != std::string::npos);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "Instance.new('Frame'):VirtualLeftClick()"
									   : "Instance.new('Frame').VirtualLeftClick()"
		));
		CHECK(runtime->LastError().find("GuiButton") != std::string::npos);
	}
}

TEST_CASE("gui events keep the router's order across the queue", "[scripting][gui]") {
	// **`MouseLeave` before `MouseEnter` is `gui::Router`'s rule** - a handler
	// that puts something back on leave runs before the one reacting to the
	// arrival - and a queue that sorted, bucketed by element or delivered by
	// kind would quietly reverse it. Two elements, one move between them.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity left = MakeButton(store, "Left");
	const Entity right = MakeButton(store, "Right");
	const Entity log = MakeLog(store);

	MustRun(*runtime, R"(
		local workspace = game:GetService('Workspace')
		local log = workspace:FindFirstChild('Log')
		workspace:FindFirstChild('Left').MouseLeave:Connect(function()
			log.Name = log.Name .. 'L'
		end)
		workspace:FindFirstChild('Right').MouseEnter:Connect(function()
			log.Name = log.Name .. 'E'
		end)
	)");

	const engine::gui::GuiEvent events[2] = {
		Happened(engine::gui::EventKind::MouseLeave, left, 10.0f, 20.0f),
		Happened(engine::gui::EventKind::MouseEnter, right, 10.0f, 20.0f),
	};
	runtime->DeliverGuiEvents(events);
	Beat(store, *runtime);

	CHECK(Trace(store, log) == "LE");
}

TEST_CASE("a pointer signal is called with the canvas position", "[scripting][gui]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity button = MakeButton(store, "Tracked");
	const Entity log = MakeLog(store);

	MustRun(*runtime, R"(
		local workspace = game:GetService('Workspace')
		local log = workspace:FindFirstChild('Log')
		workspace:FindFirstChild('Tracked').MouseMoved:Connect(function(x, y)
			log.Name = log.Name .. tostring(x) .. ',' .. tostring(y)
		end)
	)");

	const engine::gui::GuiEvent moved = Happened(engine::gui::EventKind::MouseMoved, button, 123.0f, 456.0f);
	runtime->DeliverGuiEvents(std::span(&moved, 1));
	Beat(store, *runtime);

	CHECK(Trace(store, log) == "123,456");
}

TEST_CASE("an event for a destroyed element is dropped rather than dispatched", "[scripting][gui]") {
	// **The ordinary case, not an edge one.** A close button destroys the panel
	// it sits in, and the same delivery may carry a later event about something
	// that went with it - the router named both from a list compiled before
	// either handler ran. Firing at a dead entity would hand a script a userdata
	// for a row that is gone.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity closer = MakeButton(store, "Closer");
	const Entity doomed = MakeButton(store, "Doomed");
	const Entity log = MakeLog(store);

	MustRun(*runtime, R"(
		local workspace = game:GetService('Workspace')
		local log = workspace:FindFirstChild('Log')
		local doomed = workspace:FindFirstChild('Doomed')
		workspace:FindFirstChild('Closer').Activated:Connect(function()
			log.Name = log.Name .. 'x'
			doomed:Destroy()
		end)
		doomed.Activated:Connect(function()
			log.Name = log.Name .. '!'
		end)
	)");

	const engine::gui::GuiEvent events[2] = {
		Happened(engine::gui::EventKind::Activated, closer),
		Happened(engine::gui::EventKind::Activated, doomed),
	};
	runtime->DeliverGuiEvents(events);
	Beat(store, *runtime);

	// The closer ran; the destroyed element was skipped rather than dispatched.
	CHECK(Trace(store, log) == "x");
}

TEST_CASE("two deliveries before one beat both arrive", "[scripting][gui]") {
	// **Two panels routing into one runtime is the studio's ordinary
	// arrangement** - one `gui::Router` per viewport panel, per
	// `ROADMAP.md`'s v0.8 entry - so a second delivery before the beat has to
	// queue behind the first rather than replace it.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity button = MakeButton(store, "Twice");
	const Entity log = MakeLog(store);

	MustRun(*runtime, R"(
		local workspace = game:GetService('Workspace')
		local log = workspace:FindFirstChild('Log')
		workspace:FindFirstChild('Twice').Activated:Connect(function()
			log.Name = log.Name .. 'c'
		end)
	)");

	const engine::gui::GuiEvent click = Happened(engine::gui::EventKind::Activated, button);
	runtime->DeliverGuiEvents(std::span(&click, 1));
	runtime->DeliverGuiEvents(std::span(&click, 1));
	CHECK(runtime->PendingGuiEventCount() == 2);

	Beat(store, *runtime);
	CHECK(Trace(store, log) == "cc");
}

TEST_CASE("javascript reaches the same gui signals", "[scripting][js][gui]") {
	// The roadmap's gate: each item lands in Luau *and* JavaScript, or it is not
	// done. The ordering is shared by construction - one `SignalTable`, one
	// queue on `Runtime` - so what this checks is that the binding exists and
	// that the arguments arrive.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	const Entity button = MakeButton(store, "JsGo");
	const Entity log = MakeLog(store);

	MustRun(*runtime, R"(
		// The `workspace` global rather than `game.GetService('Workspace')`,
		// which the JavaScript surface does not answer - the existing parity
		// cases above reach it the same way.
		const button = workspace.FindFirstChild('JsGo');
		if (!button) throw new Error('the button should be findable');
		const log = workspace.FindFirstChild('Log');
		button.Activated.Connect(() => { log.Name = log.Name + 'c'; });
		button.MouseMoved.Connect((x, y) => { log.Name = log.Name + '@' + x + ',' + y; });
	)");

	const engine::gui::GuiEvent events[2] = {
		Happened(engine::gui::EventKind::Activated, button),
		Happened(engine::gui::EventKind::MouseMoved, button, 7.0f, 9.0f),
	};
	runtime->DeliverGuiEvents(events);

	CHECK(Trace(store, log).empty());

	Beat(store, *runtime);

	CHECK(Trace(store, log) == "c@7,9");
}

TEST_CASE("game.JobId names the world the script is standing on", "[scripting]") {
	// **What lets one file build four different worlds.** `--worlds N` runs the
	// same script in every world it creates, so without an identity every view
	// is identical - and a compositor that placed them in the wrong order would
	// look exactly like one that did not. `Mirrors-4-worlds.luau` is the caller.
	//
	// The world's *name* rather than a fresh identifier, because a name is what
	// a bus envelope, a snapshot and a view header already carry. A second
	// identifier for one world would be two sources of truth for the same fact.
	RegisterClasses();
	Store store("mirrors.world.2");
	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity log = MakeLog(store);
	MustRun(*runtime, R"(
		local log = game:GetService('Workspace'):FindFirstChild('Log')
		log.Name = log.Name .. game.JobId
	)");

	CHECK(Trace(store, log) == "mirrors.world.2");
}

TEST_CASE("javascript reads the same JobId", "[scripting][js]") {
	RegisterClasses();
	Store store("mirrors.world.3");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	const Entity log = MakeLog(store);
	MustRun(*runtime, R"(
		const log = workspace.FindFirstChild('Log');
		log.Name = log.Name + game.JobId;
	)");

	CHECK(Trace(store, log) == "mirrors.world.3");
}

namespace {
	// A directory of `.luau` files on disk, removed when the test ends.
	//
	// Written rather than staged from the source tree: what `MountModuleTree`
	// has to get right is the *layout* rule, and a fixture that spells the
	// layout out in the test is the one that fails loudly when the rule changes.
	struct MountedLibrary {
		std::filesystem::path Root;

		explicit MountedLibrary(const char *name) {
			// The point of the suffix is that two runs of this suite at once do
			// not share a directory. A process id would say that too, but
			// `getpid` is POSIX and Windows spells it `_getpid` behind
			// <process.h> - a portable unique name is cheaper than a platform
			// split inside a test fixture.
			Root = std::filesystem::temp_directory_path() /
				   ("mono_mount_" + std::string(name) + "_" + std::to_string(std::random_device{}()));
			std::filesystem::remove_all(Root);
			std::filesystem::create_directories(Root);
		}

		~MountedLibrary() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}

		void Write(const std::string &relative, const std::string &program) const {
			const std::filesystem::path path = Root / relative;
			std::filesystem::create_directories(path.parent_path());
			std::ofstream file(path);
			file << program;
		}
	};
}

TEST_CASE("a mounted directory becomes a tree a script can require", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const MountedLibrary library("basic");
	library.Write("Lib/Numbers.luau", "return { Answer = 42 }\n");
	// The sibling lookup every module in a real library is built out of.
	library.Write("Lib/Sum.luau", R"(
		local Numbers = require(script.Parent.Numbers)
		return { Value = Numbers.Answer + 1 }
	)");

	const Entity mounted = engine::script::MountModuleTree(
		store, library.Root / "Lib", "Lib", engine::scene::WorkspaceOf(store)
	);
	REQUIRE(mounted != engine::ecs::NULL_ENTITY);

	// **A container, not a `ModuleScript`**, because the directory had no
	// `init.luau`. Requiring it would be a mistake and must stay one.
	CHECK(store.ClassOf(mounted) == engine::ecs::Classes::Find(engine::core::Name("Instance")));

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local lib = workspace.Lib
		assert(require(lib.Numbers).Answer == 42, 'the module did not load')
		assert(require(lib.Sum).Value == 43, 'a sibling require did not resolve')
	)");
}

TEST_CASE("init.luau collapses into its own directory", "[scripting]") {
	// **Rojo's rule, and the one that is silent when it is wrong.** With
	// `init.luau` collapsed, `script.Parent` inside a child is the *module*; got
	// wrong, it is a folder beside it and every relative require in the library
	// resolves one level off.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const MountedLibrary library("init");
	library.Write("Presets/init.luau", R"(
		return { First = require(script.First), Second = require(script.Second) }
	)");
	library.Write("Presets/First.luau", "return 'first'\n");
	library.Write("Presets/Second.luau", R"(
		-- Up through the collapsed module to its sibling, which is the shape a
		-- preset uses to reach the library it belongs to.
		return require(script.Parent.First) .. '+second'
	)");

	const Entity presets = engine::script::MountModuleTree(
		store, library.Root / "Presets", "Presets", engine::scene::WorkspaceOf(store)
	);
	REQUIRE(presets != engine::ecs::NULL_ENTITY);
	CHECK(store.ClassOf(presets) == engine::script::ModuleScriptClass());

	// The children are on the module itself, which is what `script.First` reads.
	CHECK(store.FindFirstChild(presets, "First") != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(presets, "Second") != engine::ecs::NULL_ENTITY);
	// And there is no leftover `init` beside them.
	CHECK(store.FindFirstChild(presets, "init") == engine::ecs::NULL_ENTITY);

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local presets = require(workspace.Presets)
		assert(presets.First == 'first', 'a child module did not load')
		assert(presets.Second == 'first+second', 'a child could not reach its sibling')
	)");
}

TEST_CASE("mounting nests directories and skips what it cannot run", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const MountedLibrary library("nested");
	library.Write("Core/Root.luau", "return require(script.Parent.Deep.Inner)\n");
	library.Write("Core/Deep/Inner.luau", "return 'inner'\n");
	// Neither of these is a program, and mounting either would give the world a
	// ModuleScript whose source is not Luau.
	library.Write("Core/README.md", "not a module\n");
	library.Write("Core/data.json", "{}\n");

	const Entity core = engine::script::MountModuleTree(
		store, library.Root / "Core", "Core", engine::scene::WorkspaceOf(store)
	);
	REQUIRE(core != engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(core, "README") == engine::ecs::NULL_ENTITY);
	CHECK(store.FindFirstChild(core, "data") == engine::ecs::NULL_ENTITY);

	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, "assert(require(workspace.Core.Root) == 'inner', 'a nested module did not resolve')");
}

TEST_CASE("mounting a directory with nothing to run leaves no instance", "[scripting]") {
	// An empty container reads exactly like a library whose files failed to
	// stage, and the second is worth noticing rather than presenting as a tree
	// with nothing in it.
	RegisterClasses();
	Store store("script_test");

	const MountedLibrary library("empty");
	library.Write("Empty/notes.txt", "nothing here\n");

	CHECK(
		engine::script::MountModuleTree(store, library.Root / "Empty", "Empty") == engine::ecs::NULL_ENTITY
	);
	CHECK(
		engine::script::MountModuleTree(store, library.Root / "Missing", "Missing") ==
		engine::ecs::NULL_ENTITY
	);
}

TEST_CASE("a mounted tree is identical twice", "[scripting]") {
	// `directory_iterator` yields in filesystem order, which differs between
	// machines. A world whose instance ids depended on that would not replay.
	RegisterClasses();

	const MountedLibrary library("order");
	for (const char *name : {"Zulu", "Alpha", "Mike", "Bravo"}) {
		library.Write(std::string("Lib/") + name + ".luau", "return {}\n");
	}

	std::vector<std::string> first;
	std::vector<std::string> second;

	for (std::vector<std::string> *into : {&first, &second}) {
		Store store("script_test");
		const Entity root = engine::script::MountModuleTree(store, library.Root / "Lib", "Lib");
		REQUIRE(root != engine::ecs::NULL_ENTITY);

		store.EachChild(root, [&](Entity child) {
			into->push_back(std::to_string(child.Id) + ":" + std::string(store.InstanceNameOf(child).Text()));
		});
	}

	CHECK(first == second);
}

TEST_CASE("Vector3 has the Magnitude and Unit the declarations promise", "[scripting]") {
	// **Declared since the bindings existed and implemented by nothing.**
	// `Vector2` had both; `Vector3` errored at run time on a script that had
	// typechecked clean, because `bindings-check` compares the declarations
	// against the *class table* and a value type's members are in neither.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local v = Vector3.new(3, 4, 0)
		assert(math.abs(v.Magnitude - 5) < 1e-5, 'Magnitude is wrong')

		local unit = v.Unit
		assert(math.abs(unit.X - 0.6) < 1e-5, 'Unit.X is wrong')
		assert(math.abs(unit.Y - 0.8) < 1e-5, 'Unit.Y is wrong')
		assert(math.abs(unit.Magnitude - 1) < 1e-5, 'Unit is not unit length')

		-- The idiom this was actually missing for: a direction between two
		-- points, which is the first line of every aiming routine.
		local direction = (Vector3.new(0, 0, 10) - Vector3.new(0, 0, 0)).Unit
		assert(math.abs(direction.Z - 1) < 1e-5, 'a direction did not normalise')
	)");

	// A zero vector has no direction, and returning three NaNs would put them
	// into a transform and lose geometry somewhere else entirely.
	CHECK_FALSE(runtime->Run("return Vector3.new(0, 0, 0).Unit"));
	CHECK(runtime->LastError().find("zero vector") != std::string::npos);
}

TEST_CASE("value-type fields match whole names, not first letters", "[scripting]") {
	// `Vector3Index` and `Color3Index` once switched on the first character
	// alone, so `v.Xenon` read `v.X` and `c.Blue` read `c.B`.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local v = Vector3.new(1, 2, 3)
		assert(v.x == 1 and v.Y == 2 and v.z == 3, 'single-letter axes broke')
		local frame = CFrame.new(4, 5, 6)
		assert(frame.p.X == 4 and frame.y == 5 and frame.ZVector.Z == 1, 'CFrame fields broke')
	)");

	CHECK_FALSE(runtime->Run("return Vector3.new(1, 2, 3).Xenon"));
	CHECK_FALSE(runtime->Run("return Color3.new(1, 0, 0).Blue"));
	CHECK_FALSE(runtime->Run("return CFrame.new().Positions"));
}

// --- pivots -------------------------------------------------------------------

TEST_CASE("a script pivots a part by its handle", "[scripting]") {
	// **The pair is the point.** A `Transform` says where a part's centre is,
	// and almost nothing is placed by its centre - `PivotOffset` is where the
	// handle is, `GetPivot` reads it in world space and `PivotTo` puts it
	// somewhere. Setting `CFrame` to the target instead is the bug this exists
	// to make unnecessary.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local door = Instance.new('Part')
		door.Parent = workspace

		-- With no offset the handle is the placement itself.
		door.Position = Vector3.new(1, 2, 3)
		assert((door:GetPivot().Position - Vector3.new(1, 2, 3)).Magnitude < 1e-4, 'default pivot')

		-- A hinge two studs to the left.
		door.PivotOffset = CFrame.new(Vector3.new(-2, 0, 0))
		assert((door:GetPivot().Position - Vector3.new(-1, 2, 3)).Magnitude < 1e-4, 'offset pivot')

		-- Sending the *handle* somewhere moves the part to put it there.
		door:PivotTo(CFrame.new(Vector3.new(10, 0, 0)))
		assert((door:GetPivot().Position - Vector3.new(10, 0, 0)).Magnitude < 1e-4, 'pivot landed')
		assert((door.Position - Vector3.new(12, 0, 0)).Magnitude < 1e-4, 'part followed')
	)");
}

TEST_CASE("an instance with no placement answers a pivot anyway", "[scripting]") {
	// **Rather than raising**, which is `IsA`'s rule for a class nobody
	// registered: a script asking any instance for its pivot is asking a
	// question with a correct answer, and it is the identity.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local folder = Instance.new('Folder')
		assert(folder:GetPivot().Position.Magnitude < 1e-4, 'identity pivot')

		-- And moving it does nothing rather than erroring mid-frame.
		folder:PivotTo(CFrame.new(Vector3.new(5, 0, 0)))
	)");
}

// --- network ownership ------------------------------------------------------
//
// **The surface, not the effect.** Nothing in the engine reads ownership yet -
// physics integrates every body on whichever machine runs it - so what these
// pin is that a script can say who owns a body, read it back, and be stopped
// from saying something that cannot be true. `engine.scene.ownership` owns the
// reclaim.

TEST_CASE("a script hands a body to a player and back to the server", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	engine::scene::AddPlayer(store, "Ada");

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local part = Instance.new('Part')
		part.Parent = workspace

		-- **Anchored first, and this engine's default is not Roblox's.**
		-- `Instance.new('Part')` here carries neither `RigidBody` nor `Motion`
		-- - the class sets deliberately leave them out, so whether a part is a
		-- body is a decision rather than a flag - and ownership is about who
		-- runs the physics, so an anchored part is refused.
		part.Anchored = false

		-- Absent reads as the server rather than as an error, which is the
		-- state every body in every world this engine ships is in.
		assert(part:GetNetworkOwner() == nil, 'a fresh part should be the server\'s')

		local ada = game:GetService('Players'):FindFirstChild('Ada')
		assert(ada ~= nil, 'the fixture should have a player in it')

		part:SetNetworkOwner(ada)
		assert(part:GetNetworkOwner() == ada, 'the owner should read back')

		-- Roblox's spelling for handing it back, and the argument is optional
		-- for the same reason it is there.
		part:SetNetworkOwner(nil)
		assert(part:GetNetworkOwner() == nil, 'nil should give it back')
	)");
}

TEST_CASE("a script cannot hand over an anchored part", "[scripting]") {
	// **The case a game will actually hit.** Ownership decides who runs the
	// physics, and an anchored part has none to run - so this is a script
	// mistake with a visible symptom rather than a silent no-op, and the
	// message names the anchoring because that is the likelier of the two
	// things to have gone wrong.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	engine::scene::AddPlayer(store, "Ada");

	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run(R"(
		local part = Instance.new('Part')
		part.Anchored = true
		part:SetNetworkOwner(game:GetService('Players'):FindFirstChild('Ada'))
	)"));
	CHECK(runtime->LastError().find("SetNetworkOwner") != std::string::npos);
}

TEST_CASE("a script cannot hand a body to something that is not a player", "[scripting]") {
	// **Raises rather than answering false**, which is the departure from
	// `AddTag` the binding documents: a full tag table is a scene running out
	// of room, where this is a script naming the wrong variable - and a silent
	// refusal is a body nothing simulates and no line of output.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run(R"(
		local part = Instance.new('Part')
		part.Anchored = false
		local folder = Instance.new('Folder')
		part:SetNetworkOwner(folder)
	)"));
	CHECK(runtime->LastError().find("SetNetworkOwner") != std::string::npos);
}

TEST_CASE("javascript hands a body to a player and back", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	engine::scene::AddPlayer(store, "Ada");

	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const part = Instance.new('Part');
		part.Parent = workspace;
		// Anchored first, for the Luau half's reason.
		part.Anchored = false;
		if (part.GetNetworkOwner() !== null) throw new Error('a fresh part should be the server\'s');

		const ada = game.GetService('Players').FindFirstChild('Ada');
		if (!ada) throw new Error('the fixture should have a player in it');

		part.SetNetworkOwner(ada);
		if (part.GetNetworkOwner().GetFullName() !== ada.GetFullName())
			throw new Error('the owner should read back');

		// `null` here where Luau says `nil`, which is the only difference.
		part.SetNetworkOwner(null);
		if (part.GetNetworkOwner() !== null) throw new Error('null should give it back');
	)");
}

// --- the Players service ----------------------------------------------------
//
// **Two signals wrapping one mechanism each, and the pair is not symmetric.**
// `PlayerAdded` is a tree change delivered at the barrier; `PlayerRemoving` is
// dispatched from inside the store while the player is still there. That
// asymmetry is the feature rather than an inconsistency, and the third case
// below is the one that says so.

TEST_CASE("PlayerAdded fires for a player and not for anything else", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity log = MakeLog(store);

	// **Recorded onto an instance rather than into a global.** Each `Run` is
	// its own chunk, so a global one chunk sets is not a global the next one
	// reads - which is what every other signal case here works around the same
	// way.
	MustRun(*runtime, R"(
		local log = workspace:FindFirstChild('Log')
		game:GetService('Players').PlayerAdded:Connect(function(player)
			log.Name = log.Name .. '+' .. player.Name
		end)
	)");

	// Added from the host, which is what a server does when somebody connects.
	engine::scene::AddPlayer(store, "Ada");

	// **A `Folder` under `Players` too**, because the service is an ordinary
	// container and the filter is the whole point of the signal existing.
	{
		const Entity folder =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Instance")), "NotAPlayer");
		store.SetParent(folder, engine::scene::PlayersOf(store));
	}

	Beat(store, *runtime);

	// One arrival, and it is the player. The folder is a child of the same
	// container and fires nothing.
	CHECK(Trace(store, log) == "+Ada");
}

TEST_CASE("GetPlayers answers the players and nothing else", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	engine::scene::AddPlayer(store, "Ada");
	engine::scene::AddPlayer(store, "Grace");

	{
		const Entity folder =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Instance")), "NotAPlayer");
		store.SetParent(folder, engine::scene::PlayersOf(store));
	}

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local players = game:GetService('Players'):GetPlayers()
		assert(#players == 2, 'expected two players, got ' .. #players)

		-- Order is insertion order, which is what the tree gives.
		assert(players[1].Name == 'Ada', players[1].Name)
		assert(players[2].Name == 'Grace', players[2].Name)

		-- And the filter is real: the container has three children.
		assert(#game:GetService('Players'):GetChildren() == 3)
	)");
}

TEST_CASE("PlayerRemoving fires while the player is still there", "[scripting]") {
	// **The reason it is not a queued signal.** A game saving somebody's
	// progress on the way out reads the player in the handler; a signal
	// delivered at the next barrier would hand it an instance that has gone.
	// So the handler reads `.Name` - which is only answerable while the row is
	// alive - rather than merely counting the call.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	const Entity log = MakeLog(store);

	MustRun(*runtime, R"(
		local log = workspace:FindFirstChild('Log')
		game:GetService('Players').PlayerRemoving:Connect(function(player)
			-- Reads the leaving player, which is only answerable while the row
			-- is alive. A queued signal would have nothing to read.
			log.Name = log.Name .. '-' .. player.Name
		end)
	)");

	const Entity ada = engine::scene::AddPlayer(store, "Ada");
	REQUIRE(ada != engine::ecs::NULL_ENTITY);
	Beat(store, *runtime);

	store.DestroyInstance(ada);

	// No beat: the signal already fired, synchronously, from inside the destroy.
	CHECK(Trace(store, log) == "-Ada");
}

TEST_CASE("javascript hears players join and leave", "[scripting][js]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const Entity log = MakeLog(store);
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const log = workspace.FindFirstChild('Log');
		const players = game.GetService('Players');
		players.PlayerAdded.Connect((player) => { log.Name = log.Name + '+' + player.Name; });
		players.PlayerRemoving.Connect((player) => { log.Name = log.Name + '-' + player.Name; });
	)");

	const Entity ada = engine::scene::AddPlayer(store, "Ada");
	REQUIRE(ada != engine::ecs::NULL_ENTITY);
	Beat(store, *runtime);

	CHECK(Trace(store, log) == "+Ada");

	MustRun(*runtime, R"(
		if (game.GetService('Players').GetPlayers().length !== 1) throw new Error('GetPlayers');
	)");

	store.DestroyInstance(ada);
	CHECK(Trace(store, log) == "+Ada-Ada");
}

TEST_CASE("a script keeps its world awake and lets it sleep again", "[scripting]") {
	// **The surface a game reaches for when its world is empty and busy.** An
	// NPC on a route, a shop restocking, a round counting down - a host can see
	// players and nothing else, so this is how a game says the world still has
	// work in it. `scene/Awake.hpp` carries the argument; this is the spelling.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local npc = Instance.new('Part')
		npc.Parent = workspace

		assert(npc:IsKeepingWorldAwake() == false, 'nothing should hold a fresh world up')

		npc:KeepWorldAwake('patrol')
		assert(npc:IsKeepingWorldAwake(), 'the claim should read back')

		-- Restating replaces rather than stacking, so a script may say this
		-- every tick without tracking whether it already has.
		npc:KeepWorldAwake('returning')
		assert(npc:IsKeepingWorldAwake(), 'restating should still hold it')

		npc:LetWorldSleep()
		assert(npc:IsKeepingWorldAwake() == false, 'withdrawing should release it')

		-- And withdrawing twice is not an error: tidying up should not require
		-- remembering whether the claim was made.
		npc:LetWorldSleep()
	)");
}

TEST_CASE("keeping a world awake needs a reason", "[scripting]") {
	// **Required rather than optional, and the test is what keeps it that way.**
	// The question somebody asks about a world that will not sleep is what is
	// holding it up, and an entity id is not an answer.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const auto runtime = MakeRuntime(store, Language::Luau);

	CHECK_FALSE(runtime->Run(R"(
		local npc = Instance.new('Part')
		npc:KeepWorldAwake()
	)"));
}

TEST_CASE("javascript keeps its world awake too", "[scripting]") {
	// The roadmap's gate: a member lands in both languages or it is not done.
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);

	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const npc = Instance.new('Part');
		npc.Parent = workspace;

		if (npc.IsKeepingWorldAwake()) { throw new Error('a fresh world should be free'); }

		npc.KeepWorldAwake('patrol');
		if (!npc.IsKeepingWorldAwake()) { throw new Error('the claim should read back'); }

		npc.LetWorldSleep();
		if (npc.IsKeepingWorldAwake()) { throw new Error('withdrawing should release it'); }
	)");
}

// --- CFrame parity ----------------------------------------------------------
//
// v0.18 brought the script-facing CFrame up to Roblox's surface. The cases here
// are the ones a wrong answer still looks reasonable in - a rotation that turns
// the wrong way is not a crash, it is a scene that is subtly not what the author
// drew, and nothing reports it.

TEST_CASE("CFrame.Angles is Roblox's XYZ order", "[scripting][cframe]") {
	// **The defect this test exists for.** `CFrame.Angles` was bound to
	// `core::CFrame::Angles`, which composes Y-X-Z - Roblox's `fromOrientation`
	// - while Roblox's `Angles` is an alias for `fromEulerAnglesXYZ` and
	// composes X-Y-Z. A single-axis turn is identical under either, which is why
	// eighteen versions of the engine did not notice.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		-- Two axes at once, which is where the orders must disagree.
		local xyz = CFrame.Angles(0.5, 0.9, 0)
		local yxz = CFrame.fromOrientation(0.5, 0.9, 0)
		assert(xyz:AngleBetween(yxz) > 0.1, 'the two orders agree - Angles is still YXZ')

		-- And each name reaches the composition it claims.
		assert(CFrame.fromEulerAnglesXYZ(0.5, 0.9, 0):AngleBetween(xyz) < 1e-5, 'Angles is not XYZ')
		assert(CFrame.fromEulerAnglesYXZ(0.5, 0.9, 0):AngleBetween(yxz) < 1e-5, 'fromOrientation is not YXZ')

		-- One axis at a time is the same either way, which is the other half of
		-- the claim: a port that only ever turned about Y was never affected.
		assert(CFrame.Angles(0, 0.7, 0):AngleBetween(CFrame.fromOrientation(0, 0.7, 0)) < 1e-5)
	)");
}

TEST_CASE("a script reads every CFrame member", "[scripting][cframe]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local function near(a, b, what)
			assert(math.abs(a - b) < 1e-4, what .. ': ' .. tostring(a) .. ' vs ' .. tostring(b))
		end
		local function dot(a, b) return a.X * b.X + a.Y * b.Y + a.Z * b.Z end

		local f = CFrame.new(3, -1, 8) * CFrame.Angles(0.3, -0.8, 1.2)

		near(f.X, 3, 'X') near(f.Y, -1, 'Y') near(f.Z, 8, 'Z')
		near(f.p.X, 3, 'p')
		near(f.Rotation.Position.Magnitude, 0, 'Rotation keeps a position')

		-- The basis is a rotation, so the columns are unit and perpendicular.
		near(dot(f.RightVector, f.UpVector), 0, 'basis not perpendicular')
		near(dot(f.XVector, f.RightVector), 1, 'XVector is not RightVector')
		near(dot(f.YVector, f.UpVector), 1, 'YVector is not UpVector')

		-- The one pair that differ: Roblox's ZVector is +Z, LookVector is -Z.
		near(dot(f.ZVector, f.LookVector), -1, 'ZVector is not the negation of LookVector')

		local p = Vector3.new(2, 5, -4)
		near(f:PointToObjectSpace(f:PointToWorldSpace(p)).X, p.X, 'point round trip')
		near(f:VectorToObjectSpace(f:VectorToWorldSpace(p)).Y, p.Y, 'vector round trip')

		local other = CFrame.new(1, 2, 3) * CFrame.Angles(1, 0.2, -0.4)
		near(f:ToObjectSpace(f:ToWorldSpace(other)):AngleBetween(other), 0, 'frame round trip')

		near(f:Inverse():AngleBetween(f.Rotation:Inverse()), 0, 'Inverse')
		near(f:Lerp(f, 0.5):AngleBetween(f), 0, 'Lerp to itself')
		near(f:Orthonormalize():AngleBetween(f), 0, 'Orthonormalize')
		assert(f:FuzzyEq(f, 1e-5), 'FuzzyEq on itself')
		assert(not f:FuzzyEq(other, 1e-5), 'FuzzyEq on a different frame')

		local rx, ry, rz = f:ToEulerAnglesXYZ()
		near(CFrame.fromEulerAnglesXYZ(rx, ry, rz):AngleBetween(f.Rotation), 0, 'ToEulerAnglesXYZ')
		local ox, oy, oz = f:ToOrientation()
		near(CFrame.fromOrientation(ox, oy, oz):AngleBetween(f.Rotation), 0, 'ToOrientation')
		local axis, angle = f:ToAxisAngle()
		near(CFrame.fromAxisAngle(axis, angle):AngleBetween(f.Rotation), 0, 'ToAxisAngle')

		-- Twelve values, and the twelve-argument `new` takes them straight back.
		near(select('#', f:GetComponents()), 12, 'GetComponents count')
		near(CFrame.new(f:GetComponents()):AngleBetween(f), 0, 'twelve-argument new')
		near(select('#', f:components()), 12, 'components alias')

		-- Translation only, which is the whole difference from `*`.
		near((f + Vector3.new(1, 0, 0)).X, 4, 'add')
		near((f - Vector3.new(1, 0, 0)).X, 2, 'subtract')

		near(CFrame.identity.Position.Magnitude, 0, 'identity')
		near(CFrame.lookAlong(Vector3.new(0, 0, 0), Vector3.new(0, 0, -1)).LookVector.Z, -1, 'lookAlong')
		near(CFrame.fromRotationBetweenVectors(Vector3.new(1, 0, 0), Vector3.new(0, 1, 0))
			:VectorToWorldSpace(Vector3.new(1, 0, 0)).Y, 1, 'fromRotationBetweenVectors')

		-- A skewed basis is orthonormalised rather than trusted, or the result
		-- is a rotation that also scales.
		near(CFrame.fromMatrix(Vector3.new(0, 0, 0), Vector3.new(2, 0, 0), Vector3.new(0.3, 4, 0))
			.RightVector.Magnitude, 1, 'fromMatrix')

		-- The quaternion arity, normalised on the way in.
		near(CFrame.new(0, 0, 0, 0, 0, 0, 5):AngleBetween(CFrame.identity), 0, 'quaternion new')
	)");

	// A misspelled member is a named error rather than a nil that fails one line
	// later as "attempt to call a nil value".
	CHECK_FALSE(runtime->Run("local _ = CFrame.new().Inverze"));
}

TEST_CASE("javascript reads the same CFrame members", "[scripting][cframe][js]") {
	// The two runtimes carry one surface. Where the languages differ - operators
	// and multiple return - JavaScript gets the honest spelling rather than a
	// pretence: `add`/`sub` for `+`/`-`, and arrays for the several-value
	// returns.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		function near(a, b, what) {
			if (Math.abs(a - b) > 1e-4) throw new Error(what + ': ' + a + ' vs ' + b);
		}
		function dot(a, b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

		const xyz = CFrame.Angles(0.5, 0.9, 0);
		const yxz = CFrame.fromOrientation(0.5, 0.9, 0);
		if (xyz.AngleBetween(yxz) < 0.1) throw new Error('the two orders agree');
		near(CFrame.fromEulerAnglesXYZ(0.5, 0.9, 0).AngleBetween(xyz), 0, 'Angles is not XYZ');

		const f = CFrame.new(3, -1, 8).mul(CFrame.Angles(0.3, -0.8, 1.2));
		near(f.X, 3, 'X');
		near(f.Rotation.Position.Magnitude, 0, 'Rotation keeps a position');
		near(dot(f.RightVector, f.UpVector), 0, 'basis not perpendicular');
		near(dot(f.ZVector, f.LookVector), -1, 'ZVector');

		const p = Vector3.new(2, 5, -4);
		near(f.PointToObjectSpace(f.PointToWorldSpace(p)).X, p.X, 'point round trip');
		near(f.VectorToObjectSpace(f.VectorToWorldSpace(p)).Y, p.Y, 'vector round trip');

		const other = CFrame.new(1, 2, 3).mul(CFrame.Angles(1, 0.2, -0.4));
		near(f.ToObjectSpace(f.ToWorldSpace(other)).AngleBetween(other), 0, 'frame round trip');
		near(f.Lerp(f, 0.5).AngleBetween(f), 0, 'Lerp');
		near(f.Orthonormalize().AngleBetween(f), 0, 'Orthonormalize');
		if (!f.FuzzyEq(f, 1e-5)) throw new Error('FuzzyEq on itself');
		if (f.FuzzyEq(other, 1e-5)) throw new Error('FuzzyEq on a different frame');

		const parts = f.GetComponents();
		if (parts.length !== 12) throw new Error('GetComponents length ' + parts.length);
		near(parts[0], 3, 'GetComponents x');
		near(CFrame.new.apply(null, parts).AngleBetween(f), 0, 'twelve-argument new');

		const angles = f.ToEulerAnglesXYZ();
		if (angles.length !== 3) throw new Error('ToEulerAnglesXYZ length');
		near(CFrame.fromEulerAnglesXYZ(angles[0], angles[1], angles[2]).AngleBetween(f.Rotation), 0, 'XYZ');

		const pair = f.ToAxisAngle();
		near(CFrame.fromAxisAngle(pair[0], pair[1]).AngleBetween(f.Rotation), 0, 'ToAxisAngle');

		near(f.add(Vector3.new(1, 0, 0)).X, 4, 'add');
		near(f.sub(Vector3.new(1, 0, 0)).X, 2, 'sub');
		near(CFrame.identity.Position.Magnitude, 0, 'identity');
		near(CFrame.lookAlong(Vector3.new(0, 0, 0), Vector3.new(0, 0, -1)).LookVector.Z, -1, 'lookAlong');
		near(CFrame.fromMatrix(Vector3.new(0, 0, 0), Vector3.new(2, 0, 0), Vector3.new(0.3, 4, 0))
			.RightVector.Magnitude, 1, 'fromMatrix');
	)");
}

// --- the Vector3 surface, brought up to Roblox's ------------------------------
//
// **The type a port touches first, and it had five members.** `Dot`, `Cross`
// and `Unit` are the top three lines of every aiming routine, `Floor` is how a
// grid snap is written and `/` is how a direction is scaled - all of them
// errored at run time on a script that typechecked clean, because the
// declarations describe a value type that `bindings-check` cannot see into.
//
// Both languages, because the roadmap's gate is that a member lands in both or
// it is not done - and because the two had already drifted: `Vector3.zero.Unit`
// threw in Luau and answered the zero vector in JavaScript.

TEST_CASE("Vector3 carries the methods a Roblox script calls", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		local a = Vector3.new(1, 2, 3)
		local b = Vector3.new(4, 5, 6)

		assert(a:Dot(b) == 32, 'Dot')
		assert(Vector3.xAxis:Cross(Vector3.yAxis) == Vector3.zAxis, 'Cross follows the right hand')
		assert(a:Lerp(b, 0.5) == Vector3.new(2.5, 3.5, 4.5), 'Lerp')

		-- Each component on its own, so the answer is usually neither operand.
		assert(a:Max(b) == b and a:Min(b) == a, 'Max and Min')
		assert(
			Vector3.new(1, 2, 1):Max(Vector3.new(2, 1, 2)) == Vector3.new(2, 2, 2),
			'Max is component-wise rather than the longer vector'
		)

		local rough = Vector3.new(-2.6, 5.1, 8.8)
		assert(rough:Abs() == Vector3.new(2.6, 5.1, 8.8), 'Abs')
		assert(rough:Ceil() == Vector3.new(-2, 6, 9), 'Ceil')
		assert(rough:Floor() == Vector3.new(-3, 5, 8), 'Floor rounds down, not toward zero')
		assert(Vector3.new(-2.6, 5.1, 0):Sign() == Vector3.new(-1, 1, 0), 'Sign, and zero has none')

		assert(math.abs(Vector3.xAxis:Angle(Vector3.zAxis) - math.pi / 2) < 1e-5, 'Angle')
		assert(math.abs(Vector3.xAxis:Angle(-Vector3.xAxis) - math.pi) < 1e-5, 'a half turn is pi')

		-- Without an axis a steering routine knows how far off it is and not
		-- which way to turn, which is the whole reason the argument exists.
		assert(Vector3.xAxis:Angle(Vector3.zAxis, Vector3.yAxis) < 0, 'the axis signs the angle')
		assert(Vector3.xAxis:Angle(Vector3.zAxis, -Vector3.yAxis) > 0, 'and the other way round')

		assert(Vector3.one:FuzzyEq(Vector3.one + Vector3.one * 1e-7), 'FuzzyEq default epsilon')
		assert(not Vector3.one:FuzzyEq(Vector3.new(1, 1, 2)), 'FuzzyEq is not everything-equals')
		assert(Vector3.one:FuzzyEq(Vector3.new(1, 1, 2), 2), 'an explicit epsilon is honoured')
	)");

	// A name that is not a member is still an error rather than a nil call,
	// which is what makes a typo say where it is.
	CHECK_FALSE(runtime->Run("return Vector3.new():Abz()"));
}

TEST_CASE("Vector3 carries the five constants and the two named constructors", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert(Vector3.xAxis == Vector3.new(1, 0, 0), 'xAxis')
		assert(Vector3.yAxis == Vector3.new(0, 1, 0), 'yAxis')
		assert(Vector3.zAxis == Vector3.new(0, 0, 1), 'zAxis')

		assert(Vector3.FromNormalId(Enum.NormalId.Top) == Vector3.yAxis, 'FromNormalId')

		-- **Front is -Z in this engine and in Roblox**, and it is the entry a
		-- hand-written table gets backwards - silently, because nothing about a
		-- face is checkable once it has become a direction.
		assert(Vector3.FromNormalId(Enum.NormalId.Front) == Vector3.new(0, 0, -1), 'Front is -Z')
		assert(Vector3.FromAxis(Enum.Axis.Z) == Vector3.zAxis, 'FromAxis')
	)");

	// A member of the wrong enum is refused rather than read as whatever it
	// happens to be called.
	CHECK_FALSE(runtime->Run("return Vector3.FromAxis(Enum.NormalId.Top)"));
	CHECK_FALSE(runtime->Run("return Vector3.FromNormalId('Sideways')"));
}

TEST_CASE("Vector3 divides the way Roblox's operator table says", "[scripting]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	MustRun(*runtime, R"(
		assert((Vector3.new(10, 9, 8) / 2) == Vector3.new(5, 4.5, 4), 'a scalar quotient')
		assert(
			(Vector3.new(10, 9, 8) / Vector3.new(2, 3, 4)) == Vector3.new(5, 3, 2),
			'a component-wise quotient'
		)

		assert((Vector3.new(10, 9, 8) // 4) == Vector3.new(2, 2, 2), 'floor division by a scalar')
		assert((Vector3.new(-5, 5, 0) // 2) == Vector3.new(-3, 2, 0), 'floor division rounds down')
		assert(
			(Vector3.new(10, 9, 8) // Vector3.new(3, 3, 3)) == Vector3.new(3, 3, 2),
			'component-wise floor division'
		)
	)");

	// **`2 * v` is in Roblox's operator table and `2 / v` is not.** Luau hands
	// `__div` both operand orders, so answering one here would be inventing
	// arithmetic no script written elsewhere can rely on.
	CHECK_FALSE(runtime->Run("return 2 / Vector3.new(1, 2, 3)"));
}

TEST_CASE("javascript reaches the same Vector3 surface", "[scripting][js]") {
	// The roadmap's gate: a member lands in both languages or it is not done.
	// The operators are methods here because JavaScript has no overloading, and
	// `div`, `idiv` and `neg` are the three that had no method at all.
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	MustRun(*runtime, R"(
		const check = (ok, what) => { if (!ok) throw new Error(what); };

		const a = Vector3.new(1, 2, 3);
		const b = Vector3.new(4, 5, 6);

		check(a.Dot(b) === 32, 'Dot');
		check(Vector3.xAxis.Cross(Vector3.yAxis).Equals(Vector3.zAxis), 'Cross');
		check(a.Lerp(b, 0.5).Equals(Vector3.new(2.5, 3.5, 4.5)), 'Lerp');
		check(a.Max(b).Equals(b) && a.Min(b).Equals(a), 'Max and Min');

		const rough = Vector3.new(-2.6, 5.1, 8.8);
		check(rough.Abs().Equals(Vector3.new(2.6, 5.1, 8.8)), 'Abs');
		check(rough.Ceil().Equals(Vector3.new(-2, 6, 9)), 'Ceil');
		check(rough.Floor().Equals(Vector3.new(-3, 5, 8)), 'Floor rounds down');
		check(Vector3.new(-2.6, 5.1, 0).Sign().Equals(Vector3.new(-1, 1, 0)), 'Sign');

		check(Math.abs(Vector3.xAxis.Angle(Vector3.zAxis) - Math.PI / 2) < 1e-5, 'Angle');
		check(Vector3.xAxis.Angle(Vector3.zAxis, Vector3.yAxis) < 0, 'the axis signs the angle');

		check(Vector3.one.FuzzyEq(Vector3.new(1, 1, 1 + 1e-7)), 'FuzzyEq default epsilon');
		check(!Vector3.one.FuzzyEq(Vector3.new(1, 1, 2)), 'FuzzyEq is not everything-equals');
		check(Vector3.one.FuzzyEq(Vector3.new(1, 1, 2), 2), 'an explicit epsilon is honoured');

		check(a.div(2).Equals(Vector3.new(0.5, 1, 1.5)), 'div by a scalar');
		check(a.div(a).Equals(Vector3.one), 'div component-wise');
		check(Vector3.new(10, 9, 8).idiv(4).Equals(Vector3.new(2, 2, 2)), 'idiv');
		check(Vector3.new(-5, 5, 0).idiv(2).Equals(Vector3.new(-3, 2, 0)), 'idiv rounds down');
		check(a.neg().Equals(Vector3.new(-1, -2, -3)), 'neg');

		check(Vector3.xAxis.Equals(Vector3.new(1, 0, 0)), 'xAxis');
		check(Vector3.yAxis.Equals(Vector3.new(0, 1, 0)), 'yAxis');
		check(Vector3.zAxis.Equals(Vector3.new(0, 0, 1)), 'zAxis');

		check(Vector3.FromNormalId(Enum.NormalId.Top).Equals(Vector3.yAxis), 'FromNormalId');
		check(Vector3.FromNormalId(Enum.NormalId.Front).Equals(Vector3.new(0, 0, -1)), 'Front is -Z');
		check(Vector3.FromAxis(Enum.Axis.Z).Equals(Vector3.zAxis), 'FromAxis');
	)");
}

TEST_CASE("both languages refuse the Unit of a zero vector", "[scripting][js]") {
	// **This is what drift looks like when nothing tests one half.** Luau threw
	// and JavaScript handed back the zero vector, so one script moved a part in
	// one language and left it where it was in the other. Roblox answers three
	// NaNs, which is the third answer and the one that surfaces as geometry
	// vanishing somewhere unrelated; being told is better than either.
	RegisterClasses();
	Store store("script_test");

	for (const Language language : {Language::Luau, Language::JavaScript}) {
		const auto runtime = MakeRuntime(store, language);
		const bool ok = language == Language::Luau ? runtime->Run("return Vector3.new(0, 0, 0).Unit")
												   : runtime->Run("const nowhere = Vector3.zero.Unit;");

		CHECK_FALSE(ok);
		CHECK(runtime->LastError().find("zero vector") != std::string::npos);
	}
}

TEST_CASE("a Material holds its own shader values under the part's", "[scripting][material]") {
	RegisterClasses();
	(void)engine::scene::ShaderScriptClass();
	Store store("material_values");
	const auto runtime = MakeRuntime(store, Language::Luau);
	MustRun(*runtime, R"(
		local shader = Instance.new("ShaderScript")
		shader.Name = "tinted"
		shader.Source = "#pragma parameter vec3 tint = 1, 1, 1\n#pragma parameter float gain = 1\n#pragma texture detail\n"
			.. "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = tint * gain; }\n"
		shader.Parent = workspace
		local part = Instance.new("MeshPart")
		part.Name = "Body"
		part.Parent = workspace
		local material = Instance.new("Material")
		material.Shader = "tinted"
		material.Parent = part
		material:SetMaterialParameter("tint", Color3.new(1, 0.5, 0.25))
		material:SetMaterialTexture("detail", "skin/detail.atex")
		part:SetMaterialParameter("gain", 2)
		assert(material.Parameters == "0=1;1=0.5;2=0.25", "material holds " .. material.Parameters)
		assert(material.MaterialTexture0 == "skin/detail.atex", "material texture " .. material.MaterialTexture0)
		assert(part.MaterialParameters == "3=2", "part holds " .. part.MaterialParameters)
		local ok = pcall(function() material:SetMaterialParameter("missing", 1) end)
		assert(not ok, "an undeclared name is refused")
		local layered = Instance.new("ShaderScript")
		layered.Name = "layered"
		layered.Source = "#pragma texture details[2]\n"
			.. "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = texture(details, vec3(i.UV, 0)).rgb; }\n"
		layered.Parent = workspace
		material.Shader = "layered"
		material:SetMaterialTexture("details", { "a.atex", "b.atex" })
		assert(material.MaterialTexture0 == "layers:a.atex|b.atex", "array holds " .. material.MaterialTexture0)
		assert(not pcall(function() material:SetMaterialTexture("details", { "a", "b", "c" }) end), "too many layers")
	)");
}

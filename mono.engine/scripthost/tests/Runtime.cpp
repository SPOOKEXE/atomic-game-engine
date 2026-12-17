#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

TEST_SUITE_ID("engine.scripthost.runtime")
// A script's whole vocabulary is the class tree and the property surface, so a
// change to either has to re-run this.
TEST_DEPENDS("engine.scene.part")

using Catch::Approx;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::Bounds;
using engine::scene::Collider;
using engine::scene::PartClass;
using engine::scene::RigidBody;
using engine::scene::Transform;
using engine::scene::Visual;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::RuntimeLimits;

namespace {
	// Registers the class tree, which is what `Instance.new` resolves against.
	// A `Store` is not movable, so this is a call rather than a factory.
	void RegisterClasses() {
		engine::scene::EnsureClassTree();
	}

	// The one part a script made, found by walking rather than by being handed
	// a handle - so these tests assert on the world and not on the binding's
	// own bookkeeping.
	Entity OnlyPart(Store &store) {
		Entity found = engine::ecs::NULL_ENTITY;
		store.Each<const Transform, const Bounds>([&](Entity entity, const Transform &, const Bounds &) {
			found = entity;
		});
		return found;
	}
}

TEST_CASE("runtime identities are nonzero, stable, and process-monotonic", "[script][runtime]") {
	RegisterClasses();
	Store luauStore("runtime_identity_luau");
	Store javascriptStore("runtime_identity_javascript");
	const auto luau = MakeRuntime(luauStore, Language::Luau);
	const auto javascript = MakeRuntime(javascriptStore, Language::JavaScript);

	const uint64_t luauIdentity = luau->Identity();
	const uint64_t javascriptIdentity = javascript->Identity();
	CHECK(luauIdentity != 0);
	CHECK(javascriptIdentity > luauIdentity);
	CHECK(luau->Identity() == luauIdentity);
	CHECK(javascript->Identity() == javascriptIdentity);
}

TEST_CASE("VM memory snapshots preserve each adapter's measurement basis", "[script][runtime][memory]") {
	RegisterClasses();
	Store luauStore("memory_luau");
	Store javascriptStore("memory_javascript");
	const auto luau = MakeRuntime(luauStore, Language::Luau);
	const auto javascript = MakeRuntime(javascriptStore, Language::JavaScript);

	const auto before = luau->MemorySnapshot();
	REQUIRE(before.Basis == engine::script::VmMemoryBasis::RequestedBytes);
	REQUIRE(before.GrowthBytes.has_value());
	REQUIRE(before.GrowthOps.has_value());
	luau->BeginMemoryWindow();
	const auto window = luau->MemorySnapshot();
	REQUIRE(window.PeakLiveBytes.has_value());
	CHECK(*window.PeakLiveBytes == window.LiveBytes);
	CHECK(window.GrowthBytes == before.GrowthBytes);
	CHECK(window.GrowthOps == before.GrowthOps);
	REQUIRE(luau->Run("local b = buffer.create(65536) assert(buffer.len(b) == 65536)"));
	const auto grown = luau->MemorySnapshot();
	REQUIRE(grown.GrowthBytes.has_value());
	REQUIRE(grown.GrowthOps.has_value());
	CHECK(*grown.GrowthBytes >= *before.GrowthBytes + 65536);
	CHECK(*grown.GrowthOps > *before.GrowthOps);
	CHECK(*grown.PeakLiveBytes >= window.LiveBytes);
	luau->BeginMemoryWindow();
	const auto reset = luau->MemorySnapshot();
	CHECK(reset.PeakLiveBytes == reset.LiveBytes);
	CHECK(reset.GrowthBytes == grown.GrowthBytes);
	CHECK(reset.GrowthOps == grown.GrowthOps);

	const auto js = javascript->MemorySnapshot();
	CHECK(js.Basis == engine::script::VmMemoryBasis::QuickJsChargedBytes);
	CHECK(js.LiveBytes > 0);
	CHECK_FALSE(js.PeakLiveBytes.has_value());
	CHECK_FALSE(js.GrowthBytes.has_value());
	CHECK_FALSE(js.GrowthOps.has_value());
}

TEST_CASE("a chunk runs, or reports its syntax error rather than throwing, in both languages", "[script]") {
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Store store("script_test");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime->Which() == language);

		REQUIRE(runtime->Run("print('hello')"));
		CHECK(runtime->LastError().empty());

		CHECK_FALSE(runtime->Run(language == Language::Luau ? "this is not luau" : "function ( {"));
		CHECK_FALSE(runtime->LastError().empty());
	}
}

TEST_CASE(
	"a script makes a drawable Part and writes it through the descriptor table, in both languages", "[script]"
) {
	// Round-tripped inside the VM and then read from the world, so this covers
	// both directions of the marshalling and the conversions underneath. Each
	// language makes one part in its own world and the two are asserted alike,
	// because the point of two VMs over one binding surface is that neither
	// language is the real one.
	//
	// **Degrees and radians are Roblox's own split, reproduced deliberately.**
	// `CFrame.Angles` takes radians and `Orientation` reads degrees; radians
	// anywhere in the `Orientation` chain reads 0.785 instead of 45, and degrees
	// in `CFrame.Angles` makes every `math.rad(90)` 57 times too small. A
	// `Position` write keeps the rotation.
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Store store("script_test");
		const auto runtime = MakeRuntime(store, language);

		const bool ran = runtime->Run(
			language == Language::Luau ? R"(
			local part = Instance.new('Part')
			part.Name = 'Orbiter'
			assert(part.Name == 'Orbiter', part.Name)

			part.CFrame = CFrame.Angles(0, math.rad(90), 0)
			assert(math.abs(part.Orientation.Y - 90) < 0.01, 'got ' .. tostring(part.Orientation.Y))
			part.Orientation = Vector3.new(0, 45, 0)
			assert(math.abs(part.Orientation.Y - 45) < 0.01, 'got ' .. tostring(part.Orientation.Y))
			part.Position = Vector3.new(1, 2, 3)
			assert(math.abs(part.Orientation.Y - 45) < 0.01, 'rotation was lost')
			assert(part.Position.X == 1, 'position')

			part.Size = Vector3.new(4, 6, 8)
			assert(part.Size.X == 4 and part.Size.Y == 6 and part.Size.Z == 8, 'size')
			part.Color = Color3.fromRGB(255, 128, 0)
			part.Visible = false
			assert(part.Visible == false, 'visible')
			part.Anchored = false
			assert(part.Anchored == false, 'anchored')
		)"
									   : R"(
			const part = Instance.new('Part');
			part.Name = 'Orbiter';
			if (part.Name !== 'Orbiter') throw new Error(part.Name);

			part.CFrame = CFrame.Angles(0, Math.PI / 2, 0);
			if (Math.abs(part.Orientation.Y - 90) > 0.01) throw new Error('got ' + part.Orientation.Y);
			part.Orientation = Vector3.new(0, 45, 0);
			if (Math.abs(part.Orientation.Y - 45) > 0.01) throw new Error('got ' + part.Orientation.Y);
			part.Position = Vector3.new(1, 2, 3);
			if (Math.abs(part.Orientation.Y - 45) > 0.01) throw new Error('rotation was lost');
			if (part.Position.X !== 1) throw new Error('position');

			part.Size = Vector3.new(4, 6, 8);
			if (part.Size.X !== 4 || part.Size.Y !== 6 || part.Size.Z !== 8) throw new Error('size');
			part.Color = Color3.fromRGB(255, 128, 0);
			part.Visible = false;
			if (part.Visible !== false) throw new Error('visible');
			part.Anchored = false;
			if (part.Anchored !== false) throw new Error('anchored');
		)"
		);
		INFO(runtime->LastError());
		REQUIRE(ran);

		const Entity part = OnlyPart(store);
		REQUIRE(part != engine::ecs::NULL_ENTITY);

		// Not a scripting-only object: an instance of the class the C++ path
		// creates, with the same components. `CollectInstances` matches on
		// <Transform, PreviousTransform, Bounds, Visual>, and a part missing the
		// previous transform is a complete part the renderer silently skips.
		CHECK(store.IsA(part, PartClass()));
		CHECK(store.Get<engine::scene::PreviousTransform>(part) != nullptr);
		REQUIRE(store.Get<Visual>(part) != nullptr);

		CHECK(store.Get<Transform>(part)->Frame.Position.X == Approx(1.0f));
		CHECK(store.Get<Transform>(part)->Frame.Position.Z == Approx(3.0f));

		// Half of four, because `Size` is a full extent over a stored half. A
		// binding that passed the number straight through would read 4 here.
		CHECK(store.Get<Bounds>(part)->HalfExtent.X == Approx(2.0f));
		CHECK(store.Get<Collider>(part)->Extent.X == Approx(2.0f));

		// `fromRGB` takes 0-255; a margin of one step of eight bits.
		CHECK(store.Get<Visual>(part)->Tint.R == Approx(1.0f).margin(0.01));
		CHECK(store.Get<Visual>(part)->Tint.G == Approx(0.5f).margin(0.01));
		CHECK(store.Get<Visual>(part)->Tint.B == Approx(0.0f).margin(0.01));
		CHECK_FALSE(store.Get<Visual>(part)->Visible);

		// Unanchoring moves the entity into the archetype that carries a body.
		CHECK(store.Get<RigidBody>(part) != nullptr);
	}
}

TEST_CASE("a script is refused what the surface does not declare, in both languages", "[script]") {
	// Naming the problem beats a silent nil or a silent write: a script that
	// gets nil back fails one line later, somewhere that says nothing about the
	// cause, and a plain table or object would accept any assignment.
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Store store("script_test");
		const auto runtime = MakeRuntime(store, language);
		const bool luau = language == Language::Luau;

		CHECK_FALSE(runtime->Run("Instance.new('Sausage')"));
		CHECK(runtime->LastError().find("Sausage") != std::string::npos);

		// `Reflectance` is a real Roblox property this engine has no field for.
		// The JavaScript prototype carries exactly the declared properties and
		// the object is sealed, so the write raises there too.
		CHECK_FALSE(runtime->Run("Instance.new('Part').Reflectance = 0.5"));
		// Luau names the property; QuickJS refuses the write to a sealed object
		// as "object is not extensible", which names nothing.
		INFO(runtime->LastError());
		CHECK(runtime->LastError().find(luau ? "Reflectance" : "not extensible") != std::string::npos);

		// Color3 and Vector3 are three floats each. Without the userdata tag or
		// the class id this would write a colour into a position and look almost
		// plausible.
		CHECK_FALSE(runtime->Run("Instance.new('Part').Position = Color3.new(1, 0, 0)"));

		// And a declared property is genuinely there, so this covers both sides
		// of the same boundary.
		const bool declared = runtime->Run(
			luau ? "local part = Instance.new('Part') part.Transparency = 0.5\n"
				   "assert(math.abs(part.Transparency - 0.5) < 1e-6, 'Transparency did not round-trip')"
				 : "{ const part = Instance.new('Part'); part.Transparency = 0.5;"
				   " if (Math.abs(part.Transparency - 0.5) > 1e-6) throw new Error('round trip'); }"
		);
		INFO(runtime->LastError());
		CHECK(declared);

		// **A script has no route to another world.** `workspace` is this
		// world's, and there is no `game.Workspaces` and no `GetWorld`; `game`
		// refusing an unknown name outright is also what Roblox does, and is
		// stronger than a nil that reads like a member that happens to be unset.
		if (luau) {
			CHECK_FALSE(runtime->Run("return game.GetWorld"));
			CHECK_FALSE(runtime->Run("return game.Workspaces"));
		}
	}
}

TEST_CASE("the sandbox reaches no environment, no machine clock and frozen globals", "[script]") {
	RegisterClasses();
	Store store("script_test");

	// Luau's `os` reads the machine's clock, which is what makes a run stop
	// replaying. Asserted rather than assumed, because `luaL_openlibs` would
	// have opened it: the engine's has no `getenv`, `exit` or `remove`. One
	// script rewriting the environment the next one runs in is what the frozen
	// globals prevent.
	const auto luau = MakeRuntime(store, Language::Luau);
	REQUIRE(luau->Run("assert(debug.getregistry == nil and debug.getupvalue == nil, 'debug reaches in')"));
	REQUIRE(luau->Run("assert(os.getenv == nil and os.exit == nil, 'Luau os is reachable')"));
	REQUIRE(luau->Run("assert(type(os.clock) == 'function', 'the engine os is missing')"));
	CHECK_FALSE(luau->Run("math.floor = function() return 0 end"));

	// `Date` is JavaScript's wall clock, one intrinsic call away from existing.
	const auto javascript = MakeRuntime(store, Language::JavaScript);
	REQUIRE(javascript->Run("if (typeof Date !== 'undefined') throw new Error('Date is reachable');"));
}

TEST_CASE("a replica keeps local creation separate from adopted writes", "[script]") {
	RegisterClasses();
	Store store("script_test");
	engine::scene::InstallServices(store);
	const Entity part = engine::scene::MakePart(store, engine::scene::PartDesc{});
	REQUIRE(part != engine::ecs::NULL_ENTITY);
	REQUIRE(store.SetInstanceName(part, "Authority"));
	REQUIRE(store.SetParent(part, engine::scene::WorkspaceOf(store)));
	store.SetAdoptOnly(true);
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime->Run(R"(
		local part = Instance.new('Part', workspace)
		part.Name = 'Local'
		part.Position = Vector3.new(1, 2, 3)
	)"));
	const Entity local = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Local");
	REQUIRE(local != engine::ecs::NULL_ENTITY);
	CHECK(Store::IsPredicted(local));
	CHECK_FALSE(runtime->Run("workspace.Authority.Position = Vector3.new(9, 9, 9)"));
	CHECK(store.Get<Transform>(part)->Frame.Position == engine::core::Vector3{});
}

TEST_CASE("a promise resolves inside the call that started it", "[script][js]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::JavaScript);

	// **The microtask queue is the host's**, so a reaction runs before `Run`
	// returns rather than at some later point nobody chose. A pending job left
	// outstanding here would be work crossing a tick boundary.
	REQUIRE(runtime->Run(R"(
		let built = null;
		Promise.resolve().then(() => {
			built = Instance.new('Part');
			built.Size = Vector3.new(2, 2, 2);
		});
	)"));

	const Entity part = OnlyPart(store);
	REQUIRE(part != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Bounds>(part)->HalfExtent.X == Approx(1.0f));
}

// --- what bounds one call ---------------------------------------------------
//
// Rule 5: work inside a tick may be parallel, work across ticks may not. A
// script that can run forever inside one tick has taken the tick boundary away,
// and both ways of arranging that are here - a queue that refills itself, and a
// budget asked for a second time.

namespace {
	// Kills the process if the scope it guards has not ended in time.
	//
	// **A wall clock in the test and nowhere near the engine.** What the cases
	// below check is counted and deterministic; this only decides how a
	// regression presents. Without it an unbounded drain hangs the whole suite
	// with no output, which is the least useful failure a test can produce.
	//
	// Only the timer moves off-thread. The guarded VM call retains ownership
	// of its store, with no concurrent access or handoff for the watchdog.
	//
	// Aborts rather than failing: the guarded thread is still inside a VM, so
	// there is nothing to unwind to and nothing to report from.
	class Watchdog {
	  public:
		explicit Watchdog(std::chrono::seconds limit)
			: Timer([this, limit] {
				  std::unique_lock<std::mutex> held(Gate);
				  if (Woken.wait_for(held, limit, [this] { return Done; })) {
					  return;
				  }
				  std::fputs("the script host did not return: a call into a VM is unbounded\n", stderr);
				  std::fflush(stderr);
				  std::abort();
			  }) {}

		~Watchdog() {
			{
				const std::lock_guard<std::mutex> held(Gate);
				Done = true;
			}
			Woken.notify_all();
			Timer.join();
		}

		Watchdog(const Watchdog &) = delete;
		Watchdog &operator=(const Watchdog &) = delete;

	  private:
		std::mutex Gate;
		std::condition_variable Woken;
		bool Done = false;
		std::thread Timer;
	};

	// A microtask that queues a microtask. The queue never empties.
	constexpr const char *ENDLESS_MICROTASKS = R"(
		const again = () => { Promise.resolve().then(again); };
		again();
	)";
}

TEST_CASE("an endless microtask queue is cut off in a call and in a beat", "[script][js]") {
	RegisterClasses();

	// The step budget cannot see this and no smaller one would: QuickJS polls
	// the interrupt handler once per ten thousand safepoints, and each of these
	// jobs is a handful of them. Measured against the vendored VM, the drain
	// reached 52 million jobs and 31,201 polls in two minutes - so the default
	// step budget of 200 million polls would be spent some time in the next
	// twenty years, and the queue is not draining in the meantime.
	//
	// **The default job bound as well as a small one**: a default large enough to
	// be indistinguishable from no bound would leave every real program in the
	// state this case exists to rule out.
	for (const bool defaulted : {false, true}) {
		INFO((defaulted ? "default job budget" : "job budget 4096"));
		Store store("script_test");
		RuntimeLimits limits;
		if (!defaulted) {
			limits.JobBudget = 4096;
		}
		const auto runtime = MakeRuntime(store, Language::JavaScript, limits);

		bool ran = true;
		{
			const Watchdog watchdog(std::chrono::seconds(60));
			ran = runtime->Run(ENDLESS_MICROTASKS);
		}

		CHECK_FALSE(ran);
		CHECK(runtime->LastError().find("microtask budget") != std::string::npos);
	}

	// The beat drains too, so the same queue can hang the same host from the
	// other entry point. Two beats, because the bound has to hold on each one
	// rather than only on the first - the queue is still full when the second
	// starts, which is what makes the cost per tick the thing that is bounded.
	Store store("script_test");
	RuntimeLimits limits;
	limits.JobBudget = 4096;
	const auto runtime = MakeRuntime(store, Language::JavaScript, limits);
	REQUIRE(runtime->Run(R"(
		const again = () => { Promise.resolve().then(again); };
		RunService.Heartbeat.Connect(() => { again(); });
	)"));

	bool first = true;
	bool second = true;
	{
		const Watchdog watchdog(std::chrono::seconds(60));
		first = runtime->Heartbeat(0.016f);
		second = runtime->Heartbeat(0.016f);
	}

	CHECK_FALSE(first);
	CHECK_FALSE(second);
}

TEST_CASE(
	"a step budget cuts off an endless loop once and keeps what it counted, in both languages", "[script]"
) {
	RegisterClasses();
	Store store("script_test");

	// Counted rather than timed. A wall-clock deadline would make whether a
	// script finished depend on how busy the machine was, and a recording would
	// then replay differently on a slower one.
	//
	// **The script that used the most is the one a profile panel is opened to
	// find**, so the count survives the budget it blew rather than being zeroed
	// on the trip.
	RuntimeLimits luauLimits;
	luauLimits.StepBudget = 100000;
	const auto luau = MakeRuntime(store, Language::Luau, luauLimits);
	CHECK_FALSE(luau->Run("while true do end"));
	CHECK(luau->LastError().find("step budget") != std::string::npos);
	CHECK(luau->StepsTaken() >= luauLimits.StepBudget);

	// **Spent once, not once per pcall.** A counter zeroed when it trips hands
	// the next `pcall` a whole fresh budget, so this script would catch five
	// refusals and finish - a script running as long as it likes, one trip at a
	// time. A budget spent once refuses the first loop and every safepoint after.
	const auto caught = MakeRuntime(store, Language::Luau, luauLimits);
	bool ran = true;
	{
		const Watchdog watchdog(std::chrono::seconds(60));
		ran = caught->Run(R"(
			for attempt = 1, 5 do
				pcall(function() while true do end end)
			end
		)");
	}
	CHECK_FALSE(ran);
	CHECK(caught->LastError().find("step budget") != std::string::npos);

	// A far smaller number, because one QuickJS step is ten thousand safepoints
	// and a hundred thousand of them is a spin measured in seconds. The claim is
	// that the figure exists and moves, not that it matches Luau's.
	RuntimeLimits jsLimits;
	jsLimits.StepBudget = 200;
	const auto javascript = MakeRuntime(store, Language::JavaScript, jsLimits);
	const uint64_t before = javascript->StepsTaken();
	CHECK_FALSE(javascript->Run("while (true) {}"));
	CHECK(javascript->StepsTaken() >= before + jsLimits.StepBudget);
}

TEST_CASE("the language is chosen by extension", "[script][js]") {
	CHECK(engine::script::LanguageOf("scene.luau") == Language::Luau);
	CHECK(engine::script::LanguageOf("scene.lua") == Language::Luau);
	CHECK(engine::script::LanguageOf("/a/b/scene.js") == Language::JavaScript);
	CHECK(engine::script::LanguageOf("scene.ts") == Language::JavaScript);

	// Neither extension. Luau rather than a refusal, because failing a file for
	// its name says nothing about what is in it.
	CHECK(engine::script::LanguageOf("scene") == Language::Luau);
}

// --- RunService.Heartbeat ---------------------------------------------------
//
// The difference between a scene format and a scripting layer. Without a beat,
// the most a script can do is describe a world and hand it to a C++ system to
// animate.

TEST_CASE("a script animates through Heartbeat, in both languages", "[script]") {
	// A beat with no connections is the ordinary case for a scene that only
	// describes, and must not be a failure a host has to special-case. Once a
	// handler is connected nothing moves until the world beats, which is the
	// point: connecting registers behaviour, it does not run it.
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Store store("script_test");
		const auto runtime = MakeRuntime(store, language);
		CHECK(runtime->Heartbeat(0.016f));

		REQUIRE(runtime->Run(
			language == Language::Luau ? R"(
			local part = Instance.new('Part')
			local travelled = 0
			RunService.Heartbeat:Connect(function(delta)
				travelled += delta
				part.Position = Vector3.new(travelled, 0, 0)
			end)
		)"
									   : R"(
			const part = Instance.new('Part');
			let travelled = 0;
			RunService.Heartbeat.Connect((delta) => {
				travelled += delta;
				part.Position = Vector3.new(travelled, 0, 0);
			});
		)"
		));

		const Entity part = OnlyPart(store);
		REQUIRE(part != engine::ecs::NULL_ENTITY);
		CHECK(store.Get<Transform>(part)->Frame.Position.X == Approx(0.0f));

		REQUIRE(runtime->Heartbeat(0.5f));
		CHECK(store.Get<Transform>(part)->Frame.Position.X == Approx(0.5f));

		REQUIRE(runtime->Heartbeat(0.25f));
		CHECK(store.Get<Transform>(part)->Frame.Position.X == Approx(0.75f));
	}
}

TEST_CASE("one raising connection does not stop the others", "[script]") {
	RegisterClasses();
	Store store("script_test");
	const auto runtime = MakeRuntime(store, Language::Luau);

	REQUIRE(runtime->Run(R"(
		local part = Instance.new('Part')
		RunService.Heartbeat:Connect(function() error('first') end)
		RunService.Heartbeat:Connect(function() part.Size = Vector3.new(6, 6, 6) end)
	)"));

	// The beat reports the failure and still runs what came after it. A script
	// that threw once must not silently stop everything registered later - the
	// symptom, half a scene animating, points nowhere near the cause.
	CHECK_FALSE(runtime->Heartbeat(0.016f));
	CHECK_FALSE(runtime->LastError().empty());

	const Entity part = OnlyPart(store);
	REQUIRE(part != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Bounds>(part)->HalfExtent.X == Approx(3.0f));
}

// --- the Roblox surface -----------------------------------------------------
//
// A script that reads like Roblox needs the idioms Roblox scripts are built
// out of. These are the ones the ring scene uses.

TEST_CASE("CFrame composes left to right", "[script]") {
	RegisterClasses();
	Store store("script_test");

	// `a * b` in Luau. Turning a quarter circle about Y and then stepping five
	// units along local X puts the part on the Z axis, not the X axis - which
	// is the whole reason an orbit needs no sine and no cosine.
	const auto luau = MakeRuntime(store, Language::Luau);
	REQUIRE(luau->Run(R"(
		local part = Instance.new('Part')
		part.CFrame = CFrame.Angles(0, math.rad(90), 0) * CFrame.new(5, 0, 0)
	)"));

	Entity part = OnlyPart(store);
	REQUIRE(part != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Transform>(part)->Frame.Position.X == Approx(0.0f).margin(1.0e-3));
	CHECK(store.Get<Transform>(part)->Frame.Position.Z == Approx(-5.0f).margin(1.0e-3));
}

TEST_CASE("workspace is an instance in the world", "[script]") {
	RegisterClasses();
	Store store("test.world");
	const auto runtime = MakeRuntime(store, Language::Luau);

	// **The inverse of what this asserted before v0.7, deliberately.**
	// `workspace` used to stand for the world itself, so it had the world's
	// name and `part.Parent = workspace` meant "a root of this world". A world
	// now holds a real `Workspace` service and the two were collapsed into it -
	// see `script/LuauBindings.hpp` on `OpenWorkspace`. It is an ordinary instance:
	// it has a class, a name of its own, and a place in the tree.
	REQUIRE(runtime->Run(R"(
		assert(typeof(workspace) == 'Instance', typeof(workspace))
		assert(workspace.Name == 'Workspace', workspace.Name)
		assert(workspace:IsA('Workspace'))

		local part = Instance.new('Part')
		part.Parent = workspace

		-- Read back as the same value, not a second object that behaves alike.
		assert(part.Parent == workspace, 'Parent did not round-trip')
		assert(part:IsDescendantOf(workspace), 'not in the scene')
	)"));

	// It is reached by the same name from `game`, and it is the same instance
	// rather than a second handle onto it.
	REQUIRE(runtime->Run("assert(game.Workspace == workspace)"));
	REQUIRE(runtime->Run("assert(game:GetService('Workspace') == workspace)"));

	// The part, the Workspace, its Terrain and camera, the seventeen other
	// services `InstallServices` puts in every world, and `ChatService`'s
	// General and System channels. A phantom row
	// standing for the world is exactly what there is still none of -
	// `workspace` names something that was already there.
	//
	// The count moves whenever a service is added, and it is written out rather
	// than derived on purpose: a service arriving without somebody noticing is
	// exactly what this number is here to make impossible.
	size_t instances = 0;
	store.Each<const engine::ecs::InstanceClass>([&](Entity, const engine::ecs::InstanceClass &) {
		instances++;
	});
	CHECK(instances == 23);
	const Entity terrain = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Terrain");
	REQUIRE(terrain != engine::ecs::NULL_ENTITY);
	CHECK(store.ClassOf(terrain) == engine::ecs::Classes::Find(engine::core::Name("Terrain")));
	const Entity camera = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Camera");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);
	CHECK(store.ClassOf(camera) == engine::scene::WorldCameraClass());
}

// **The rule the render gate rests on**, stated from the script side: an
// instance with no parent is not in the scene. Until v0.7 there was no way to
// say that at all - a null parent meant "a root of this world", which was drawn.
TEST_CASE("Parent places an instance in the tree and nil takes it out, in both languages", "[script]") {
	RegisterClasses();
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		Store store("test.world");
		const auto runtime = MakeRuntime(store, language);

		// `game:GetService` answers the same object as the global, either way
		// round: two objects for one service would be two things to keep in step.
		//
		// An orphan is listed by no walk of the tree, which is what makes it
		// usable as data: a template, a marker, a thing a script holds and never
		// shows. A part under a part is a real edge in the hierarchy. JavaScript
		// gets `nil` as a global aliasing `null`, because a Roblox author writes
		// `part.Parent = nil`, and it detaches in both.
		const bool ran = runtime->Run(
			language == Language::Luau ? R"(
			assert(game:GetService('RunService') == RunService, 'two RunServices')

			local part = Instance.new('Part')
			assert(part.Parent == nil, 'a new instance is parented to nothing')
			assert(not part:IsDescendantOf(workspace), 'an orphan is not in the scene')
			for _, child in workspace:GetChildren() do
				assert(child ~= part, 'an orphan was listed')
			end

			part.Parent = workspace
			assert(part.Parent == workspace, 'Parent did not round-trip')
			assert(part:IsDescendantOf(workspace), 'not in the scene')

			local child = Instance.new('Part')
			child.Parent = part
			assert(child.Parent.Name == 'Part', child.Parent.Name)
			assert(child:IsDescendantOf(workspace), 'a grandchild is not in the scene')

			part.Parent = nil
			assert(part.Parent == nil, 'nil detaches')
			assert(not child:IsDescendantOf(workspace), 'the subtree stayed in the scene')
		)"
									   : R"(
			if (game.GetService('RunService') !== RunService) throw new Error('two RunServices');
			if (nil !== null) throw new Error('nil is not null');

			const part = Instance.new('Part');
			if (part.Parent !== null) throw new Error('a new instance is parented to nothing');
			if (part.IsDescendantOf(workspace)) throw new Error('an orphan is not in the scene');
			for (const child of workspace.GetChildren()) {
				if (child.Equals(part)) throw new Error('an orphan was listed');
			}

			part.Parent = workspace;
			if (part.Parent !== workspace) throw new Error('Parent did not round-trip');
			if (!part.IsDescendantOf(workspace)) throw new Error('not in the scene');

			const child = Instance.new('Part');
			child.Parent = part;
			if (child.Parent.Name !== 'Part') throw new Error(child.Parent.Name);
			if (!child.IsDescendantOf(workspace)) throw new Error('a grandchild is not in the scene');

			part.Parent = nil;
			if (part.Parent !== null) throw new Error('nil detaches');
			if (child.IsDescendantOf(workspace)) throw new Error('the subtree stayed in the scene');
		)"
		);
		INFO(runtime->LastError());
		CHECK(ran);
	}
}

TEST_CASE("Color3 reads and writes HSV and hex in both languages", "[script]") {
	RegisterClasses();
	Store store("script_test");

	REQUIRE(MakeRuntime(store, Language::Luau)->Run(R"(
		local orange = Color3.fromHSV(30 / 360, 1, 1)
		assert(orange:ToHex() == 'ff8000', orange:ToHex())
		local h, s, v = orange:ToHSV()
		assert(math.abs(h - 30 / 360) < 1e-4 and s == 1 and v == 1, `{h} {s} {v}`)
		local h2 = Color3.toHSV(orange)
		assert(h2 == h)
		assert(Color3.fromHex('#FF8000') == Color3.fromHex('ff8000'))
		assert(Color3.fromHex('0f0') == Color3.new(0, 1, 0))
		assert(not pcall(Color3.fromHex, 'nope'))
		local grey = Color3.new(0, 0, 0):Lerp(Color3.new(1, 1, 1), 0.5)
		assert(grey.R == 0.5 and grey:ToHex() == '808080', grey:ToHex())
	)"));

	REQUIRE(MakeRuntime(store, Language::JavaScript)->Run(R"(
		const orange = Color3.fromHSV(30 / 360, 1, 1);
		if (orange.ToHex() !== 'ff8000') throw new Error(orange.ToHex());
		const [h, s, v] = orange.ToHSV();
		if (Math.abs(h - 30 / 360) > 1e-4 || s !== 1 || v !== 1) throw new Error(`${h} ${s} ${v}`);
		if (Color3.toHSV(orange)[0] !== h) throw new Error('toHSV');
		if (!Color3.fromHex('#FF8000').Equals(Color3.fromHex('ff8000'))) throw new Error('hex case');
		if (!Color3.fromHex('0f0').Equals(Color3.new(0, 1, 0))) throw new Error('short hex');
		let refused = false;
		try { Color3.fromHex('nope'); } catch (e) { refused = true; }
		if (!refused) throw new Error('bad hex accepted');
		const grey = Color3.new(0, 0, 0).Lerp(Color3.new(1, 1, 1), 0.5);
		if (grey.R !== 0.5 || grey.ToHex() !== '808080') throw new Error(grey.ToHex());
	)"));
}

// --- the Universe's services ------------------------------------------------
//
// `game` is the universe and `workspace` is the world a script runs on. A
// script holds one `Store` and no binding hands it another, so the only way out
// of a world is a service that sits in the universe - which is rule 3 expressed
// as an API: nothing crossing a world boundary is a pointer.

TEST_CASE("a publish crosses from one world to another", "[script]") {
	RegisterClasses();

	// `Universe::Tick` dispatches its worlds through `Jobs`, so the pool has to
	// be up. Owned here rather than assumed: whether some earlier suite left
	// one running is not something this test gets to depend on.
	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(2);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	} pool;

	// Two worlds in one universe, which is the arrangement the whole design is
	// for. Neither script can see the other's store.
	engine::world::Universe universe;

	engine::world::WorldSettings sending;
	sending.Name = engine::core::Name("test.sender");
	engine::world::WorldSettings listening;
	listening.Name = engine::core::Name("test.listener");

	const engine::world::WorldId sender = universe.Create(sending);
	const engine::world::WorldId listener = universe.Create(listening);
	REQUIRE(sender.IsValid());
	REQUIRE(listener.IsValid());

	std::unique_ptr<engine::script::Runtime> speaker;
	std::unique_ptr<engine::script::Runtime> hearer;

	universe.Enter(listener, [&](Store &store) {
		hearer = MakeRuntime(store, Language::Luau);
		// The subscriber writes into the *world* rather than into a global.
		// Each chunk runs on its own sandboxed thread - one script cannot see
		// another's globals, which is deliberate - so the world is the only
		// place an assertion from C++ could read either way. It is also the
		// stronger claim: the message did not merely arrive, it changed
		// something.
		REQUIRE(hearer->Run(R"(
			MessagingService:SubscribeAsync('test.topic', function(message, topic)
				local marker = Instance.new('Part')
				marker.Name = message .. '/' .. topic
			end)
		)"));
	});

	// A subscription takes effect at the next barrier, so a message sent in the
	// same tick is not received - the honest answer, since the subscription did
	// not exist when it was sent.
	universe.Tick(1.0f / 60.0f);

	universe.Enter(sender, [&](Store &store) {
		speaker = MakeRuntime(store, Language::Luau);
		REQUIRE(speaker->Run("MessagingService:PublishAsync('test.topic', 'hello')"));
	});

	// The barrier that carries it across.
	universe.Tick(1.0f / 60.0f);

	bool received = false;
	universe.Enter(listener, [&](Store &store) {
		// Did the engine carry it? Checked apart from the binding so a failure
		// says which half is wrong.
		CHECK(engine::world::Postbox(store).Deliveries().size() == 1);

		hearer->Heartbeat(1.0f / 60.0f);

		store.Each<const engine::ecs::InstanceName>([&](Entity, const engine::ecs::InstanceName &name) {
			received = received || name.Value == engine::core::Name("hello/test.topic");
		});
	});

	// The message crossed a world boundary as bytes, which is the only way
	// anything crosses one.
	CHECK(received);

	// Torn down before the universe that owns the stores they point at.
	speaker.reset();
	hearer.reset();
}

TEST_CASE("TeleportService moves a player between two worlds", "[script]") {
	// **The bus operation that names a world, end to end.** `BusKind::Teleport`,
	// `Postbox::Teleport` and the router's delivery have all existed since v0.2
	// - and no script could reach any of it, and `PumpDeliveries` dropped every
	// arrival on the floor because it only ever looked for `Messaging`. So the
	// crossing worked and nothing could ask for one or notice one.
	//
	// Three claims, and each fails differently on its own:
	//
	//   * the player leaves the world they were in, or they are in two places;
	//   * the player arrives in the destination *with a body*, rebuilt from
	//     that world's own class table rather than carried across;
	//   * the data arrives with them, which is the only thing besides a name
	//     that crosses at all.
	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(2);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	} pool;

	engine::world::Universe universe;

	engine::world::WorldSettings lobbySettings;
	lobbySettings.Name = engine::core::Name("test.lobby");
	engine::world::WorldSettings arenaSettings;
	arenaSettings.Name = engine::core::Name("test.arena");

	const engine::world::WorldId lobby = universe.Create(lobbySettings);
	const engine::world::WorldId arena = universe.Create(arenaSettings);
	REQUIRE(lobby.IsValid());
	REQUIRE(arena.IsValid());

	std::unique_ptr<engine::script::Runtime> lobbyScripts;
	std::unique_ptr<engine::script::Runtime> arenaScripts;

	// Both worlds furnished, because a `Player` is a child of the `Players`
	// service - an unfurnished destination takes nobody, quietly, which is the
	// placeholder case and not this one.
	universe.Enter(lobby, [&](Store &store) {
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(store);
		lobbyScripts = MakeRuntime(store, Language::Luau);
	});
	universe.Enter(arena, [&](Store &store) {
		engine::scene::InstallServices(store);
		arenaScripts = MakeRuntime(store, Language::Luau);
	});

	Entity traveller;
	universe.Enter(lobby, [&](Store &store) {
		traveller = engine::scene::AddPlayer(store, "Wanderer");
		REQUIRE(traveller != engine::ecs::NULL_ENTITY);
		REQUIRE(engine::scene::LoadCharacter(store, traveller) != engine::ecs::NULL_ENTITY);

		REQUIRE(lobbyScripts->Run(R"(
			local player = game:GetService('Players'):FindFirstChild('Wanderer')
			TeleportService:Teleport('test.arena', player, { Score = 7 })
		)"));

		// **Still here until the destination has them**, so a misspelt place or
		// a full one costs a notice rather than a player who exists nowhere.
		CHECK(store.Alive(traveller));
		CHECK(engine::script::IsTeleporting(store, traveller));
	});

	// The barrier that carries it across.
	universe.Tick(1.0f / 60.0f);

	Entity arrived;
	universe.Enter(arena, [&](Store &store) {
		// Did the engine carry it? Checked apart from the binding, so a failure
		// says which half is wrong.
		REQUIRE(engine::world::Postbox(store).Deliveries().size() == 1);

		// **The arrival is admitted by the engine rather than by a script**, and
		// no longer by a *runtime* either - who is in a game is the host's
		// business, and a teleport that only worked in games whose author had
		// written a handler would be a feature with a footnote.
		//
		// **It used to be the Luau pump, and that was the footnote.** A
		// destination is chosen by a script in another world, so a world can be
		// somebody's destination without running a line of code: the studio's
		// unplayed second scene, a world whose scripts are JavaScript, a room
		// furnished by C++. Every one of them took the payload into its inbox
		// and left it there, and the traveller was destroyed in the world they
		// left and never built in the one they went to. `AdmitTeleports` is a
		// system on every world now, and this call is that system's body.
		CHECK(engine::script::AdmitTeleports(store) == 1);

		arrived = store.FindFirstChild(engine::scene::PlayersOf(store), "Wanderer");
		REQUIRE(arrived != engine::ecs::NULL_ENTITY);

		// **With a body, built here.** No entity crossed: this character is the
		// arena's own rows from the arena's own class table, which is what lets
		// two worlds disagree about what a `Player` is made of.
		const Entity character = engine::scene::CharacterOf(store, arrived);
		REQUIRE(character != engine::ecs::NULL_ENTITY);
		CHECK(store.Get<engine::scene::Character>(character) != nullptr);
	});

	// The barrier that carries the arena's answer back.
	universe.Tick(1.0f / 60.0f);
	universe.Enter(lobby, [&](Store &store) {
		// The first pass hears that the arena has them and the second lets go.
		engine::script::SettleTeleports(store);
		CHECK(store.Alive(traveller));
		engine::script::SettleTeleports(store);
		CHECK_FALSE(store.Alive(traveller));

		// **And their body with them, which is the half a screenshot notices.**
		// A `Player` is a row in a service and a character is a model in the
		// workspace; destroying the first and leaving the second is a body
		// standing in a world nobody is in, walking nowhere, for ever. It is
		// also what makes a round trip look like it duplicates people: one in
		// the world you left and one in the world you arrived in.
		CHECK(
			store.FindFirstChild(engine::scene::WorkspaceOf(store), "Wanderer") == engine::ecs::NULL_ENTITY
		);
	});

	// And the data came with them. Read through the same call a game would use,
	// which needs a `LocalPlayer` - the whole point of the name is that it is
	// nil on a server.
	universe.Enter(arena, [&](Store &store) {
		store.SetResource(engine::scene::LocalPlayer{arrived});
		REQUIRE(arenaScripts->Run(R"(
			local data = TeleportService:GetLocalPlayerTeleportData()
			local marker = Instance.new('Part')
			marker.Name = 'score:' .. tostring(data.Score)
		)"));

		bool found = false;
		store.Each<const engine::ecs::InstanceName>([&](Entity, const engine::ecs::InstanceName &name) {
			found = found || name.Value == engine::core::Name("score:7");
		});
		CHECK(found);
	});

	lobbyScripts.reset();
	arenaScripts.reset();
}

TEST_CASE("a world with no scripts still takes somebody in", "[script][teleport]") {
	// **The case that made an immersive cross-world portal delete you.** A
	// destination is chosen by a script in *another* world, so a world can be
	// somebody's destination without containing a line of code: the studio's
	// second scene, which is furnished but not being played; a world whose
	// scripts are JavaScript; a room built entirely by C++.
	//
	// Admitting an arrival used to happen inside the Luau runtime's own delivery
	// pump. So all three took the payload into their inbox and left it there -
	// and the source world had already destroyed the player, because only the
	// source world can. The traveller existed nowhere, the host that follows
	// them searched every world and found nobody, and the client was dropped as
	// lost. The portal drew the far room live the whole time, because a picture
	// is a draw list and needs no runtime.
	//
	// **Driven through the scheduler rather than by calling the function**, so
	// what is pinned is the wiring as well as the arithmetic:
	// `RegisterTeleportAdmission` is what every host installs and this is the
	// only test that proves it runs.
	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(2);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	} pool;

	engine::world::Universe universe;

	engine::world::WorldSettings fromSettings;
	fromSettings.Name = engine::core::Name("test.scripted");
	engine::world::WorldSettings toSettings;
	toSettings.Name = engine::core::Name("test.quiet");

	const engine::world::WorldId from = universe.Create(fromSettings);
	const engine::world::WorldId to = universe.Create(toSettings);
	REQUIRE(from.IsValid());
	REQUIRE(to.IsValid());

	std::unique_ptr<engine::script::Runtime> scripts;

	universe.Enter(from, [&](Store &store) {
		engine::scene::RegisterSceneClasses();
		engine::scene::InstallServices(store);
		scripts = MakeRuntime(store, Language::Luau);
	});

	// **The destination has services and a scheduler and no runtime at all.**
	// That is the whole point of the case: nothing here can run a line of Luau,
	// and somebody still has to be able to arrive.
	//
	// **Registered twice, deliberately.** `ecs::Scheduler` does not dedupe by
	// name, and a host that installs this once through a shared per-world call
	// and once beside its own systems is not hypothetical - the studio did
	// exactly that, and every arrival was admitted twice: two `Player` rows and
	// two characters per crossing, one adopted by the play link and one orphan
	// nobody drives, one more of them on every teleport. What stops it is that
	// the admitter *takes* what it admits out of the inbox, so the second copy
	// finds an empty list. This is the case that says so.
	universe.Enter(to, [&](Store &store, engine::ecs::Scheduler &systems) {
		engine::scene::InstallServices(store);
		engine::script::RegisterTeleportAdmission(systems);
		engine::script::RegisterTeleportAdmission(systems);
	});

	Entity traveller;
	universe.Enter(from, [&](Store &store, engine::ecs::Scheduler &systems) {
		engine::script::RegisterTeleportAdmission(systems);
		traveller = engine::scene::AddPlayer(store, "Wanderer");
		REQUIRE(traveller != engine::ecs::NULL_ENTITY);
		REQUIRE(engine::scene::LoadCharacter(store, traveller) != engine::ecs::NULL_ENTITY);

		REQUIRE(scripts->Run(R"(
			local player = game:GetService('Players'):FindFirstChild('Wanderer')
			TeleportService:Teleport('test.quiet', player, { Score = 7 })
		)"));
	});

	// One tick carries it across the barrier and the next runs the destination's
	// systems over what arrived. **Two, because the delivery lands in the inbox
	// at the barrier and `PreSimulation` has already run by then** - which is
	// the same one-tick gap `studio::PlayLink::Missing` exists to wait out. The
	// other two bring the answer back and take the player out of here.
	for (int tick = 0; tick < 4; tick++)
		universe.Tick(1.0f / 60.0f);
	universe.Enter(from, [&](Store &store) { CHECK_FALSE(store.Alive(traveller)); });

	universe.Enter(to, [&](Store &store) {
		const Entity arrived = store.FindFirstChild(engine::scene::PlayersOf(store), "Wanderer");
		REQUIRE(arrived != engine::ecs::NULL_ENTITY);

		// With a body, built from this world's own class table - the same
		// guarantee a scripted destination gives, from a world that cannot run
		// a script to give it.
		CHECK(engine::scene::CharacterOf(store, arrived) != engine::ecs::NULL_ENTITY);

		// **Exactly one of them**, which is the half two registrations exist to
		// test. A second `Player` of the same name is one nothing claims and
		// nobody drives, and the character under it stands in the world for
		// ever.
		size_t people = 0;
		store.EachChild(engine::scene::PlayersOf(store), [&people](Entity) { people++; });
		CHECK(people == 1);

		size_t bodies = 0;
		store.EachChild(engine::scene::WorkspaceOf(store), [&](Entity child) {
			bodies += store.InstanceNameOf(child) == engine::core::Name("Wanderer") ? 1u : 0u;
		});
		CHECK(bodies == 1);
	});

	scripts.reset();
}

TEST_CASE("runtime heartbeat follows serialized store handoffs between threads", "[script][thread-handoff]") {
	RegisterClasses();
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		INFO(static_cast<int>(language));
		Store store("script_thread_handoff");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime->Run(
			language == Language::Luau ? R"(
			local marker = Instance.new('Part')
			marker.Name = 'ThreadMarker'
			local beats = 0
			RunService.Heartbeat:Connect(function()
				beats += 1
				marker.Size = Vector3.new(beats, 2 * beats, 3)
				marker.Position = Vector3.new(0, beats, 0)
			end)
		)"
									   : R"(
			const marker = Instance.new('Part');
			marker.Name = 'ThreadMarker';
			let beats = 0;
			RunService.Heartbeat.Connect(() => {
				beats += 1;
				marker.Size = Vector3.new(beats, 2 * beats, 3);
				Promise.resolve().then(() => { marker.Position = Vector3.new(0, beats, 0); });
			});
		)"
		));
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		const auto caller = std::this_thread::get_id();
		std::array<std::thread::id, 2> workers{};
		std::array<bool, 2> beatOk{};
		std::array<std::string, 2> errors{};
		bool recursionRefused = false;
		bool recovered = false;
		std::string recursionError;
		// The first worker stays alive while the second runs, proving distinct
		// stacks while every VM entry remains serialized by get().
		auto first = std::async(std::launch::async, [&] {
			store.BindToCallingThread();
			workers[0] = std::this_thread::get_id();
			beatOk[0] = runtime->Heartbeat(1.0f / 60.0f);
			errors[0] = runtime->LastError();
			auto second = std::async(std::launch::async, [&] {
				store.BindToCallingThread();
				workers[1] = std::this_thread::get_id();
				beatOk[1] = runtime->Heartbeat(1.0f / 60.0f);
				errors[1] = runtime->LastError();
				recursionRefused = !runtime->Run(
					language == Language::Luau ? R"(
					local function deep(n)
						if n == 0 then return 0 end
						return 1 + deep(n - 1)
					end
					deep(100000)
				)"
											   : R"(
					function deep(n) { return n === 0 ? 0 : 1 + deep(n - 1); }
					deep(100000);
				)"
				);
				recursionError = runtime->LastError();
				recovered = runtime->Run(
					language == Language::Luau ? "assert(3 + 4 == 7)"
											   : "if (3 + 4 !== 7) throw new Error('arithmetic');"
				);
			});
			second.get();
		});
		try {
			first.get();
		} catch (...) {
			store.BindToCallingThread();
			throw;
		}
		store.BindToCallingThread();
		CHECK(workers[0] != caller);
		CHECK(workers[1] != caller);
		CHECK(workers[0] != workers[1]);
		INFO(errors[0]);
		CHECK(beatOk[0]);
		INFO(errors[1]);
		CHECK(beatOk[1]);
		INFO(recursionError);
		CHECK(recursionRefused);
		CHECK(recursionError.find("stack") != std::string::npos);
		CHECK(recovered);
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		const auto marker = store.FindFirstRoot("ThreadMarker");
		REQUIRE(marker != engine::ecs::NULL_ENTITY);
		CHECK(store.Get<Bounds>(marker)->HalfExtent == engine::core::Vector3(2, 4, 1.5f));
		CHECK(store.Get<Transform>(marker)->Frame.Position.Y == Approx(4));
	}
}

TEST_CASE(
	"native removal enters a migrated VM before its worker script system", "[script][thread-handoff][jobs]"
) {
	RegisterClasses();
	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(2);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	} pool;
	if (engine::parallel::Jobs::PinnedWorkerCount() == 0 || engine::parallel::ForceSerialCompute())
		SKIP("actual assigned worker execution is unavailable on this host");
	const auto caller = std::this_thread::get_id();
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		INFO(static_cast<int>(language));
		engine::world::UniverseSettings settings;
		settings.WorldParallelFloorMilliseconds = 0;
		engine::world::Universe universe(settings);
		engine::world::WorldSettings scriptedSettings;
		scriptedSettings.Name = engine::core::Name("worker.scripted");
		engine::world::WorldSettings neighborSettings;
		neighborSettings.Name = engine::core::Name("worker.neighbor");
		const auto scripted = universe.Create(scriptedSettings);
		REQUIRE(scripted.IsValid());
		REQUIRE(universe.Create(neighborSettings).IsValid());
		std::unique_ptr<engine::script::Runtime> runtime;
		Entity marker{};
		Entity victim{};
		std::thread::id removalThread;
		std::thread::id heartbeatThread;
		bool heartbeatOk = false;
		std::string heartbeatError;
		REQUIRE(universe.Enter(scripted, [&](Store &store, engine::ecs::Scheduler &systems) {
			runtime = MakeRuntime(store, language);
			REQUIRE(runtime->Run(
				language == Language::Luau ? R"(
				local marker = Instance.new('Part')
				marker.Name = 'NativeMarker'
				marker.Size = Vector3.new(2, 2, 2)
				local watched = Instance.new('Folder')
				watched.Name = 'Watched'
				local victim = Instance.new('Part')
				victim.Name = 'Victim'
				victim.Parent = watched
				watched.DescendantRemoving:Connect(function(leaving)
					if leaving.Name == 'Victim' then marker.Size = Vector3.new(2, 4, 2) end
				end)
				local beats = 0
				RunService.Heartbeat:Connect(function()
					beats += 1
					marker.Position = Vector3.new(beats, 0, 0)
				end)
			)"
										   : R"(
				const marker = Instance.new('Part');
				marker.Name = 'NativeMarker';
				marker.Size = Vector3.new(2, 2, 2);
				const watched = Instance.new('Folder');
				watched.Name = 'Watched';
				const victim = Instance.new('Part');
				victim.Name = 'Victim';
				victim.Parent = watched;
				watched.DescendantRemoving.Connect((leaving) => {
					if (leaving.Name === 'Victim') marker.Size = Vector3.new(2, 4, 2);
				});
				let beats = 0;
				RunService.Heartbeat.Connect(() => {
					beats += 1;
					marker.Position = Vector3.new(beats, 0, 0);
				});
			)"
			));
			marker = store.FindFirstRoot("NativeMarker");
			const auto watched = store.FindFirstRoot("Watched");
			REQUIRE(watched != engine::ecs::NULL_ENTITY);
			victim = store.FindFirstChild(watched, "Victim");
			REQUIRE(victim != engine::ecs::NULL_ENTITY);
			systems.Add("native-removal", engine::ecs::Phase::Input, [&](Store &owned) {
				removalThread = std::this_thread::get_id();
				owned.DestroyInstance(victim);
			});
			systems.Add("script-heartbeat", engine::ecs::Phase::Simulation, [&](Store &) {
				heartbeatThread = std::this_thread::get_id();
				heartbeatOk = runtime->Heartbeat(1.0f / 60.0f);
				heartbeatError = runtime->LastError();
			});
		}) == engine::world::WorldStatus::Ok);
		universe.Tick(1.0f / 60.0f);
		CHECK(removalThread != caller);
		CHECK(heartbeatThread == removalThread);
		INFO(heartbeatError);
		CHECK(heartbeatOk);
		REQUIRE(universe.Enter(scripted, [&](Store &store) {
			REQUIRE(marker != engine::ecs::NULL_ENTITY);
			CHECK_FALSE(store.Alive(victim));
			CHECK(store.Get<Bounds>(marker)->HalfExtent.Y == Approx(2));
			CHECK(store.Get<Transform>(marker)->Frame.Position.X == Approx(1));
			CHECK(runtime->Heartbeat(1.0f / 60.0f));
			CHECK(store.Get<Transform>(marker)->Frame.Position.X == Approx(2));
		}) == engine::world::WorldStatus::Ok);
	}
}

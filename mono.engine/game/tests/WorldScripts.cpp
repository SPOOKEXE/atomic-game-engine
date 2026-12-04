#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Clock.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.game.worldscripts")
TEST_DEPENDS("engine.scripthost.sourcecache")
TEST_DEPENDS("engine.script.clock")

namespace world_scripts_test {
	using namespace engine;
	constexpr float WORLD_DELTA_SECONDS = 1.0f / 60.0f;

	std::string_view StartupSource(script::Language language) {
		return language == script::Language::Luau ? R"(
workspace:SetAttribute('TopRuns', (workspace:GetAttribute('TopRuns') or 0) + 1)
workspace:SetAttribute('StartedLanguage', 'Luau')
workspace.DescendantRemoving:Connect(function()
    workspace:SetAttribute('Removing', (workspace:GetAttribute('Removing') or 0) + 1)
end)
game:GetService('RunService').Heartbeat:Connect(function(delta)
    workspace:SetAttribute('Beats', (workspace:GetAttribute('Beats') or 0) + 1)
    workspace:SetAttribute('Elapsed', (workspace:GetAttribute('Elapsed') or 0) + delta)
    workspace:SetAttribute('LastDelta', delta)
end)
)"
												  : R"(
workspace.SetAttribute('TopRuns', (workspace.GetAttribute('TopRuns') || 0) + 1);
workspace.SetAttribute('StartedLanguage', 'JavaScript');
workspace.DescendantRemoving.Connect(function() {
    workspace.SetAttribute('Removing', (workspace.GetAttribute('Removing') || 0) + 1);
});
game.GetService('RunService').Heartbeat.Connect(function(delta) {
    workspace.SetAttribute('Beats', (workspace.GetAttribute('Beats') || 0) + 1);
    workspace.SetAttribute('Elapsed', (workspace.GetAttribute('Elapsed') || 0) + delta);
    workspace.SetAttribute('LastDelta', delta);
});
)";
	}
	std::string_view Extension(script::Language language) {
		return language == script::Language::Luau ? ".luau" : ".js";
	}
	script::Language OtherLanguage(script::Language language) {
		return language == script::Language::Luau ? script::Language::JavaScript : script::Language::Luau;
	}
	struct Fixture {
		ecs::Store Store{"world_script_startup"};
		ecs::Scheduler Scheduler{};
		ecs::Entity Workspace{};
		script::RuntimeLimits Limits{};
		std::string Error{};

		Fixture() {
			scene::RegisterSceneClasses();
			script::RegisterScriptComponents();
			scene::InstallServices(Store);
			Workspace = scene::WorkspaceOf(Store);
			REQUIRE(Workspace != ecs::NULL_ENTITY);
			Store.SetResource(script::SourceCache{});
			Limits.Role = script::HostRole::OfServer();
		}
		ecs::Entity AddScript(
			script::Language language, std::string_view name, std::string_view source, bool local = false
		) {
			const std::string path =
				"cached/world-scripts/" + std::string(name) + std::string(Extension(language));
			Store.ResourceMutable<script::SourceCache>()->Set(core::Name(path), std::string(source));
			const auto instance = script::MakeScript(Store, path, name, local);
			REQUIRE(instance != ecs::NULL_ENTITY);
			Store.SetParent(instance, Workspace);
			return instance;
		}
		std::shared_ptr<script::Runtime> Start(double rate = 0.0) {
			return game::StartWorldScripts(Store, Scheduler, Limits, Error, nullptr, rate);
		}
		bool Attribute(std::string_view name, ecs::AttributeValue &out) const {
			return ecs::GetAttribute(Store, Workspace, core::Name(name), out);
		}
		double Number(std::string_view name) const {
			ecs::AttributeValue value;
			REQUIRE(Attribute(name, value));
			switch (value.Type) {
			case ecs::PropertyType::Int32:
				return value.Int32;
			case ecs::PropertyType::Int64:
				return static_cast<double>(value.Int64);
			case ecs::PropertyType::Float:
				return value.Float;
			case ecs::PropertyType::Double:
				return value.Double;
			default:
				FAIL("script counter is not numeric");
				return 0;
			}
		}
		void Tick(size_t count) {
			for (size_t index = 0; index < count; ++index)
				Scheduler.Tick(Store, WORLD_DELTA_SECONDS);
		}
	};
}

TEST_CASE("restored world script startup preserves cadence", "[game][world-scripts][clock]") {
	using namespace world_scripts_test;
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		Fixture fixture;
		fixture.AddScript(language, "Runner", StartupSource(language));
		fixture.Store.SetResource(
			script::ScriptClock{.Rate = 30.0, .Accumulator = 0.0125, .ObservedTick = 7}
		);
		auto runtime = game::StartWorldScripts(
			fixture.Store,
			fixture.Scheduler,
			fixture.Limits,
			fixture.Error,
			nullptr,
			30.0,
			game::ScriptClockStart::Preserve
		);
		REQUIRE(runtime != nullptr);
		CHECK(fixture.Error.empty());
		CHECK(fixture.Number("TopRuns") == 1);
		const auto *clock = fixture.Store.Resource<script::ScriptClock>();
		REQUIRE(clock != nullptr);
		CHECK(clock->Rate == 30.0);
		CHECK(clock->Accumulator == 0.0125);
		CHECK(clock->ObservedTick == 7);
	}
}

TEST_CASE("script startup initializes an absent restored clock", "[game][world-scripts][clock]") {
	using namespace world_scripts_test;
	Fixture fixture;
	REQUIRE(fixture.Store.Resource<script::ScriptClock>() == nullptr);
	auto runtime = game::StartWorldScripts(
		fixture.Store,
		fixture.Scheduler,
		fixture.Limits,
		fixture.Error,
		nullptr,
		30.0,
		game::ScriptClockStart::Preserve
	);
	REQUIRE(runtime != nullptr);
	const auto *clock = fixture.Store.Resource<script::ScriptClock>();
	REQUIRE(clock != nullptr);
	CHECK(clock->Rate == 30.0);
	CHECK(clock->Accumulator == 0.0);
}

TEST_CASE("ordinary script startup resets an existing clock", "[game][world-scripts][clock]") {
	using namespace world_scripts_test;
	Fixture fixture;
	fixture.Store.SetResource(script::ScriptClock{.Rate = 30.0, .Accumulator = 0.0125, .ObservedTick = 7});
	auto runtime = fixture.Start(60.0);
	REQUIRE(runtime != nullptr);
	const auto *clock = fixture.Store.Resource<script::ScriptClock>();
	REQUIRE(clock != nullptr);
	CHECK(clock->Rate == 60.0);
	CHECK(clock->Accumulator == 0.0);
	CHECK(clock->ObservedTick == std::numeric_limits<uint64_t>::max());
}

TEST_CASE(
	"world startup selects the authored VM and beats at the shared fixed script rate",
	"[game][scripts][language]"
) {
	using namespace world_scripts_test;
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		for (const double rate : {0.0, 30.0, 120.0}) {
			INFO(static_cast<int>(language));
			INFO(rate);
			Fixture fixture;
			fixture.AddScript(language, "Runner", StartupSource(language));
			auto runtime = fixture.Start(rate);
			INFO(fixture.Error);
			REQUIRE(runtime != nullptr);
			REQUIRE(fixture.Error.empty());
			CHECK(runtime->Which() == language);
			// The heartbeat, and the character tier, step and animate beside it.
			CHECK(fixture.Scheduler.SystemCount() == 4);
			CHECK(fixture.Number("TopRuns") == 1);
			ecs::AttributeValue selected;
			REQUIRE(fixture.Attribute("StartedLanguage", selected));
			CHECK(selected.String == (language == script::Language::Luau ? "Luau" : "JavaScript"));
			REQUIRE(runtime->Costs().size() == 1);
			CHECK(runtime->Costs().front().Completed);
			// The scheduler owns the running VM after the caller releases its copy.
			const std::weak_ptr<script::Runtime> lifetime = runtime;
			runtime.reset();
			CHECK_FALSE(lifetime.expired());
			fixture.Tick(60);
			const double expectedBeats = rate == 0 ? 60 : rate;
			CHECK(fixture.Store.Time().Tick == 60);
			CHECK(fixture.Number("Beats") == expectedBeats);
			CHECK(fixture.Number("Elapsed") == Catch::Approx(1.0).margin(0.00001));
			CHECK(fixture.Number("LastDelta") == Catch::Approx(1.0 / expectedBeats));
			CHECK(fixture.Number("TopRuns") == 1);
			const auto observed = fixture.Store.CreateInstance(scene::PartClass(), "BeforeRuntimeRemoval");
			REQUIRE(observed != ecs::NULL_ENTITY);
			fixture.Store.SetParent(observed, fixture.Workspace);
			fixture.Store.DestroyInstance(observed);
			CHECK(fixture.Number("Removing") == 1);
			fixture.Scheduler = ecs::Scheduler{};
			CHECK(lifetime.expired());
			const auto transient = fixture.Store.CreateInstance(scene::PartClass(), "AfterRuntime");
			REQUIRE(transient != ecs::NULL_ENTITY);
			fixture.Store.SetParent(transient, fixture.Workspace);
			fixture.Store.DestroyInstance(transient);
			CHECK(fixture.Number("Removing") == 1);
		}
	}
}

TEST_CASE(
	"mixed world startup refuses both creation orders before any script or heartbeat runs",
	"[game][scripts][language]"
) {
	using namespace world_scripts_test;
	for (const auto first : {script::Language::Luau, script::Language::JavaScript}) {
		INFO(static_cast<int>(first));
		Fixture fixture;
		size_t sentinelTicks = 0;
		fixture.Scheduler.Add("existing-system", ecs::Phase::Simulation, [&](ecs::Store &) {
			++sentinelTicks;
		});
		fixture.AddScript(first, "First", StartupSource(first));
		fixture.AddScript(OtherLanguage(first), "Second", StartupSource(OtherLanguage(first)));
		const auto registered = fixture.Scheduler.SystemCount();
		const auto runtime = fixture.Start();
		CHECK(runtime == nullptr);
		CHECK(fixture.Error.find("mixed") != std::string::npos);
		CHECK(fixture.Error.find("First") != std::string::npos);
		CHECK(fixture.Error.find("Second") != std::string::npos);
		CHECK(fixture.Scheduler.SystemCount() == registered);
		ecs::AttributeValue value;
		CHECK_FALSE(fixture.Attribute("TopRuns", value));
		fixture.Tick(2);
		CHECK(sentinelTicks == 2);
		CHECK_FALSE(fixture.Attribute("TopRuns", value));
		CHECK_FALSE(fixture.Attribute("Beats", value));
	}
}

TEST_CASE(
	"inactive foreign sources and empty scripts do not select the world VM", "[game][scripts][language]"
) {
	using namespace world_scripts_test;
	enum class Inactive { Disabled, ClientOnly, Empty };
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		for (const auto inactive : {Inactive::Disabled, Inactive::ClientOnly, Inactive::Empty}) {
			INFO(static_cast<int>(language));
			INFO(static_cast<int>(inactive));
			Fixture fixture;
			ecs::Entity ignored{};
			if (inactive == Inactive::Empty) {
				ignored = fixture.Store.CreateInstance(script::ScriptClass(), "NoSourceYet");
				REQUIRE(ignored != ecs::NULL_ENTITY);
				fixture.Store.SetParent(ignored, fixture.Workspace);
				REQUIRE_FALSE(script::ActiveSourceOf(fixture.Store, ignored).IsValid());
			} else {
				const auto foreign = OtherLanguage(language);
				ignored = fixture.AddScript(
					foreign, "InactiveForeign", StartupSource(foreign), inactive == Inactive::ClientOnly
				);
				if (inactive == Inactive::Disabled) fixture.Store.Set(ignored, script::Disabled{});
			}
			fixture.AddScript(language, "Active", StartupSource(language));
			const auto runtime = fixture.Start();
			INFO(fixture.Error);
			REQUIRE(runtime != nullptr);
			REQUIRE(fixture.Error.empty());
			CHECK(runtime->Which() == language);
			CHECK(fixture.Number("TopRuns") == 1);
			fixture.Tick(2);
			CHECK(fixture.Number("TopRuns") == 1);
			CHECK(fixture.Number("Beats") == 2);
			if (inactive != Inactive::Disabled) CHECK_FALSE(fixture.Store.Has<script::Disabled>(ignored));
		}
	}
}

TEST_CASE(
	"late foreign scripts fail by language while healthy scripts still start once",
	"[game][scripts][language]"
) {
	using namespace world_scripts_test;
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		INFO(static_cast<int>(language));
		Fixture fixture;
		fixture.AddScript(language, "Initial", StartupSource(language));
		const auto runtime = fixture.Start();
		INFO(fixture.Error);
		REQUIRE(runtime != nullptr);
		REQUIRE(fixture.Error.empty());
		// This text is valid in the current VM. Only the authored language can refuse it.
		const auto foreignText = language == script::Language::Luau
									 ? "workspace:SetAttribute('ForeignRan', true)"
									 : "workspace.SetAttribute('ForeignRan', true);";
		const auto foreign = fixture.AddScript(OtherLanguage(language), "ForeignLate", foreignText);
		const auto healthyText =
			language == script::Language::Luau
				? "workspace:SetAttribute('HealthyRuns', (workspace:GetAttribute('HealthyRuns') or 0) + 1)"
				: "workspace.SetAttribute('HealthyRuns', (workspace.GetAttribute('HealthyRuns') || 0) + 1);";
		const auto healthy = fixture.AddScript(language, "HealthyLate", healthyText);
		const std::array wanted{foreign, healthy};
		CHECK(runtime->RunNewScripts(wanted) == 1);
		CHECK(runtime->LastError().find("language") != std::string::npos);
		CHECK(runtime->LastError().find("ForeignLate") != std::string::npos);
		CHECK(fixture.Store.Has<script::Disabled>(foreign));
		CHECK_FALSE(fixture.Store.Has<script::Disabled>(healthy));
		ecs::AttributeValue value;
		CHECK_FALSE(fixture.Attribute("ForeignRan", value));
		CHECK(fixture.Number("HealthyRuns") == 1);
		CHECK(runtime->RunNewScripts(wanted) == 0);
		CHECK(fixture.Number("HealthyRuns") == 1);
		fixture.Tick(2);
		CHECK(fixture.Number("Beats") == 2);
		CHECK_FALSE(fixture.Attribute("ForeignRan", value));
	}
}

TEST_CASE("an empty world starts the runtime its host names", "[game][world-scripts]") {
	using namespace world_scripts_test;
	Fixture fixture;
	fixture.Limits.EmptyLanguage = script::Language::JavaScript;
	auto runtime = game::StartWorldScripts(fixture.Store, fixture.Scheduler, fixture.Limits, fixture.Error);
	REQUIRE(runtime != nullptr);
	CHECK(runtime->Which() == script::Language::JavaScript);
}

namespace world_scripts_test {
	// Counts its starts and beats on a `<name>Log` folder in Workspace, so a
	// test can tell whether a script is running and how many copies started.
	// A folder of its own rather than Workspace's attributes, because a
	// `LocalScript` may not write an authoritative row.
	std::string_view CounterSource(script::Language language) {
		return language == script::Language::Luau ? R"(
local name = script.Name
local log = workspace:FindFirstChild(name .. 'Log')
if log == nil then
    log = Instance.new('Folder')
    log.Name = name .. 'Log'
    log.Parent = workspace
end
log:SetAttribute('Starts', (log:GetAttribute('Starts') or 0) + 1)
game:GetService('RunService').Heartbeat:Connect(function()
    log:SetAttribute('Beats', (log:GetAttribute('Beats') or 0) + 1)
end)
task.spawn(function()
    while true do
        task.wait()
        log:SetAttribute('Waits', (log:GetAttribute('Waits') or 0) + 1)
    end
end)
)"
												  : R"(
const name = script.Name;
let log = workspace.FindFirstChild(name + 'Log');
if (log === null || log === undefined) {
    log = Instance.new('Folder');
    log.Name = name + 'Log';
    log.Parent = workspace;
}
log.SetAttribute('Starts', (log.GetAttribute('Starts') || 0) + 1);
game.GetService('RunService').Heartbeat.Connect(function() {
    log.SetAttribute('Beats', (log.GetAttribute('Beats') || 0) + 1);
});
)";
	}

	// One counter `CounterSource` keeps for the scripts called `name`.
	double CountOr(const Fixture &fixture, std::string_view name, std::string_view counter) {
		const auto log = fixture.Store.FindFirstChild(fixture.Workspace, std::string(name) + "Log");
		ecs::AttributeValue value;
		if (log == ecs::NULL_ENTITY || !ecs::GetAttribute(fixture.Store, log, core::Name(counter), value))
			return 0.0;
		switch (value.Type) {
		case ecs::PropertyType::Int32:
			return value.Int32;
		case ecs::PropertyType::Int64:
			return static_cast<double>(value.Int64);
		case ecs::PropertyType::Float:
			return value.Float;
		default:
			return value.Double;
		}
	}
}

TEST_CASE("a server Script added while the game runs starts once on the authority", "[game][world-scripts]") {
	using namespace world_scripts_test;
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		INFO(static_cast<int>(language));
		Fixture fixture;
		fixture.Limits.EmptyLanguage = language;
		const auto runtime = fixture.Start();
		REQUIRE(runtime != nullptr);
		fixture.Tick(2);

		fixture.AddScript(language, "Late", CounterSource(language));
		fixture.Tick(1);
		INFO(runtime->LastError());
		CHECK(CountOr(fixture, "Late", "Starts") == 1);
		CHECK(CountOr(fixture, "Late", "Beats") == 1);
		fixture.Tick(3);
		CHECK(CountOr(fixture, "Late", "Starts") == 1);
		CHECK(CountOr(fixture, "Late", "Beats") == 4);
	}
}

TEST_CASE("every Script in a subtree cloned in at runtime starts once", "[game][world-scripts]") {
	using namespace world_scripts_test;
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		INFO(static_cast<int>(language));
		Fixture fixture;
		const auto kit = fixture.Store.CreateInstance(ecs::Classes::Find(core::Name("Folder")), "Kit");
		REQUIRE(kit != ecs::NULL_ENTITY);
		REQUIRE(fixture.Store.SetParent(kit, fixture.Workspace));
		fixture.Store.SetParent(fixture.AddScript(language, "First", CounterSource(language)), kit);
		fixture.Store.SetParent(fixture.AddScript(language, "Second", CounterSource(language)), kit);
		const auto runtime = fixture.Start();
		REQUIRE(runtime != nullptr);
		CHECK(CountOr(fixture, "First", "Starts") == 1);

		const auto copy = fixture.Store.CloneInstance(kit);
		REQUIRE(copy != ecs::NULL_ENTITY);
		REQUIRE(fixture.Store.SetParent(copy, fixture.Workspace));
		fixture.Tick(1);
		INFO(runtime->LastError());
		CHECK(CountOr(fixture, "First", "Starts") == 2);
		CHECK(CountOr(fixture, "Second", "Starts") == 2);
		fixture.Tick(2);
		CHECK(CountOr(fixture, "First", "Starts") == 2);
		CHECK(CountOr(fixture, "Second", "Starts") == 2);
		// Both copies of each beat on every tick.
		CHECK(CountOr(fixture, "First", "Beats") == 6);
	}
}

TEST_CASE("disabling a running Script stops it and enabling it starts it again", "[game][world-scripts]") {
	using namespace world_scripts_test;
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		INFO(static_cast<int>(language));
		Fixture fixture;
		const auto counter = fixture.AddScript(language, "Toggle", CounterSource(language));
		const auto runtime = fixture.Start();
		REQUIRE(runtime != nullptr);
		fixture.Tick(2);
		CHECK(CountOr(fixture, "Toggle", "Beats") == 2);
		const double waits = CountOr(fixture, "Toggle", "Waits");
		if (language == script::Language::Luau) CHECK(waits > 0);

		fixture.Store.Set(counter, script::Disabled{});
		fixture.Tick(3);
		CHECK(CountOr(fixture, "Toggle", "Starts") == 1);
		CHECK(CountOr(fixture, "Toggle", "Beats") == 2);
		// A waiting thread is released with its connections.
		CHECK(CountOr(fixture, "Toggle", "Waits") == waits);

		fixture.Store.Remove<script::Disabled>(counter);
		fixture.Tick(2);
		INFO(runtime->LastError());
		CHECK(CountOr(fixture, "Toggle", "Starts") == 2);
		CHECK(CountOr(fixture, "Toggle", "Beats") == 4);
	}
}

TEST_CASE(
	"a Script moved where it does not run stops, and destroying one stops it", "[game][world-scripts]"
) {
	using namespace world_scripts_test;
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		INFO(static_cast<int>(language));
		Fixture fixture;
		// A single-player host runs both classes; a LocalScript under the
		// StarterGui template does not run anywhere.
		fixture.Limits.Role = script::HostRole::OfBoth();
		const auto starterGui = scene::ServiceOf(fixture.Store, ecs::Classes::Find(core::Name("StarterGui")));
		REQUIRE(starterGui != ecs::NULL_ENTITY);
		const auto moved = fixture.AddScript(language, "Moved", CounterSource(language), true);
		const auto doomed = fixture.AddScript(language, "Doomed", CounterSource(language));
		const auto runtime = fixture.Start();
		REQUIRE(runtime != nullptr);
		fixture.Tick(1);
		CHECK(CountOr(fixture, "Moved", "Beats") == 1);
		CHECK(CountOr(fixture, "Doomed", "Beats") == 1);

		REQUIRE(fixture.Store.SetParent(moved, starterGui));
		fixture.Store.DestroyInstance(doomed);
		fixture.Tick(2);
		CHECK(CountOr(fixture, "Moved", "Beats") == 1);
		CHECK(CountOr(fixture, "Doomed", "Beats") == 1);

		REQUIRE(fixture.Store.SetParent(moved, fixture.Workspace));
		fixture.Tick(1);
		INFO(runtime->LastError());
		CHECK(CountOr(fixture, "Moved", "Starts") == 2);
		CHECK(CountOr(fixture, "Moved", "Beats") == 2);
	}
}

TEST_CASE("a server Script and its subtree are withheld from clients", "[game][world-scripts][replication]") {
	using namespace world_scripts_test;
	Fixture fixture;
	const auto server = fixture.AddScript(script::Language::Luau, "Server", "return nil");
	const auto helper = script::MakeModule(fixture.Store, "Helper.luau", "Helper");
	REQUIRE(helper != ecs::NULL_ENTITY);
	REQUIRE(fixture.Store.SetParent(helper, server));
	const auto client = fixture.AddScript(script::Language::Luau, "Client", "return nil", true);
	const auto shared = script::MakeModule(fixture.Store, "Shared.luau", "Shared");
	REQUIRE(shared != ecs::NULL_ENTITY);
	REQUIRE(fixture.Store.SetParent(
		shared, scene::ServiceOf(fixture.Store, ecs::Classes::Find(core::Name("ReplicatedStorage")))
	));

	(void)scene::SyncReplicate(fixture.Store);
	CHECK_FALSE(scene::VisibleToClients(fixture.Store, server));
	CHECK_FALSE(scene::VisibleToClients(fixture.Store, helper));
	CHECK(scene::VisibleToClients(fixture.Store, client));
	CHECK(scene::VisibleToClients(fixture.Store, shared));
}

TEST_CASE("an authority with the client role leaves a guest's LocalScripts alone", "[game][world-scripts]") {
	// Studio Play's authority is a server and a client with no local player.
	// A joining player's PlayerScripts are theirs, so the authority neither
	// runs them nor, by failing them, replicates them as Disabled.
	using namespace world_scripts_test;
	Fixture fixture;
	fixture.Limits.Role = script::HostRole::OfBoth();
	fixture.Limits.EmptyLanguage = script::Language::Luau;
	const auto runtime = fixture.Start();
	REQUIRE(runtime != nullptr);

	const auto guest = scene::AddPlayer(fixture.Store, "Guest", false, 7);
	REQUIRE(guest != ecs::NULL_ENTITY);
	const auto scripts = fixture.Store.FindFirstChild(guest, scene::PLAYER_SCRIPTS_NAME);
	REQUIRE(scripts != ecs::NULL_ENTITY);
	const auto hud =
		fixture.AddScript(script::Language::Luau, "GuestHud", "error('ran on the authority')", true);
	REQUIRE(fixture.Store.SetParent(hud, scripts));
	fixture.Tick(2);
	CHECK(runtime->LastError().empty());
	CHECK_FALSE(fixture.Store.Has<script::Disabled>(hud));
}

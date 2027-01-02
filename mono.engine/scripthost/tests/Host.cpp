// The host seam, from both directions.
//
// **What is under test is the crossing, not a host.** A studio's plugin API is
// `mono.studio`'s and has its own suite; what belongs here is that a value
// survives the trip, that a function handed over can be called back, and that a
// refusal arrives as an ordinary script error rather than as a crash.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/script/Host.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scripthost.host")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_TIER("fast")

using engine::ecs::Entity;
using engine::ecs::Store;
using engine::script::HostArguments;
using engine::script::HostCallback;
using engine::script::HostSurface;
using engine::script::HostTag;
using engine::script::HostValue;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	const std::vector<Language> HOST_LANGUAGES = {Language::Luau, Language::JavaScript};

	engine::script::RuntimeLimits PluginLimits() {
		engine::script::RuntimeLimits limits;
		limits.Role.Server = false;
		limits.Role.Client = false;
		limits.Role.Studio = true;
		limits.Origin = engine::script::ScriptOrigin::Plugin;
		return limits;
	}

	std::string_view Source(Language language, std::string_view luau, std::string_view javascript) {
		return language == Language::Luau ? luau : javascript;
	}

	// A host that records what it was asked and answers what it was told to.
	class Recorder final : public HostSurface {
	  public:
		std::string_view GlobalName() const override {
			return "test";
		}

		std::vector<std::string> Names() const override {
			// A dotted name is a service - see `OpenHost`. Both shapes are
			// listed here so one case can check that they do not interfere.
			return {
				"Echo",
				"Remember",
				"Refuse",
				"Instances",
				"Table",
				"Thing.Get",
				"Thing.Set",
				"Thing.Pair",
				"Thing.OnFire",
				"Other.Get",
				"Later"
			};
		}

		bool Call(
			std::string_view name, HostArguments arguments, HostValue &result, std::string &failure
		) override {
			Called.emplace_back(name);

			if (name == "Refuse") {
				failure = "told to";
				return false;
			}
			if (name == "Later") {
				// Suspends a caller that can wait and answers one that cannot.
				if (SuspendCaller(NextToken)) {
					Suspended.push_back(NextToken++);
					return true;
				}
				result = HostValue::Of(std::string_view("now"));
				return true;
			}
			if (name == "Remember" || name == "Thing.OnFire") {
				if (!arguments.empty() && arguments[0].Tag == HostTag::Callback) {
					Handler = arguments[0].Callback;
				}
				return true;
			}
			if (name == "Instances") {
				result = HostValue::List({HostValue::Of(First), HostValue::Of(Second)});
				return true;
			}
			if (name == "Table") {
				HostValue map(HostTag::Map);
				map.Entries.emplace_back("count", HostValue::Of(2.0));
				map.Entries.emplace_back("name", HostValue::Of(std::string_view("thing")));
				result = map;
				return true;
			}

			if (name == "Thing.Pair") {
				result = HostValue::Tuple({HostValue::Of(true), HostValue::Of(std::string_view("second"))});
				return true;
			}

			if (name == "Thing.Get" || name == "Other.Get") {
				// Answers which service was called, so a case can tell two
				// services apart rather than only that one answered.
				result = HostValue::Of(std::string_view(name));
				return true;
			}
			if (name == "Thing.Set") {
				// Records what it was passed, which is how the colon-call case
				// checks that the service table was dropped and the real
				// argument was not.
				Seen = arguments.empty() ? HostValue{} : arguments[0];
				Received = arguments.size();
				return true;
			}

			// Echo: hand the first argument straight back, whatever it was.
			if (!arguments.empty()) {
				Seen = arguments[0];
				result = arguments[0];
			}
			return true;
		}

		std::vector<std::string> Called;
		std::vector<uint64_t> Suspended;
		uint64_t NextToken = 1;
		HostValue Seen;
		size_t Received = 0;
		HostCallback Handler;
		Entity First;
		Entity Second;
	};
}

TEST_CASE("a host installs its own global and only its own names", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	// **The host names the global**, so an editor's API reads as `plugin` and a
	// test's as `test` rather than both as plumbing.
	REQUIRE(runtime->Run("assert(type(test) == 'table', 'no host global')"));

	// A name the host does not list is not a member, which turns a typo into an
	// error at the call site rather than a refusal from inside the program.
	CHECK(runtime->Run("assert(test.Missing == nil, 'an unlisted name is a member')"));

	// And a world with no host has no global at all.
	const auto bare = MakeRuntime(store, Language::Luau);
	bare->SetHost(&host);
	CHECK(bare->LastError().find("plugin-host") != std::string::npos);
	CHECK(bare->Run("assert(test == nil, 'a game script got a host')"));
}

TEST_CASE("every value shape survives the crossing", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	REQUIRE(runtime->Run(
		"assert(test.Echo(7) == 7, 'number')\n"
		"assert(test.Echo('hello') == 'hello', 'string')\n"
		"assert(test.Echo(true) == true, 'boolean')\n"
		"assert(test.Echo(nil) == nil, 'nil')\n"
		"assert(test.Echo(Vector3.new(1, 2, 3)) == Vector3.new(1, 2, 3), 'Vector3')\n"
		"local list = test.Echo({1, 2, 3})\n"
		"assert(#list == 3 and list[2] == 2, 'array')\n"
		"local map = test.Echo({ a = 1, b = 'two' })\n"
		"assert(map.a == 1 and map.b == 'two', 'map')\n"
	));

	// **An instance crosses, which is the whole reason this is not
	// `ScriptValue`.** A handle means something inside one process against one
	// store, and an editor answering "what is selected" has to be able to use it.
	Entity part;
	{ part = store.CreateInstance(engine::scene::PartClass(), "Crate"); }
	host.First = part;
	host.Second = store.CreateInstance(engine::scene::PartClass(), "Barrel");

	REQUIRE(runtime->Run(
		"local held = test.Instances()\n"
		"assert(#held == 2, 'two instances')\n"
		"assert(held[1].Name == 'Crate', 'the first crossed')\n"
		"assert(held[2].Name == 'Barrel', 'the second crossed')\n"
		"assert(test.Echo(held[1]) == held[1], 'and back again')\n"
	));

	// A map answered by the host reads as a table.
	REQUIRE(runtime->Run(
		"local answer = test.Table()\n"
		"assert(answer.count == 2 and answer.name == 'thing', 'a map came back wrong')\n"
	));
}

TEST_CASE("a refusal is a script error naming the reason", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	// **An ordinary error, not a crash.** A host that aborted would take the
	// program down with a plugin's typo.
	CHECK_FALSE(runtime->Run("test.Refuse()"));
	CHECK(runtime->LastError().find("told to") != std::string::npos);

	// The program is still usable afterwards, which is the property a refusal
	// has and an abort does not.
	CHECK(runtime->Run("assert(test.Echo(1) == 1)"));

	// A script may catch it like any other error.
	CHECK(runtime->Run(
		"local ok, message = pcall(function() test.Refuse() end)\n"
		"assert(not ok, 'the refusal did not raise')\n"
		"assert(string.find(message, 'told to') ~= nil, 'the reason was lost: ' .. message)\n"
	));
}

TEST_CASE("a function handed over can be called back", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	REQUIRE(runtime->Run(
		"calls = 0\n"
		"lastArgument = nil\n"
		"test.Remember(function(value)\n"
		"  calls += 1\n"
		"  lastArgument = value\n"
		"end)\n"
	));

	REQUIRE(host.Handler.Valid());

	// **The other direction of the seam**, which is what makes a button
	// possible: the handler lives in the plugin's VM and the press happens in
	// the host's frame.
	const HostValue argument = HostValue::Of(std::string_view("pressed"));
	const HostValue arguments[] = {argument};

	CHECK(runtime->Invoke(host.Handler, arguments));
	CHECK(runtime->Invoke(host.Handler, arguments));

	// The chunk's globals are its own, so the count is read by asking the same
	// runtime rather than by reaching into it.
	CHECK(runtime->Run("assert(calls == nil, 'a second chunk shares globals')"));

	// An unknown callback is refused rather than crashing.
	CHECK_FALSE(runtime->Invoke(HostCallback{999}, {}));
	CHECK_FALSE(runtime->Invoke(HostCallback{}, {}));

	// Released, and then it is unknown too.
	runtime->Release(host.Handler);
	CHECK_FALSE(runtime->Invoke(host.Handler, arguments));
}

TEST_CASE("a handler that raises is reported rather than propagated", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	REQUIRE(runtime->Run("test.Remember(function() error('inside the handler') end)"));
	REQUIRE(host.Handler.Valid());

	// **False rather than a throw**, because the caller is a host drawing a
	// frame: a button whose handler is wrong must not take the editor with it.
	CHECK_FALSE(runtime->Invoke(host.Handler, {}));

	// And the runtime still works.
	CHECK(runtime->Run("assert(test.Echo(1) == 1)"));
}

TEST_CASE("a value with no host representation is refused at the call", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	// A coroutine has nothing a host could hold. Named at the argument rather
	// than silently becoming nil, which would be a host acting on an argument
	// the script did not pass.
	CHECK_FALSE(runtime->Run("test.Echo(coroutine.create(function() end))"));

	// A table nested past the depth limit is the other one, and it is what
	// stops a self-referencing table recursing until the stack runs out.
	CHECK_FALSE(runtime->Run(
		"local deep = {}\n"
		"local at = deep\n"
		"for _ = 1, 40 do at.next = {}; at = at.next end\n"
		"test.Echo(deep)\n"
	));

	CHECK(runtime->Run("assert(test.Echo(1) == 1)"));
}

// --- services ------------------------------------------------------------------

TEST_CASE("a dotted host name becomes a service", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	// **A service is a global table**, which is what makes `game:GetService`
	// find it for free: that function resolves a service by looking up a global
	// of the same name, so nothing in it had to learn about hosts.
	REQUIRE(runtime->Run(
		"assert(type(Thing) == 'table', 'no service global')\n"
		"assert(type(Thing.Get) == 'function', 'no method')\n"
		"assert(game:GetService('Thing') == Thing, 'GetService found a different object')\n"
	));

	// Two services are two tables, and neither holds the other's methods.
	REQUIRE(runtime->Run(
		"assert(Thing.Get() == 'Thing.Get', 'the wrong service answered')\n"
		"assert(Other.Get() == 'Other.Get', 'the wrong service answered')\n"
		"assert(Thing ~= Other, 'two services are one table')\n"
		"assert(Other.Set == nil, 'a method leaked between services')\n"
	));

	// And the flat half is untouched: a dotted name is not on the host's own
	// table and a bare one is not a service.
	REQUIRE(runtime->Run(
		"assert(test.Echo ~= nil, 'the flat table lost a name')\n"
		"assert(test.Thing == nil, 'a service leaked onto the flat table')\n"
		"assert(Echo == nil, 'a flat name became a global')\n"
	));
}

TEST_CASE("a service method takes a colon or a dot", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	// **`Thing:Get()` is what a Roblox script writes**, and it passes the
	// service table as the first argument - which the host has no use for.
	REQUIRE(runtime->Run("assert(Thing:Get() == 'Thing.Get', 'the colon form did not work')"));

	// The dot form is the same call with no self.
	REQUIRE(runtime->Run("assert(Thing.Get() == 'Thing.Get', 'the dot form did not work')"));

	// **A method whose first real argument is a table must not lose it**, which
	// is why the skip compares against *this* service's table rather than
	// asking whether argument one is a table.
	REQUIRE(runtime->Run("Thing:Set({ 1, 2, 3 })"));
	CHECK(host.Received == 1);
	CHECK(host.Seen.Tag == HostTag::Array);
	CHECK(host.Seen.Items.size() == 3);

	// The same call by dot passes the same one argument.
	host.Received = 0;
	REQUIRE(runtime->Run("Thing.Set({ 1, 2 })"));
	CHECK(host.Received == 1);
	CHECK(host.Seen.Items.size() == 2);

	// And another service's table is not the one this closure drops, so passing
	// it is passing an argument.
	host.Received = 0;
	REQUIRE(runtime->Run("Thing.Set(Other)"));
	CHECK(host.Received == 1);
}

TEST_CASE("an empty table crosses as an array", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");

	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);

	// **`{}` is the same Luau value whichever way it is read**, and the binding
	// has to pick one. A host expecting a map finds no entries under either tag;
	// a host expecting a *list* gets a tag it refuses - so the ambiguity is
	// harmless in one direction and not in the other.
	//
	// `Selection:Set({})` is the call this exists for: it is how a plugin
	// deselects everything, and it was refused before.
	REQUIRE(runtime->Run("test.Echo({})"));
	CHECK(host.Seen.Tag == HostTag::Array);
	CHECK(host.Seen.Items.empty());

	// A table with named keys is still a map, and one with a first element is
	// still an array - the empty case is the only one that moved.
	REQUIRE(runtime->Run("test.Echo({ a = 1 })"));
	CHECK(host.Seen.Tag == HostTag::Map);

	REQUIRE(runtime->Run("test.Echo({ 1 })"));
	CHECK(host.Seen.Tag == HostTag::Array);

	// And it comes back as a table either way, so a script cannot tell.
	REQUIRE(runtime->Run("local back = test.Echo({}) assert(type(back) == 'table' and #back == 0)"));
}

TEST_CASE("an On member is a signal and a tuple answer spreads", "[script][host][javascript]") {
	engine::scene::EnsureClassTree();

	for (const Language language : HOST_LANGUAGES) {
		SECTION(language == Language::Luau ? "luau" : "javascript") {
			Store store(language == Language::Luau ? "host_signal_luau" : "host_signal_javascript");
			Recorder host;
			const auto runtime = MakeRuntime(store, language, PluginLimits());
			runtime->SetHost(&host);

			// Two handlers, one of them `Once`, and a third disconnected before
			// anything fires. The host sees one dispatcher.
			INFO(runtime->LastError());
			REQUIRE(runtime->Run(Source(
				language,
				R"(
					local can, second = Thing:Pair()
					assert(can == true and second == 'second', 'tuple')
					Thing.OnFire:Connect(function(value) test.Echo('every:' .. value) end)
					Thing.OnFire:Once(function(value) test.Remember() end)
					local gone = Thing.OnFire:Connect(function() error('disconnected handler ran') end)
					gone:Disconnect()
					assert(gone.Connected == false, 'Connected after Disconnect')
				)",
				R"(
					const pair = Thing.Pair();
					if (pair[0] !== true || pair[1] !== 'second') throw new Error('tuple');
					Thing.OnFire.Connect((value) => test.Echo('every:' + value));
					Thing.OnFire.Once(() => test.Remember());
					const gone = Thing.OnFire.Connect(() => { throw new Error('disconnected handler ran'); });
					gone.Disconnect();
					if (gone.Connected !== false) throw new Error('Connected after Disconnect');
				)"
			)));
			REQUIRE(host.Handler.Valid());
			const HostCallback dispatcher = host.Handler;

			const HostValue arguments[] = {HostValue::Of(std::string_view("a"))};
			host.Called.clear();
			CHECK(runtime->Invoke(dispatcher, arguments));
			CHECK(host.Seen.Text == "every:a");
			CHECK(std::count(host.Called.begin(), host.Called.end(), "Remember") == 1);

			host.Called.clear();
			CHECK(runtime->Invoke(dispatcher, arguments));
			CHECK(std::count(host.Called.begin(), host.Called.end(), "Remember") == 0);
			CHECK(std::count(host.Called.begin(), host.Called.end(), "Echo") == 1);
		}
	}
}

TEST_CASE("the host seam has JavaScript parity", "[script][host][javascript]") {
	engine::scene::EnsureClassTree();

	for (const Language language : HOST_LANGUAGES) {
		SECTION(language == Language::Luau ? "luau" : "javascript") {
			Store store(language == Language::Luau ? "host_parity_luau" : "host_parity_javascript");
			Recorder host;
			const auto runtime = MakeRuntime(store, language, PluginLimits());
			runtime->SetHost(&host);

			INFO(runtime->LastError());
			REQUIRE(runtime->Run(Source(
				language,
				R"(
					assert(type(test) == 'table', 'no host global')
					assert(test.Missing == nil, 'an unlisted name is a member')
					assert(test.Echo(7) == 7, 'number')
					assert(test.Echo('hello') == 'hello', 'string')
					assert(test.Echo(true) == true, 'boolean')
					assert(test.Echo(nil) == nil, 'nil')
					assert(test.Echo(Vector3.new(1, 2, 3)) == Vector3.new(1, 2, 3), 'Vector3')
					assert(test.Echo(Color3.new(0.2, 0.4, 0.8)) == Color3.new(0.2, 0.4, 0.8), 'Color3')
					assert(test.Echo(CFrame.new(1, 2, 3)).Position.X == 1, 'CFrame')
					local list = test.Echo({1, 2, 3})
					assert(#list == 3 and list[2] == 2, 'array')
					local map = test.Echo({ a = 1, b = 'two' })
					assert(map.a == 1 and map.b == 'two', 'map')
					local bytes = test.Echo(buffer.fromstring('a\0b'))
					assert(type(bytes) == 'buffer' and buffer.tostring(bytes) == 'a\0b', 'buffer')
				)",
				R"(
					if (typeof test !== 'object') throw new Error('no host global');
					if (test.Missing !== undefined) throw new Error('an unlisted name is a member');
					if (test.Echo(7) !== 7) throw new Error('number');
					if (test.Echo('hello') !== 'hello') throw new Error('string');
					if (test.Echo(true) !== true) throw new Error('boolean');
					if (test.Echo(null) !== null) throw new Error('nil');
					if (!test.Echo(Vector3.new(1, 2, 3)).Equals(Vector3.new(1, 2, 3))) throw new Error('Vector3');
					if (!test.Echo(Color3.new(0.2, 0.4, 0.8)).Equals(Color3.new(0.2, 0.4, 0.8))) throw new Error('Color3');
					if (test.Echo(CFrame.new(1, 2, 3)).Position.X !== 1) throw new Error('CFrame');
					const hostList = test.Echo([1, 2, 3]);
					if (hostList.length !== 3 || hostList[1] !== 2) throw new Error('array');
					const hostMap = test.Echo({ a: 1, b: 'two' });
					if (hostMap.a !== 1 || hostMap.b !== 'two') throw new Error('map');
					const bytes = test.Echo(new Uint8Array([97, 0, 255]));
					if (!(bytes instanceof Uint8Array) || bytes.length !== 3 || bytes[2] !== 255) throw new Error('bytes');
					if (test.Echo(new Uint8Array([1, 2]).buffer).length !== 2) throw new Error('ArrayBuffer');
				)"
			)));

			host.First = store.CreateInstance(engine::scene::PartClass(), "Crate");
			host.Second = store.CreateInstance(engine::scene::PartClass(), "Barrel");
			INFO(runtime->LastError());
			REQUIRE(runtime->Run(Source(
				language,
				R"(
					local held = test.Instances()
					assert(#held == 2 and held[1].Name == 'Crate' and held[2].Name == 'Barrel')
					assert(test.Echo(held[1]) == held[1], 'instance round trip')
				)",
				R"(
					const hostInstances = test.Instances();
					if (hostInstances.length !== 2 || hostInstances[0].Name !== 'Crate' || hostInstances[1].Name !== 'Barrel') throw new Error('instances');
					if (test.Echo(hostInstances[0]).Name !== 'Crate') throw new Error('instance round trip');
				)"
			)));

			CHECK_FALSE(runtime->Run("test.Refuse()"));
			CHECK(runtime->LastError().find("told to") != std::string::npos);
			INFO(runtime->LastError());
			REQUIRE(runtime->Run(Source(
				language,
				R"(
					local ok, message = pcall(function() test.Refuse() end)
					assert(not ok and string.find(message, 'told to') ~= nil, 'the refusal was lost')
				)",
				R"(
					let hostRefused = false;
					try { test.Refuse(); } catch (error) { hostRefused = String(error).includes('told to'); }
					if (!hostRefused) throw new Error('the refusal was lost');
				)"
			)));

			INFO(runtime->LastError());
			REQUIRE(runtime->Run(Source(
				language,
				"test.Remember(function(value) test.Echo(value) end)",
				"test.Remember(function(value) { test.Echo(value); });"
			)));
			REQUIRE(host.Handler.Valid());

			const HostValue argument = HostValue::Of(std::string_view("pressed"));
			const HostValue arguments[] = {argument};
			CHECK(runtime->Invoke(host.Handler, arguments));
			CHECK(host.Seen.Tag == HostTag::String);
			CHECK(host.Seen.Text == "pressed");
			CHECK_FALSE(runtime->Invoke(HostCallback{999}, {}));
			CHECK_FALSE(runtime->Invoke(HostCallback{}, {}));

			runtime->Release(host.Handler);
			runtime->Release(host.Handler);
			CHECK_FALSE(runtime->Invoke(host.Handler, arguments));

			const std::string ownerPath = language == Language::Luau ? "host-owner.luau" : "host-owner.js";
			engine::script::SourceCache ownerCache;
			ownerCache.Set(
				engine::core::Name(ownerPath),
				Source(
					language,
					"test.Remember(function() return function() test.Echo('owned nested') end end)",
					"test.Remember(function() { return function() { test.Echo('owned nested'); }; });"
				)
			);
			store.SetResource(ownerCache);
			const auto owner = engine::script::MakeScript(store, ownerPath, "Owner", false);
			REQUIRE(runtime->RunInstance(owner));
			HostValue nested;
			REQUIRE(runtime->Invoke(host.Handler, {}, nested));
			REQUIRE(nested.Tag == HostTag::Callback);
			CHECK(runtime->Invoke(nested.Callback, {}));
			CHECK(host.Seen.Text == "owned nested");
			store.DestroyInstance(owner);
			CHECK_FALSE(runtime->Invoke(host.Handler, {}));
			CHECK_FALSE(runtime->Invoke(nested.Callback, {}));

			INFO(runtime->LastError());
			REQUIRE(runtime->Run(Source(
				language,
				"test.Remember(function() error('inside the handler') end)",
				"test.Remember(function() { throw new Error('inside the handler'); });"
			)));
			REQUIRE(host.Handler.Valid());
			CHECK_FALSE(runtime->Invoke(host.Handler, {}));
			runtime->Release(host.Handler);

			INFO(runtime->LastError());
			REQUIRE(runtime->Run(Source(
				language,
				R"(
					assert(Thing:Get() == 'Thing.Get', 'service method')
					assert(Other.Get() == 'Other.Get', 'other service')
					assert(game:GetService('Thing') == Thing, 'GetService')
					Thing:Set({1, 2, 3})
				)",
				R"(
					if (Thing.Get() !== 'Thing.Get') throw new Error('service method');
					if (Other.Get() !== 'Other.Get') throw new Error('other service');
					if (game.GetService('Thing') !== Thing) throw new Error('GetService');
					Thing.Set([1, 2, 3]);
				)"
			)));
			CHECK(host.Received == 1);
			CHECK(host.Seen.Tag == HostTag::Array);
			CHECK(host.Seen.Items.size() == 3);

			CHECK_FALSE(runtime->Run(Source(
				language, "test.Echo(coroutine.create(function() end))", "test.Echo(Symbol('unsupported'));"
			)));
			CHECK_FALSE(runtime->Run(Source(
				language,
				R"(
					local deep = {}
					local at = deep
					for _ = 1, 40 do at.next = {}; at = at.next end
					test.Echo(deep)
				)",
				R"(
					const hostDeep = {};
					let hostAt = hostDeep;
					for (let index = 0; index < 40; index++) { hostAt.next = {}; hostAt = hostAt.next; }
					test.Echo(hostDeep);
				)"
			)));
			INFO(runtime->LastError());
			CHECK(runtime->Run("test.Echo(1)"));
		}
	}

	for (const Language language : HOST_LANGUAGES) {
		SECTION(language == Language::Luau ? "luau capability" : "javascript capability") {
			Store store(language == Language::Luau ? "host_bare_luau" : "host_bare_javascript");
			Recorder host;
			const auto runtime = MakeRuntime(store, language);
			runtime->SetHost(&host);
			CHECK(runtime->LastError().find("plugin-host") != std::string::npos);
			INFO(runtime->LastError());
			CHECK(runtime->Run(Source(
				language,
				"assert(test == nil, 'a game script got a host')",
				"if (typeof test !== 'undefined') throw new Error('a game script got a host');"
			)));
		}
	}
}

TEST_CASE("only the engine's own source has the engine level", "[script][host][security]") {
	using engine::script::HostRole;
	using engine::script::RuntimeLimits;
	using engine::script::ScriptCapabilities;
	using engine::script::ScriptOrigin;
	engine::scene::EnsureClassTree();
	const Language language = GENERATE(Language::Luau, Language::JavaScript);
	CAPTURE(static_cast<int>(language));
	Store store("host.engine");
	Recorder host;

	RuntimeLimits limits;
	limits.Role = HostRole::OfClient();
	limits.Origin = ScriptOrigin::Engine;
	{
		const auto runtime = MakeRuntime(store, language, limits);
		runtime->SetHost(&host);
		CHECK(runtime->Run(Source(
			language,
			"assert(test.Echo(1) ~= false)",
			"if (typeof test === 'undefined') throw new Error('no host');"
		)));
		CHECK(runtime->Can(ScriptCapabilities::World));
		CHECK(runtime->Can(ScriptCapabilities::Input));
		for (const ScriptCapabilities refused :
			 {ScriptCapabilities::Messaging,
			  ScriptCapabilities::Persistence,
			  ScriptCapabilities::Teleport,
			  ScriptCapabilities::Automation,
			  ScriptCapabilities::StudioDebug,
			  ScriptCapabilities::PluginHost})
			CHECK_FALSE(runtime->Can(refused));
	}

	// Whoever else is given the bit by hand does not have it.
	for (const ScriptOrigin origin : {ScriptOrigin::Game, ScriptOrigin::Plugin})
		for (const ScriptCapabilities asked :
			 {ScriptCapabilities::Automatic, ScriptCapabilities::World | ScriptCapabilities::Engine}) {
			limits.Origin = origin;
			limits.Role = HostRole::OfBoth();
			limits.Capabilities = asked;
			const auto runtime = MakeRuntime(store, language, limits);
			CHECK_FALSE(runtime->Can(ScriptCapabilities::Engine));
			// A plugin's own host comes by its own bit.
			if (runtime->Can(ScriptCapabilities::PluginHost)) continue;
			runtime->SetHost(&host);
			CHECK_FALSE(runtime->LastError().empty());
			CHECK(runtime->Run(Source(
				language,
				"assert(test == nil, 'it got a host')",
				"if (typeof test !== 'undefined') throw new Error('it got a host');"
			)));
		}
}

TEST_CASE("a host call suspends its caller until the host answers", "[script][host]") {
	engine::scene::EnsureClassTree();
	for (const Language language : HOST_LANGUAGES) {
		CAPTURE(language == Language::Luau ? "luau" : "javascript");
		Store store("host");
		Recorder host;
		const auto runtime = MakeRuntime(store, language, PluginLimits());
		runtime->SetHost(&host);
		REQUIRE(runtime->Run(Source(
			language,
			"test.Remember(function()\n"
			"  local ok, answer = pcall(test.Later)\n"
			"  test.Echo(if ok then answer else 'raised: ' .. tostring(answer))\n"
			"end)\n",
			"test.Remember(async function() {\n"
			"  try { test.Echo(await test.Later()); }\n"
			"  catch (error) { test.Echo('raised: ' + error.message); }\n"
			"});\n"
		)));
		REQUIRE(host.Handler.Valid());

		// A button press suspends inside the handler rather than answering.
		REQUIRE(runtime->Invoke(host.Handler, {}));
		REQUIRE(host.Suspended.size() == 1);
		CHECK(host.Seen.Tag == HostTag::Nil);

		// The answer waits for the barrier, and an unknown token finds nobody.
		CHECK_FALSE(runtime->ResolveHostCall(99, true, HostValue::Of(std::string_view("stray")), ""));
		REQUIRE(
			runtime->ResolveHostCall(host.Suspended[0], true, HostValue::Of(std::string_view("later")), "")
		);
		CHECK(host.Seen.Tag == HostTag::Nil);
		REQUIRE(runtime->Heartbeat(0.0f));
		CHECK(host.Seen.AsText() == "later");

		// A refusal raises in the caller where it waited.
		REQUIRE(runtime->Invoke(host.Handler, {}));
		REQUIRE(host.Suspended.size() == 2);
		REQUIRE(runtime->ResolveHostCall(host.Suspended[1], false, {}, "not now"));
		REQUIRE(runtime->Heartbeat(0.0f));
		CHECK(host.Seen.AsText().find("not now") != std::string_view::npos);
		CHECK(host.Seen.AsText().starts_with("raised: "));
	}
}

TEST_CASE("a Luau caller that cannot wait is answered at once", "[script][host]") {
	engine::scene::EnsureClassTree();
	Store store("host");
	Recorder host;
	const auto runtime = MakeRuntime(store, Language::Luau, PluginLimits());
	runtime->SetHost(&host);
	REQUIRE(runtime->Run("test.Remember(function() return test.Later() end)\n"));
	REQUIRE(host.Handler.Valid());

	// A handler whose answer the host reads has to finish inside the call.
	HostValue answer;
	REQUIRE(runtime->Invoke(host.Handler, {}, answer));
	CHECK(host.Suspended.empty());
	CHECK(answer.AsText() == "now");
}

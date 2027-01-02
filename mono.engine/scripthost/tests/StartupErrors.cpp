#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/callback_sink.h>

#include <mutex>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scripthost.startuperrors")

using namespace engine;

namespace {
	// Collects every log line while attached.
	struct LogLines {
		std::mutex Lock;
		std::vector<std::string> Lines;
		spdlog::sink_ptr Sink;

		LogLines() {
			Sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[this](const spdlog::details::log_msg &entry) {
					const std::lock_guard guard(Lock);
					Lines.emplace_back(entry.payload.data(), entry.payload.size());
				}
			);
			core::Log::Logger().sinks().push_back(Sink);
		}

		~LogLines() {
			std::erase(core::Log::Logger().sinks(), Sink);
		}

		// The first line holding every fragment, or empty.
		std::string Find(std::initializer_list<std::string_view> fragments) {
			const std::lock_guard guard(Lock);
			for (const std::string &line : Lines) {
				bool all = true;
				for (const std::string_view fragment : fragments)
					all = all && line.find(fragment) != std::string::npos;
				if (all) return line;
			}
			return {};
		}
	};
}

TEST_CASE("a script that fails as it starts is logged with its name and stack", "[scripting][startup]") {
	scene::RegisterSceneClasses();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const bool luau = language == script::Language::Luau;
		const std::string path = luau ? "broken.luau" : "broken.js";

		// A replica, where a script whose program has not arrived is retried
		// quietly; one that ran and failed must still be reported.
		ecs::Store store("script.startup.errors");
		scene::InstallServices(store);
		const ecs::Entity player = scene::AddPlayer(store, "me", true, 1);
		store.SetResource(scene::LocalPlayer{player});
		script::SourceCache sources;
		sources.Set(
			core::Name(path),
			luau ? "local function explode()\n\terror('boom at startup')\nend\nexplode()\n"
				 : "function explode() {\n\tthrow new Error('boom at startup');\n}\nexplode();\n"
		);
		store.SetResource(sources);
		const ecs::Entity broken = script::MakeScript(store, path, "Broken", true);
		REQUIRE(store.SetParent(broken, store.FindFirstRoot("ReplicatedFirst")));
		store.SetAdoptOnly(true);

		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfClient();
		limits.EmptyLanguage = language;
		const auto runtime = script::MakeRuntime(store, language, limits);
		LogLines log;
		(void)runtime->UpdateScripts();

		const std::string line = log.Find({"script 'Broken'", "boom at startup"});
		INFO(line);
		REQUIRE_FALSE(line.empty());
		// The stack names the function that threw.
		CHECK(line.find("explode") != std::string::npos);
		CHECK(store.Has<script::Disabled>(broken));
	}
}

TEST_CASE("a client starts a script once what it is inside has arrived", "[scripting][startup]") {
	scene::RegisterSceneClasses();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const bool luau = language == script::Language::Luau;
		const std::string path = luau ? "inside.luau" : "inside.js";

		ecs::Store store("script.arriving");
		scene::InstallServices(store);
		const ecs::Entity player = scene::AddPlayer(store, "me", true, 1);
		store.SetResource(scene::LocalPlayer{player});
		script::SourceCache sources;
		sources.Set(
			core::Name(path),
			luau ? "Instance.new('Folder', workspace).Name = 'In ' .. script.Parent.Name\n"
				 : "Instance.new('Folder', workspace).Name = 'In ' + script.Parent.Name;\n"
		);
		store.SetResource(sources);
		const ecs::Entity inside = script::MakeScript(store, path, "Inside", true);
		const ecs::Entity holder = store.CreateInstance(ecs::Classes::Find(core::Name("Folder")), "Holder");
		REQUIRE(store.SetParent(holder, store.FindFirstRoot("ReplicatedFirst")));
		REQUIRE(store.SetParent(inside, holder));
		store.SetResource(world::Replica{});
		store.ResourceMutable<world::Replica>()->Arriving = {holder.Id};
		store.SetAdoptOnly(true);

		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfClient();
		limits.EmptyLanguage = language;
		const auto runtime = script::MakeRuntime(store, language, limits);
		CHECK(runtime->UpdateScripts() == 0);
		CHECK(runtime->UpdateScripts() == 0);
		CHECK_FALSE(store.Has<script::Disabled>(inside));

		store.ResourceMutable<world::Replica>()->Arriving.clear();
		CHECK(runtime->UpdateScripts() == 1);
		INFO(runtime->LastError());
		CHECK(store.FindFirstChild(scene::WorkspaceOf(store), "In Holder") != ecs::NULL_ENTITY);
		CHECK(runtime->UpdateScripts() == 0);
	}
}

TEST_CASE(
	"a script that fails after its first wait is logged with its name and stack", "[scripting][startup]"
) {
	scene::RegisterSceneClasses();
	for (const bool replica : {false, true}) {
		for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
			CAPTURE(replica, static_cast<int>(language));
			const bool luau = language == script::Language::Luau;
			const std::string path = luau ? "late.luau" : "late.js";

			ecs::Store store("script.late.errors");
			scene::InstallServices(store);
			const ecs::Entity player = scene::AddPlayer(store, "me", true, 1);
			store.SetResource(scene::LocalPlayer{player});
			script::SourceCache sources;
			sources.Set(
				core::Name(path),
				luau ? "local function explode()\n\terror('boom after wait')\nend\ntask.wait()\nexplode()\n"
					 : "function explode() {\n\tthrow new Error('boom after wait');\n}\n"
					   "(async () => {\n\tawait task.wait(0);\n\texplode();\n})();\n"
			);
			store.SetResource(sources);
			const ecs::Entity late = script::MakeScript(store, path, "Late", replica);
			REQUIRE(store.SetParent(
				late, store.FindFirstRoot(replica ? "ReplicatedFirst" : "ServerScriptService")
			));
			if (replica) store.SetAdoptOnly(true);

			script::RuntimeLimits limits;
			limits.Role = replica ? script::HostRole::OfClient() : script::HostRole{.Server = true};
			limits.EmptyLanguage = language;
			const auto runtime = script::MakeRuntime(store, language, limits);
			LogLines log;
			(void)runtime->UpdateScripts();
			for (int beat = 0; beat < 5; ++beat) {
				store.AdvanceTick(1.0f / 60.0f);
				(void)runtime->Heartbeat(1.0f / 60.0f);
			}

			const std::string line = log.Find({"Late", "boom after wait"});
			INFO(line);
			REQUIRE_FALSE(line.empty());
			CHECK(line.find("explode") != std::string::npos);
		}
	}
}

TEST_CASE("every resumed wait and handler that fails is logged once, named", "[scripting][startup]") {
	scene::RegisterSceneClasses();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const bool luau = language == script::Language::Luau;
		const std::string path = luau ? "waits.luau" : "waits.js";

		ecs::Store store("script.wait.errors");
		scene::InstallServices(store);
		script::SourceCache sources;
		// One failure after WaitForChild, one in a deferred task, one in a
		// connection handler.
		sources.Set(
			core::Name(path),
			luau ? "local function afterChild()\n\terror('boom after child')\nend\n"
				   "local function deferred()\n\terror('boom deferred')\nend\n"
				   "local function handler()\n\terror('boom in handler')\nend\n"
				   "task.spawn(function() workspace:WaitForChild('Wake', 5); afterChild() end)\n"
				   "task.spawn(function() error('boom at once') end)\n"
				   "task.defer(deferred)\n"
				   "workspace.ChildAdded:Connect(handler)\n"
				 : "function afterChild() {\n\tthrow new Error('boom after child');\n}\n"
				   "function deferred() {\n\tthrow new Error('boom deferred');\n}\n"
				   "function handler() {\n\tthrow new Error('boom in handler');\n}\n"
				   "task.spawn(async () => { await workspace.WaitForChild('Wake', 5); afterChild(); });\n"
				   "task.spawn(() => { throw new Error('boom at once'); });\n"
				   "task.defer(async () => deferred());\n"
				   "workspace.ChildAdded.Connect(() => handler());\n"
		);
		store.SetResource(sources);
		const ecs::Entity waits = script::MakeScript(store, path, "Waits", false);
		REQUIRE(store.SetParent(waits, store.FindFirstRoot("ServerScriptService")));

		script::RuntimeLimits limits;
		limits.Role = script::HostRole{.Server = true};
		limits.EmptyLanguage = language;
		const auto runtime = script::MakeRuntime(store, language, limits);
		LogLines log;
		(void)runtime->UpdateScripts();
		const auto beat = [&] {
			store.AdvanceTick(1.0f / 60.0f);
			(void)runtime->Heartbeat(1.0f / 60.0f);
		};
		beat();
		const ecs::Entity wake =
			store.CreateInstance(ecs::Classes::Find(core::Name("Part")), std::string("Wake"));
		REQUIRE(store.SetParent(wake, scene::WorkspaceOf(store)));
		store.FlushSignals();
		for (int index = 0; index < 4; ++index)
			beat();

		for (const auto &[text, function] :
			 {std::pair{"boom after child", "afterChild"},
			  std::pair{"boom deferred", "deferred"},
			  std::pair{"boom in handler", "handler"}}) {
			const std::string line = log.Find({"script 'Waits'", text});
			INFO(text);
			REQUIRE_FALSE(line.empty());
			CHECK(line.find(function) != std::string::npos);
		}
		// The spawn that failed at once did not stop the script that spawned it.
		REQUIRE_FALSE(log.Find({"script 'Waits'", "boom at once"}).empty());
		CHECK_FALSE(store.Has<script::Disabled>(waits));
		// The host's own heartbeat line does not repeat a failure already named.
		CHECK(runtime->LastErrorLogged() == !runtime->LastError().empty());
	}
}

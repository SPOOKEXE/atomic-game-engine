#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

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

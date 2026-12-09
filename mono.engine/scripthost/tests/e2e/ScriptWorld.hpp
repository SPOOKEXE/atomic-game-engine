#pragma once

// What the scripthost e2e suites share: running a chunk, one beat of the world
// in `World::Tick`'s order, and the log scripts write into.
//
// Scripts record what they heard by appending `token;` to a string attribute
// named `Log` on the workspace. Both VMs freeze their globals and each Luau
// chunk has its own, so the world is the only place a later chunk and the C++
// side can both read.

#include <engine/core/Name.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string>
#include <string_view>

namespace engine::scripthost::e2e {

	// The Luau helper a chunk prepends to record a token.
	inline constexpr std::string_view LUAU_NOTE =
		"local function note(what)\n"
		"\tworkspace:SetAttribute('Log', (workspace:GetAttribute('Log') or '') .. what .. ';')\n"
		"end\n";

	// The JavaScript helper. Each chunk is wrapped in a block, because the
	// chunks share one scope and a second top-level `const` is a SyntaxError.
	inline constexpr std::string_view JS_NOTE =
		"const note = (what) => {\n"
		"\tworkspace.SetAttribute('Log', (workspace.GetAttribute('Log') ?? '') + what + ';');\n"
		"};\n";

	// Runs `source` and fails the case with the script's own error if it raised.
	inline void MustRun(script::Runtime &runtime, std::string_view source) {
		INFO(source);
		const bool ok = runtime.Run(std::string(source));
		INFO(runtime.LastError());
		REQUIRE(ok);
	}

	// Runs `source` with the language's `note` helper in scope.
	inline void MustRunNoted(script::Runtime &runtime, script::Language language, std::string_view source) {
		if (language == script::Language::Luau)
			MustRun(runtime, std::string(LUAU_NOTE) + std::string(source));
		else
			MustRun(runtime, "{\n" + std::string(JS_NOTE) + std::string(source) + "\n}");
	}

	// One beat: changes cleared, the tick advanced, scripts resumed and their
	// handlers run, then the barrier. A write made before a beat belongs to no
	// tick and is cleared by it, so a test that wrote during `Run` calls
	// `store.FlushSignals()` first.
	inline void Beat(ecs::Store &store, script::Runtime &runtime) {
		store.ClearChanges();
		store.AdvanceTick(store.Time().Delta);
		REQUIRE(runtime.Heartbeat(store.Time().Delta));
		store.FlushSignals();
	}

	// Everything the scripts noted so far.
	inline std::string Log(const ecs::Store &store) {
		ecs::AttributeValue value;
		if (!ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name("Log"), value)) return {};
		return value.String;
	}

	// How many times `token` was noted.
	inline size_t Heard(const ecs::Store &store, std::string_view token) {
		const std::string log = Log(store);
		const std::string wanted = std::string(token) + ";";
		size_t count = 0;
		size_t at = 0;
		while (at < log.size()) {
			const size_t end = log.find(';', at);
			if (log.compare(at, end + 1 - at, wanted) == 0) count++;
			at = end + 1;
		}
		return count;
	}

	// A number attribute on the workspace, zero when unset.
	inline double Counter(const ecs::Store &store, std::string_view name) {
		ecs::AttributeValue value;
		if (!ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name(name), value)) return 0.0;
		return value.Double;
	}
}

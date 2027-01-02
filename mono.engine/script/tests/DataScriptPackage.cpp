#include <engine/assets/ContentHash.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/DataScriptPackage.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <span>
#include <string>

TEST_SUITE_ID("engine.script.data-script-package")

namespace {
	using engine::script::HostRole;
	using engine::script::Language;
	using engine::script::Runtime;
	using engine::script::RuntimeLimits;

	class TestRuntime final : public Runtime {
	  public:
		explicit TestRuntime(engine::ecs::Store &store)
			: Runtime(
				  store,
				  RuntimeLimits{
					  .DataCapture = {},
					  .DataLifecycle = {},
					  .MemoryBytes = 64u * 1024u * 1024u,
					  .StepBudget = 200u * 1000u * 1000u,
					  .JobBudget = 100u * 1000u,
					  .Role = HostRole::OfServer(),
					  .Origin = engine::script::ScriptOrigin::Game,
					  .Capabilities = engine::script::ScriptCapabilities::World,
					  .PackageOnly = false,
				  }
			  ) {}

		bool Run(std::string_view, std::string_view) override {
			return true;
		}
		bool RunInstance(engine::ecs::Entity) override {
			return false;
		}
		bool Heartbeat(float) override {
			return true;
		}
		Language Which() const override {
			return Language::Luau;
		}
	};

	std::string HashOf(std::string_view text) {
		return engine::assets::Hasher::Of(std::as_bytes(std::span(text.data(), text.size()))).ToHex();
	}

	std::string Manifest(std::string_view source, std::string_view assets = "[]") {
		return "{\"format\":\"atomic.data-script.v1\",\"entry\":\"scripts/main.luau\",\"source_hash\":\"" +
			   HashOf(source) + "\",\"assets\":" + std::string(assets) +
			   ",\"parameters\":[{\"name\":\"count\",\"type\":\"integer\",\"value\":4}],\"capabilities\":["
			   "\"world\"],\"budget\":{\"source_bytes\":1024,\"asset_bytes\":1024,\"assets\":4,"
			   "\"parameters\":4},\"seed\":7}";
	}
}

TEST_CASE(
	"data-script package parses bounded typed inputs and refuses traversal, untyped values, unknown fields "
	"and bad escapes",
	"[script][data-script-package]"
) {
	const std::string source = "return 4";
	const auto parsed = engine::script::ParseDataScriptPackage(Manifest(source));
	REQUIRE(parsed);
	CHECK(parsed.Package->Entry == "scripts/main.luau");
	CHECK(parsed.Package->Parameters.size() == 1);
	CHECK(parsed.Package->Parameters.front().Value.Integer == 4);
	CHECK(
		engine::script::DataScriptSeedStream(7, "terrain") ==
		engine::script::DataScriptSeedStream(7, "terrain")
	);
	CHECK(
		engine::script::DataScriptSeedStream(7, "terrain") != engine::script::DataScriptSeedStream(7, "props")
	);

	const auto replaced = [&](std::string_view from, std::string_view to) {
		std::string manifest = Manifest(source);
		manifest.replace(manifest.find(from), from.size(), to);
		return manifest;
	};
	CHECK_FALSE(engine::script::ParseDataScriptPackage(replaced("scripts/main.luau", "../main.luau")));
	CHECK_FALSE(engine::script::ParseDataScriptPackage(replaced("\"integer\"", "\"boolean\"")));
	std::string unknown = Manifest(source);
	unknown.insert(unknown.size() - 1, ",\"future\":true");
	CHECK_FALSE(engine::script::ParseDataScriptPackage(unknown));

	// JSON unicode escapes decode strictly: a valid one names the same entry,
	// an unpaired surrogate and an embedded NUL are refused.
	const auto escaped =
		engine::script::ParseDataScriptPackage(replaced("scripts/main.luau", "scripts/m\\u0061in.luau"));
	REQUIRE(escaped);
	CHECK(escaped.Package->Entry == "scripts/main.luau");
	CHECK_FALSE(
		engine::script::ParseDataScriptPackage(replaced("scripts/main.luau", "scripts/\\uD800.luau"))
	);
	CHECK_FALSE(engine::script::ParseDataScriptPackage(replaced("count", "count\\u0000tail")));
}

TEST_CASE("runtime discard proof is sticky after retained host work", "[script][data-script-package]") {
	engine::ecs::Store store("discard-proof");
	TestRuntime runtime(store);
	CHECK(runtime.CanDiscardForWorldSwap());
	runtime.DeliverSettingsMenuAction(engine::core::Name("open-settings"));
	CHECK_FALSE(runtime.CanDiscardForWorldSwap());
}

TEST_CASE("no package can ask for the engine's own level", "[script][data-script-package][security]") {
	const std::string source = "return 4";
	std::string manifest = Manifest(source);
	REQUIRE(engine::script::ParseDataScriptPackage(manifest));
	const std::string word(
		engine::script::CapabilityName(engine::script::ScriptCapabilities::Engine)
	);
	for (const std::string &name : {word, std::string("Engine"), std::string("engine-host")}) {
		std::string asks = manifest;
		const std::string world = "[\"world\"]";
		asks.replace(asks.find(world), world.size(), "[\"world\",\"" + name + "\"]");
		const auto refused = engine::script::ParseDataScriptPackage(asks);
		CHECK_FALSE(refused);
		CHECK(refused.Error == "manifest capability is invalid or duplicated");
	}
}

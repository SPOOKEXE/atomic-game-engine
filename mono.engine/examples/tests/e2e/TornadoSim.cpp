// The authored TornadoSim world is a self-contained game asset. These checks run
// its shared modules on their own; the client and studio suites run the whole world.

#include <engine/assets/Packaged.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/DemosLoader.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.tornado-sim")
TEST_TIER("e2e")
TEST_DEPENDS("engine.examples.demos-loader")
TEST_DEPENDS("engine.scriptluau.runtime")

namespace {
	using Vector3Components = std::array<float, 3>;

	std::optional<Vector3Components> LocalVector3(const std::string &document, const std::string &name) {
		const std::regex assignment(
			"local\\s+" + name +
			"\\s*=\\s*Vector3\\.new\\(\\s*(-?[0-9]+(?:\\.[0-9]+)?)\\s*,\\s*"
			"(-?[0-9]+(?:\\.[0-9]+)?)\\s*,\\s*(-?[0-9]+(?:\\.[0-9]+)?)\\s*\\)"
		);
		std::smatch match;
		if (!std::regex_search(document, match, assignment)) {
			return std::nullopt;
		}
		return Vector3Components{std::stof(match[1]), std::stof(match[2]), std::stof(match[3])};
	}

	std::optional<std::array<int, 2>> PanelCanvasPixels(const std::string &document) {
		const std::regex assignment(
			R"(panel\.CanvasSize\s*=\s*UDim2\.new\(\s*0\s*,\s*([0-9]+)\s*,\s*0\s*,\s*([0-9]+)\s*\))"
		);
		std::smatch match;
		if (!std::regex_search(document, match, assignment)) {
			return std::nullopt;
		}
		return std::array<int, 2>{std::stoi(match[1]), std::stoi(match[2])};
	}

	std::optional<std::string> Source(const std::string &document, std::string_view path) {
		const std::string marker = "<Source path=\"" + std::string(path) + "\"><![CDATA[";
		const size_t begin = document.find(marker);
		if (begin == std::string::npos) return std::nullopt;
		const size_t sourceBegin = begin + marker.size();
		const size_t end = document.find("]]></Source>", sourceBegin);
		if (end == std::string::npos) return std::nullopt;
		return document.substr(sourceBegin, end - sourceBegin);
	}

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	std::filesystem::path WorldPath() {
		return engine::examples::DemosLoader().Resolve(
			engine::examples::DemoKind::World, "TornadoSim.aworld"
		);
	}

	std::string WorldDocument() {
		std::ifstream input(WorldPath(), std::ios::binary);
		REQUIRE(input);
		return std::string(std::istreambuf_iterator<char>(input), {});
	}

	// Runs one of the world's modules with checks placed before it returns its table.
	void RunModuleChecks(std::string_view path, std::string_view returned, std::string_view checks) {
		std::optional<std::string> source = Source(WorldDocument(), path);
		REQUIRE(source.has_value());
		const size_t end = source->rfind(returned);
		REQUIRE(end != std::string::npos);
		source->insert(end, checks);

		engine::ecs::Store store("tornado_module");
		engine::scene::EnsureClassTree();
		engine::scene::InstallServices(store);
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfClient();
		const auto runtime = engine::script::MakeRuntime(store, engine::script::Language::Luau, limits);
		REQUIRE(runtime != nullptr);
		const bool ran = runtime->Run(source->c_str());
		INFO(runtime->LastError());
		CHECK(ran);
	}
}

TEST_CASE("the TornadoSim camera frames the storm and its sounds are shipped", "[examples][tornado]") {
	const StagedAssets assets;
	const std::string document = WorldDocument();

	const std::optional<Vector3Components> cameraTarget = LocalVector3(document, "cameraTarget");
	const std::optional<Vector3Components> cameraHome = LocalVector3(document, "cameraHome");
	REQUIRE(cameraTarget.has_value());
	REQUIRE(cameraHome.has_value());
	const float targetFromStorm = std::hypot((*cameraTarget)[0], (*cameraTarget)[2] - 95.0f);
	const float eyeToTarget = std::sqrt(
		std::pow((*cameraTarget)[0] - (*cameraHome)[0], 2.0f) +
		std::pow((*cameraTarget)[1] - (*cameraHome)[1], 2.0f) +
		std::pow((*cameraTarget)[2] - (*cameraHome)[2], 2.0f)
	);
	CHECK(targetFromStorm < 300.0f);
	CHECK((*cameraTarget)[1] >= 40.0f);
	CHECK((*cameraTarget)[1] <= 100.0f);
	CHECK((*cameraHome)[0] < -80.0f);
	CHECK((*cameraHome)[2] < -50.0f);
	CHECK(2.0f * eyeToTarget * std::tan(68.0f * 0.5f * 0.0174532925f) >= 1.5f * 285.0f);

	// The panel scrolls, so every control below the first 884 pixels stays reachable.
	const std::optional<std::array<int, 2>> panelCanvas = PanelCanvasPixels(document);
	REQUIRE(panelCanvas.has_value());
	CHECK((*panelCanvas)[0] == 352);
	CHECK((*panelCanvas)[1] > 884);

	const std::filesystem::path shipped = engine::assets::PackagedRoot();
	for (const char *name :
		 {"demoassets/TornadoSim/audio/wind.wav",
		  "demoassets/TornadoSim/audio/circulation.wav",
		  "demoassets/TornadoSim/audio/rain.wav",
		  "demoassets/TornadoSim/audio/debris.wav",
		  "demoassets/TornadoSim/audio/thunder.wav"}) {
		INFO(name);
		CHECK(document.find('"' + std::string(name) + '"') != std::string::npos);
		const auto file = engine::assets::FindPackaged(shipped, name);
		REQUIRE(file.has_value());
		CHECK(std::filesystem::file_size(*file) > 1024U);
	}
}

TEST_CASE("TornadoSim presets fit the panel and reach the native storm whole", "[examples][tornado]") {
	const StagedAssets assets;
	RunModuleChecks("scripts/shared/TornadoSim/StormControls.luau", "return Controls", R"TORNADO(
local weather = Instance.new("WeatherCompute")
local vortex = Instance.new("WeatherVortex")
vortex.Parent = weather
local bounds = {}
for _, parameter in ipairs(Controls.parameters) do
	bounds[parameter.Key] = parameter
end
assert(#Controls.presets == 12)
assert(Controls.preset("EF6") == nil)
local function close(left: any, right: any): boolean
	if typeof(left) == "Vector3" then return (left - right).Magnitude < 0.001 end
	if type(left) == "number" then return math.abs(left - right) < 0.001 end
	return left == right
end
for _, name in ipairs(Controls.presets) do
	local preset = Controls.preset(name) :: Values
	-- The influence radius never falls below the core it finds.
	vortex.CoreRadiusMetres = preset.CoreRadiusMetres
	for key, value in pairs(preset) do
		local owner = Controls.owner(key, weather, vortex)
		owner[key] = value
		assert(close(owner[key], value), name .. " " .. key)
		local bound = bounds[key]
		if type(value) == "number" then
			assert(bound ~= nil and value >= bound.Min and value <= bound.Max, name .. " " .. key)
		end
	end
	for key in pairs(bounds) do
		assert(preset[key] ~= nil, name .. " leaves " .. key)
	end
end
)TORNADO");
}

TEST_CASE("TornadoSim storm rules hold their drag, wear, bend and sight fixtures", "[examples][tornado]") {
	const StagedAssets assets;
	RunModuleChecks("scripts/shared/TornadoSim/StormRules.luau", "return Rules", R"TORNADO(
local drag = Rules.dragForce(Vector3.new(10, 0, 0), Vector3.zero, 2, 1, 1, 0.1, 10)
assert(
	math.abs(drag.X - 122.5) < 0.00001 and drag.Y == 0 and drag.Z == 0,
	string.format("dragForce returned (%.9g, %.9g, %.9g), expected (122.5, 0, 0)", drag.X, drag.Y, drag.Z)
)
local cappedDrag = Rules.dragForce(Vector3.new(10, 0, 0), Vector3.zero, 2, 1, 1, 20, 10)
assert(math.abs(cappedDrag.X - 5) < 0.00001)
local integrity, broken = Rules.linkDamage(1, 200, 100, 2, 1, 0.5, true)
assert(math.abs(integrity - 0.775) < 0.00001 and not broken)
local brokenIntegrity, broke = Rules.linkDamage(1, 1000, 100, 2, 1, 0.5, true)
assert(brokenIntegrity == 0 and broke)
local bend, direction = Rules.vegetationStep(0, 0, Vector3.new(36, 0, 0), 0.5, 5, 72, 0.02)
assert(math.abs(bend - 0.025) < 0.00001 and math.abs(direction) < 0.00001)

local function air(wind: number, damage: number, cloud: number, influence: number): any
	return {
		WindMetresPerSecond = Vector3.new(wind, 0, 0),
		DamagePotential = damage,
		Condensation = cloud,
		Influence = influence,
	}
end
assert(Rules.damageBand(air(5, 0, 0, 0)) == "Safe")
assert(Rules.damageBand(air(5, 0.2, 0, 0)) == "Caution" and Rules.damageBand(air(39, 0, 0, 0)) == "Caution")
assert(Rules.damageBand(air(5, 0.52, 0, 0)) == "Destructive" and Rules.damageBand(air(73, 0, 0, 0)) == "Destructive")
assert(Rules.damageBand(air(5, 0.82, 0, 0)) == "Catastrophic" and Rules.damageBand(air(101, 0, 0, 0)) == "Catastrophic")
assert(Rules.visibility(air(0, 0, 0, 0), 0, 1, 300) == 300)
local rain = Rules.visibility(air(0, 0, 0, 1), 1, 1, 300)
local cloud = Rules.visibility(air(0, 0, 1, 1), 1, 1, 300)
assert(rain < 300 and cloud < rain and cloud > 0)
)TORNADO");
}

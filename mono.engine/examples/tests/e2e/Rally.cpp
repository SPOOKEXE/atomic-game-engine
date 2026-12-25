// The rally demo without a picture: every part of it builds, the keys drive the car along its road, and one
// key brings it back to the start. The car's own physics go the same way at any tick rate.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.examples.e2e.rally")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::scene::KeyCode;

	struct RallyAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		RallyAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~RallyAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// A folder that goes when the test ends.
	struct Folder {
		std::filesystem::path Path;

		explicit Folder(const std::string &name) : Path(std::filesystem::temp_directory_path() / name) {
			std::filesystem::create_directories(Path);
		}

		~Folder() {
			std::error_code ignored;
			std::filesystem::remove_all(Path, ignored);
		}
	};

	// Drives the car alone, on flat ground, and leaves what came of it on the workspace.
	constexpr const char *RATES = R"luau(local Vehicle = require(script.RallyDrive.Vehicle)

local function Flat(_x: number, _z: number): (number, Vector3, string)
	return 0, Vector3.yAxis, "Asphalt"
end

-- Up through the box, a turn, a slide on the handbrake and a stop, in seconds from the start.
local function Hands(at: number): Vehicle.Input
	local turning = at >= 7 and at < 10
	return {
		Steer = if turning then 0.6 else 0,
		Throttle = if at < 7 then 1 else 0,
		Brake = if at >= 11 then 1 else 0,
		Handbrake = at >= 9 and at < 9.6,
	}
end

for _, rate in { 30, 60, 240 } do
	local car = Vehicle.new(Flat)
	car:Place(CFrame.identity)
	local fastest, gear, widest = 0, 1, 0
	for tick = 0, 13 * rate - 1 do
		car:Step(Hands(tick / rate), 1 / rate)
		fastest = math.max(fastest, car.Speed)
		gear = math.max(gear, car.Box.Gear)
		widest = math.max(widest, math.abs(math.deg(car.Drift)))
	end
	workspace:SetAttribute(`Place{rate}`, car.Position)
	workspace:SetAttribute(`Speeds{rate}`, Vector3.new(fastest, car.Velocity.Magnitude, 0))
	workspace:SetAttribute(`Gear{rate}`, gear)
	workspace:SetAttribute(`Slide{rate}`, widest)
end

-- A post whose middle is exactly on the car's axis, while the car stands too far out to be moved by the first short tick.
local car = Vehicle.new(Flat)
car:Place(CFrame.new(100, 0, 100))
car:AddColliders({ { X = 100, Z = car.Position.Z, Radius = 0.2 } })
car:Step({ Steer = 0, Throttle = 0, Brake = 0, Handbrake = false }, 1e-9)
for _ = 1, 60 do
	car:Step({ Steer = 0, Throttle = 0, Brake = 0, Handbrake = false }, 1 / 60)
end
workspace:SetAttribute("Pushed", car.Position)
)luau";

	struct Rally {
		engine::ecs::Store World{"rally"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;
		Entity Car = engine::ecs::NULL_ENTITY;
		Vector3 Start;

		Rally() {
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfBoth();
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Rally.luau"), error, &Runtime, &limits
			);
			INFO(error);
			REQUIRE(loaded);
			World.SetResource(engine::scene::InputState{});
		}

		// One tick with these keys held.
		void Tick(std::initializer_list<KeyCode> keys) {
			auto *input = World.ResourceMutable<engine::scene::InputState>();
			input->Previous = input->Down;
			for (const KeyCode key : {KeyCode::W, KeyCode::R})
				input->Down.Set(key, std::ranges::find(keys, key) != keys.end());
			Systems.Tick(World, 1.0f / 60.0f);
			World.FlushSignals();
		}

		// How many parts of the demo are missing or failed, or -1 when it does not say.
		double Faults() {
			engine::ecs::AttributeValue value;
			const Entity folder = World.FindFirstChild(engine::scene::WorkspaceOf(World), "Rally");
			if (folder == engine::ecs::NULL_ENTITY ||
				!engine::ecs::GetAttribute(World, folder, engine::core::Name("Faults"), value))
				return -1.0;
			return value.Double;
		}

		Vector3 At() {
			return World.Get<engine::scene::Transform>(Car)->Frame.Position;
		}

		// The demo builds its parts over many ticks, and only then does the throttle move the car.
		bool Off() {
			for (int tick = 0; tick < 6000; ++tick) {
				Tick({KeyCode::W});
				if (Car == engine::ecs::NULL_ENTITY) {
					const Entity folder = World.FindFirstChild(engine::scene::WorkspaceOf(World), "Rally");
					if (folder != engine::ecs::NULL_ENTITY) Car = World.FindFirstChild(folder, "Car");
					if (Car != engine::ecs::NULL_ENTITY) Start = At();
				} else if ((At() - Start).Magnitude() > 1.0f) {
					return true;
				}
			}
			return false;
		}
	};
}

TEST_CASE("the rally car drives off under W and R brings it back", "[slow][examples][scene][rally]") {
	const RallyAssets assets;
	Rally rally;
	REQUIRE(rally.Off());
	INFO(rally.Runtime->LastError());

	// A missing library or one that fails leaves a grey stand-in that drives as well: only this tells.
	CHECK(rally.Faults() == 0.0);

	// Flat out for four seconds on a straight start: near 90 km/h, on the road and not in the air.
	float farthest = 0.0f, highest = 0.0f, stride = 0.0f;
	Vector3 before = rally.At();
	for (int tick = 0; tick < 4 * 60; ++tick) {
		rally.Tick({KeyCode::W});
		const Vector3 now = rally.At();
		farthest = std::max(farthest, (now - rally.Start).Magnitude());
		highest = std::max(highest, std::abs(now.Y - before.Y));
		stride = (now - before).Magnitude() * 60.0f;
		before = now;
	}
	CHECK(farthest > 40.0f);
	CHECK(stride > 18.0f);
	CHECK(stride < 35.0f);
	CHECK(highest < 0.2f);

	rally.Tick({KeyCode::R});
	rally.Tick({});
	CHECK((rally.At() - rally.Start).Magnitude() < 0.5f);
	for (int tick = 0; tick < 2 * 60; ++tick)
		rally.Tick({});
	CHECK((rally.At() - rally.Start).Magnitude() < 0.5f);
	CHECK(rally.Faults() == 0.0);
}

TEST_CASE("the rally car goes the same way at 30, 60 and 240 ticks a second", "[examples][rally]") {
	const RallyAssets assets;
	// Named as the demo is, for a scene finds its libraries by its own name.
	const Folder folder("atomic-engine-rally-rates");
	const std::filesystem::path scene = folder.Path / "Rally.luau";
	std::ofstream(scene) << RATES;

	engine::ecs::Store world{"rally.rates"};
	engine::ecs::Scheduler systems;
	engine::script::RuntimeLimits limits;
	limits.Role = engine::script::HostRole::OfServer();
	std::string error;
	const bool loaded = engine::examples::LoadScene(world, systems, scene.string(), error, nullptr, &limits);
	INFO(error);
	REQUIRE(loaded);

	const auto of = [&](const std::string &name) {
		engine::ecs::AttributeValue value;
		INFO(name);
		REQUIRE(
			engine::ecs::GetAttribute(
				world, engine::scene::WorkspaceOf(world), engine::core::Name(name), value
			)
		);
		return value;
	};
	const Vector3 place = of("Place240").Vector3, speeds = of("Speeds240").Vector3;
	CHECK(speeds.X > 33.0f);
	CHECK(speeds.X < 40.0f);
	CHECK(of("Gear240").Double == 4.0);
	CHECK(of("Slide240").Double > 20.0);
	for (const std::string rate : {"30", "60"}) {
		INFO(rate);
		CHECK((of("Place" + rate).Vector3 - place).Magnitude() < 2.0f);
		CHECK((of("Speeds" + rate).Vector3 - speeds).Magnitude() < 0.5f);
		CHECK(of("Gear" + rate).Double == 4.0);
		CHECK(std::abs(of("Slide" + rate).Double - of("Slide240").Double) < 2.0);
	}

	// Out by one side or one end of the car, and not to a place that is no number.
	const float pushed = (of("Pushed").Vector3 - Vector3{100.0f, 0.0f, 100.0f}).Magnitude();
	CHECK(pushed > 0.5f);
	CHECK(pushed < 4.0f);
}

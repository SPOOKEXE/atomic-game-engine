// The rally demo without a picture: every part of it builds, the keys drive the car along its road, and one
// key brings it back to the start. A pad does the same. The car's own physics go the same way at any tick
// rate.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Controller.hpp>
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

	// The car under a player's keys on flat tar: how far its tail comes out without the button, with it and
	// after it.
	constexpr const char *BUTTON = R"luau(local Controls = require(script.RallyDrive.Controls)
local Vehicle = require(script.RallyDrive.Vehicle)

local TICK = 1 / 60

local function Flat(_x: number, _z: number): (number, Vector3, string)
	return 0, Vector3.yAxis, "Asphalt"
end

local function At(kmh: number)
	local car = Vehicle.new(Flat)
	car:Place(CFrame.identity)
	car.Velocity = Vector3.new(0, 0, -kmh / 3.6)
	for _, wheel in car.Wheels do
		wheel.Turning = kmh / 3.6 / Vehicle.WheelRadius
	end
	car.Box.Gear = if kmh > 125 then 4 elseif kmh > 85 then 3 else 2
	return car, { Steer = 0, Throttle = 0, Brake = 0, Handbrake = false }
end

-- One tick of full throttle and full lock to the right. Gives the angle of the slide, positive for that side.
local function Tick(car: any, input: any, steer: boolean, pull: boolean): number
	local yaw = -car.Turn:VectorToObjectSpace(car.Spin).Y
	Controls.Hands(
		input,
		{ Left = false, Right = steer, Go = true, Stop = false, Pull = pull },
		TICK,
		{ Speed = car.Speed, Drift = car.Drift, Yaw = yaw }
	)
	car:Step(input, TICK)
	return -math.deg(car.Drift)
end

for _, kmh in { 60, 100, 140 } do
	local car, input = At(kmh)
	local widest = 0
	for _ = 1, 240 do
		widest = math.max(widest, math.abs(Tick(car, input, true, false)))
	end
	workspace:SetAttribute(`Holds{kmh}`, widest)

	car, input = At(kmh)
	local reached, least, most = 9, 180, 0
	for tick = 1, 360 do
		local angle = Tick(car, input, true, true)
		if angle > 20 then
			reached = math.min(reached, tick * TICK)
		end
		if tick > 60 then
			least, most = math.min(least, angle), math.max(most, angle)
		end
	end
	workspace:SetAttribute(`Out{kmh}`, reached)
	workspace:SetAttribute(`Angle{kmh}`, Vector3.new(least, most, 0))
	workspace:SetAttribute(`Kept{kmh}`, car.Velocity.Magnitude * 3.6 / kmh)

	-- Let go with the wheel straight and the throttle still open: within a second only what spinning wheels
	-- step out is left, and it does not go over to the other side.
	local late, over = 0, 0
	for tick = 1, 120 do
		local angle = Tick(car, input, false, false)
		if tick >= 60 then
			late = math.max(late, math.abs(angle))
		end
		over = math.max(over, -angle)
	end
	workspace:SetAttribute(`After{kmh}`, Vector3.new(late, over, 0))
end
)luau";

	// Runs a script beside the demo's libraries and hands out the numbers that it leaves on the workspace.
	struct Bench {
		Folder Place;
		engine::ecs::Store World{"rally.bench"};
		engine::ecs::Scheduler Systems;

		Bench(const std::string &name, const char *source) : Place(name) {
			// Named as the demo is, for a scene finds its libraries by its own name.
			const std::filesystem::path scene = Place.Path / "Rally.luau";
			std::ofstream(scene) << source;
			engine::script::RuntimeLimits limits;
			limits.Role = engine::script::HostRole::OfServer();
			std::string error;
			const bool loaded =
				engine::examples::LoadScene(World, Systems, scene.string(), error, nullptr, &limits);
			INFO(error);
			REQUIRE(loaded);
		}

		engine::ecs::AttributeValue Of(const std::string &name) {
			engine::ecs::AttributeValue value;
			INFO(name);
			REQUIRE(
				engine::ecs::GetAttribute(
					World, engine::scene::WorkspaceOf(World), engine::core::Name(name), value
				)
			);
			return value;
		}
	};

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
			World.SetResource(engine::scene::ControllerState{});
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

		// The first pad, plugged in from the first call on.
		engine::scene::ControllerSlot &Pad() {
			auto &pad = World.ResourceMutable<engine::scene::ControllerState>()->Slots[0];
			pad.Connected = pad.Mapped = true;
			return pad;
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

TEST_CASE("a pad drives the rally car, steers it and stops it", "[slow][examples][scene][rally]") {
	using engine::scene::ControllerAxis;
	const RallyAssets assets;
	Rally rally;
	REQUIRE(rally.Off());
	rally.Tick({KeyCode::R});
	const auto drive = [&](ControllerAxis axis, float value, int ticks) {
		rally.Pad().Axes[static_cast<size_t>(axis)] = value;
		for (int tick = 0; tick < ticks; ++tick)
			rally.Tick({});
		return (rally.At() - rally.Start).Magnitude();
	};

	// Plugged in and left alone it moves nothing.
	CHECK(drive(ControllerAxis::RightTrigger, 0.0f, 30) < 0.5f);
	CHECK(drive(ControllerAxis::RightTrigger, 1.0f, 2 * 60) > 8.0f);
	CHECK(drive(ControllerAxis::RightTrigger, 0.0f, 1) > 8.0f);

	// The brake stops it, and held on it backs.
	const float stopped = drive(ControllerAxis::LeftTrigger, 1.0f, 90);
	CHECK(stopped > 8.0f);
	CHECK(drive(ControllerAxis::LeftTrigger, 1.0f, 60) < stopped);
	drive(ControllerAxis::LeftTrigger, 0.0f, 1);

	// Y brings it back to the start, and stays there while it is held.
	const uint32_t restart = 1u << static_cast<uint8_t>(engine::scene::ControllerButton::Y);
	rally.Pad().Buttons |= restart;
	for (int tick = 0; tick < 10; ++tick)
		rally.Tick({});
	CHECK((rally.At() - rally.Start).Magnitude() < 0.5f);
	rally.Pad().Buttons &= ~restart;
	rally.Tick({});

	// The right stick turns the view and leaves the pedals alone.
	CHECK(drive(ControllerAxis::RightY, -1.0f, 60) < 0.5f);
	CHECK(drive(ControllerAxis::RightY, 1.0f, 60) < 0.5f);
	drive(ControllerAxis::RightY, 0.0f, 1);
	const auto heading = [&] {
		return rally.World.Get<engine::scene::Transform>(rally.Car)->Frame.LookVector();
	};
	CHECK(drive(ControllerAxis::RightTrigger, 1.0f, 2 * 60) > 8.0f);
	const Vector3 before = heading();
	drive(ControllerAxis::LeftX, 1.0f, 30);
	const Vector3 after = heading();
	// To the right seen from above, by more than five degrees.
	CHECK(before.X * after.Z - before.Z * after.X > 0.09f);
	CHECK(rally.Faults() == 0.0);
}

TEST_CASE("the rally car goes the same way at 30, 60 and 240 ticks a second", "[examples][rally]") {
	const RallyAssets assets;
	Bench bench("atomic-engine-rally-rates", RATES);
	const auto of = [&](const std::string &name) { return bench.Of(name); };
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

TEST_CASE("the rally car drifts while the button is held and only then", "[examples][rally]") {
	const RallyAssets assets;
	Bench bench("atomic-engine-rally-button", BUTTON);
	for (const std::string speed : {"60", "100", "140"}) {
		INFO(speed);
		CHECK(bench.Of("Holds" + speed).Double < 10.0);

		CHECK(bench.Of("Out" + speed).Double < 0.8);
		const Vector3 angle = bench.Of("Angle" + speed).Vector3;
		CHECK(angle.X > 15.0f);
		CHECK(angle.Y < 60.0f);
		CHECK(bench.Of("Kept" + speed).Double > 0.5);

		const Vector3 after = bench.Of("After" + speed).Vector3;
		CHECK(after.X < 10.0f);
		CHECK(after.Y < 5.0f);
	}
}

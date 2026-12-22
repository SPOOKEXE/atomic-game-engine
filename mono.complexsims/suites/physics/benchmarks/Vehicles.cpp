// What cars and limp characters cost a step, each row one step at 60 Hz.
//
// "Driving" runs 64 cars of ordinary parts, each turning a circle on one of four
// floor materials. "Parked" is the same cars with the handbrake on and nobody
// driving. "Limp" and "Standing" are 64 characters on one floor, the first with
// every one of them a ragdoll of six limbs lying where it fell and the second
// upright.

#include "../tests/fixtures/VehicleWorld.hpp"

#include <engine/core/Name.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/testing/Bench.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.vehicles")

using engine::core::Vector3;
using engine::ecs::Entity;
using engine::physics::testing::Car;
using engine::physics::testing::VehicleWorld;
using engine::testing::Consume;

namespace vehicles_bench {
	constexpr size_t COUNT = 64;
	constexpr size_t SIDE = 8;
	// Steps a sample runs; each row is the cost of one.
	constexpr size_t TICKS = 20;
	constexpr float SPACING = 16.0f;

	constexpr std::array<const char *, 4> FLOORS{"Concrete", "Grass", "Ice", "Sand"};

	Vector3 Place(size_t at) {
		const float half = SPACING * static_cast<float>(SIDE) / 2.0f;
		return {
			static_cast<float>(at % SIDE) * SPACING - half,
			0.0f,
			static_cast<float>(at / SIDE) * SPACING - half
		};
	}

	// One floor tile per quarter of the cars, each of its own material.
	struct Pack : VehicleWorld {
		std::vector<Car> Cars;

		explicit Pack(bool driving) : VehicleWorld(60.0f) {
			const float half = SPACING * static_cast<float>(SIDE) / 2.0f;
			for (size_t at = 0; at < FLOORS.size(); at++) {
				const float x = at % 2 == 0 ? -half / 2.0f : half / 2.0f;
				const float z = at < 2 ? -half / 2.0f : half / 2.0f;
				const Entity tile = Box({x, -0.4f, z}, {half / 2.0f, 0.5f, half / 2.0f}, 0.0f);
				Store.Set(tile, engine::scene::Surface{engine::core::Name(FLOORS[at])});
			}
			for (size_t at = 0; at < COUNT; at++)
				Cars.push_back(Build(Place(at)));
			const engine::scene::VehicleCommand command =
				driving ? engine::scene::VehicleCommand{0.5f, 0.6f, 0.0f, false}
						: engine::scene::VehicleCommand{0.0f, 0.0f, 0.0f, true};
			for (const Car &car : Cars)
				if (!Drive(car, command)) throw std::runtime_error("vehicles: a car refused its driver");
			Run(2.0f);
		}

		void Tick() {
			Step(GRAVITY);
			Consume(Speed(Cars.front()));
		}
	};

	struct Crowd : VehicleWorld {
		std::vector<Entity> Controllers;

		explicit Crowd(bool limp) : VehicleWorld(60.0f) {
			engine::physics::RegisterCharacterSystems(Systems);
			for (size_t at = 0; at < COUNT; at++) {
				engine::scene::CharacterDesc person;
				person.Frame = engine::core::CFrame(Place(at) * 0.25f);
				const Entity model = engine::scene::MakeCharacter(Store, person);
				const Entity controller = Store.CreateInstance(
					engine::ecs::Classes::Find(engine::core::Name("RagdollController")), "Ragdoll"
				);
				Store.SetParent(controller, model);
				engine::scene::RagdollController row =
					*Store.Get<engine::scene::RagdollController>(controller);
				row.Active = limp;
				row.AutoRecover = false;
				Store.Set(controller, row);
				Controllers.push_back(controller);
			}
			// Long enough that the last of the limp ones is asleep.
			Run(12.0f);
			if (limp && Store.Resource<engine::physics::PhysicsWorld>()->SleepingBodies() <
							COUNT * engine::scene::R6RagdollLimbs().size())
				throw std::runtime_error("vehicles: a ragdoll is still moving");
			size_t down = 0;
			for (const Entity controller : Controllers)
				down += Store.Get<engine::scene::RagdollController>(controller)->Limp ? 1 : 0;
			if (down != (limp ? COUNT : 0)) throw std::runtime_error("vehicles: the crowd is not as asked");
		}

		void Tick() {
			Step(GRAVITY);
			Consume(Store.Get<engine::scene::RagdollController>(Controllers.front())->Limp);
		}
	};
}

using namespace vehicles_bench;

BENCH("Driving · 64 cars on four materials", TICKS) {
	static std::unique_ptr<Pack> pack;
	if (pack == nullptr) pack = std::make_unique<Pack>(true);
	pack->Tick();
}

BENCH("Parked · the same 64 cars, handbrake on", TICKS) {
	static std::unique_ptr<Pack> pack;
	if (pack == nullptr) pack = std::make_unique<Pack>(false);
	pack->Tick();
}

BENCH("Limp · 64 ragdolls of six limbs, at rest", TICKS) {
	static std::unique_ptr<Crowd> crowd;
	if (crowd == nullptr) crowd = std::make_unique<Crowd>(true);
	crowd->Tick();
}

BENCH("Standing · the same 64 characters upright", TICKS) {
	static std::unique_ptr<Crowd> crowd;
	if (crowd == nullptr) crowd = std::make_unique<Crowd>(false);
	crowd->Tick();
}

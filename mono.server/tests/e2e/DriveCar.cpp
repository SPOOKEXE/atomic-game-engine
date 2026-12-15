// A player on another machine drives the driving range's car: walks up to it,
// steers it with the keys that walk, cannot put it somewhere else by saying so,
// gets out, and is seen to fall limp by a second player.
//
// One real server and two clients over UDP, on DrivingRange.luau with a few lines
// after it that hand the car over and knock the player down.
//
// Skipped when the server binary is not beside the test binary.

#include "../fixtures/ReplicationRemote.hpp"

#include <engine/replication/Submission.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <iterator>

TEST_SUITE_ID("server.e2e.drive-car")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.held-characters")
TEST_DEPENDS("engine.physics.owned-state")
TEST_DEPENDS("engine.physics.ragdolls")

using namespace server_replication_test;
namespace scene = engine::scene;
using engine::core::CFrame;
using engine::core::Vector3;

namespace {
	std::filesystem::path WriteRange() {
		const std::filesystem::path demo =
			engine::core::Paths::Base().parent_path() / "assets/examples/scripts/DrivingRange.luau";
		std::ifstream built(demo);
		REQUIRE(built);
		const std::string text{std::istreambuf_iterator<char>(built), std::istreambuf_iterator<char>()};
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / "server_e2e_drive_car";
		std::filesystem::create_directories(folder);
		std::ofstream file(folder / "DrivingRange.luau", std::ios::trunc);
		REQUIRE(file);
		file << text << R"(
local driver: Player? = nil
local given = false
RunService.Heartbeat:Connect(function()
	local humanoid = blue.Seat.Occupant
	if humanoid ~= nil then
		driver = Players:GetPlayerFromCharacter(humanoid.Parent :: Instance)
		if not given and driver ~= nil and math.abs(blue.Controller.Speed) > 4 then
			given = true
			blue.Chassis:SetNetworkOwner(driver)
		end
	elseif driver ~= nil and driver.Character ~= nil then
		local ragdoll = people[driver.Character]
		if ragdoll ~= nil then ragdoll.Active = true end
		driver = nil
	end
	workspace:SetAttribute("Given", given)
	workspace:SetAttribute("Owned", blue.Chassis:GetNetworkOwner() ~= nil)
end)
)";
		return folder / "DrivingRange.luau";
	}

	Entity BlueCar(Remote &viewer, std::string_view name) {
		const Entity car = viewer.World.FindFirstChild(scene::WorkspaceOf(viewer.World), "BlueCar");
		return car == engine::ecs::NULL_ENTITY ? car : viewer.World.FindFirstChild(car, name);
	}

	bool Flag(Remote &viewer, const char *name) {
		engine::ecs::AttributeValue value;
		return engine::ecs::GetAttribute(viewer.World, scene::WorkspaceOf(viewer.World), Name(name), value) &&
			   value.Bool;
	}

	Entity HumanoidOf(Remote &viewer, Entity player) {
		const Entity model = scene::CharacterOf(viewer.World, player);
		const Character *rig =
			model == engine::ecs::NULL_ENTITY ? nullptr : viewer.World.Get<Character>(model);
		return rig == nullptr ? engine::ecs::NULL_ENTITY : rig->Humanoid;
	}

	Entity RagdollOf(Remote &viewer, Entity player) {
		const Entity model = scene::CharacterOf(viewer.World, player);
		return model == engine::ecs::NULL_ENTITY ? model : viewer.World.FindFirstChild(model, "Ragdoll");
	}
}

TEST_CASE("a remote player drives a car, cannot teleport it, and falls limp", "[server][vehicles][ragdoll]") {
	if (!ServerAvailable()) {
		SKIP("the server program is not built into this preset");
	}

	Remote first;
	REQUIRE(first.Start(0, WriteRange().string(), {"--seconds", "90"}));
	REQUIRE(first.Join(400));
	Remote second;
	REQUIRE(second.Connect(first.Port));
	REQUIRE(second.Join(400));
	const auto pressing = [&](const Vector3 &move, bool jump, auto &&done) {
		return first.Wait(
			[&] {
				first.Walk(move, jump);
				second.Tick();
				return done();
			},
			4000
		);
	};

	Entity seat, chassis;
	REQUIRE(pressing({}, false, [&] {
		chassis = BlueCar(first, "Chassis");
		seat = chassis == engine::ecs::NULL_ENTITY ? chassis : first.World.FindFirstChild(chassis, "Seat");
		return seat != engine::ecs::NULL_ENTITY && RagdollOf(first, first.Mine) != engine::ecs::NULL_ENTITY;
	}));
	const auto at = [&](Remote &viewer) { return viewer.World.Get<Transform>(chassis)->Frame.Position; };

	// On foot to the door, steering by where this client sees itself.
	bool sitting = false;
	for (int tick = 0; tick < 4000 && !sitting; tick++) {
		const Vector3 to = at(first) - first.MyPosition();
		first.Walk(Vector3{to.X, 0, to.Z}.Unit());
		first.Tick();
		second.Tick();
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
		sitting = first.World.Get<scene::Seat>(seat)->Occupant == HumanoidOf(first, first.Mine);
	}
	REQUIRE(sitting);

	// The keys that walked now drive, and both players see it.
	const Vector3 parked = at(first);
	REQUIRE(pressing({0, 0, -1}, false, [&] {
		return at(first).Z < parked.Z - 6.0f && at(second).Z < parked.Z - 6.0f && Flag(first, "Owned");
	}));

	// It is this player's to place now, and a place a long way off is not believed.
	const Vector3 claimed{90, 40, 90};
	const std::array<Entity, 1> entities{chassis};
	const std::array<Name, 1> components{Name("scene.Transform")};
	float farthest = 0.0f;
	uint64_t claims = 0;
	REQUIRE(pressing({}, false, [&] {
		Store scratch("claim");
		scratch.CreateAt(chassis);
		scratch.Set(chassis, Transform{CFrame(claimed)});
		(void)first.Link->SubmitState(
			engine::replication::BuildSubmission(
				scratch, first.Link->Applied() + claims, entities, components
			),
			first.Now
		);
		claims++;
		farthest = std::max(farthest, (at(second) - parked).Magnitude());
		return Flag(first, "Given") && !Flag(first, "Owned");
	}));
	INFO("claims " << claims << ", farthest " << farthest);
	CHECK((at(second) - claimed).Magnitude() > 60.0f);
	CHECK(farthest < 60.0f);

	// Out with the jump, and down: the second player sees the limbs hang.
	REQUIRE(pressing({}, true, [&] {
		const Entity ragdoll = RagdollOf(second, first.Mine);
		return ragdoll != engine::ecs::NULL_ENTITY &&
			   second.World.Get<scene::RagdollController>(ragdoll)->Limp &&
			   scene::RagdollBodies(second.World, ragdoll).size() == scene::R6RagdollLimbs().size();
	}));
	CHECK(first.World.Get<scene::Seat>(seat)->Occupant == engine::ecs::NULL_ENTITY);
	// A bystander may be down as well.
	CHECK(scene::PoseRagdolls(second.World) >= scene::R6RagdollLimbs().size());

	// And sees them stand up again.
	REQUIRE(pressing({}, false, [&] {
		const Entity ragdoll = RagdollOf(second, first.Mine);
		return !second.World.Get<scene::RagdollController>(ragdoll)->Limp;
	}));
	CHECK(
		scene::CharacterStateOf(second.World, HumanoidOf(second, first.Mine)) != Name(scene::RAGDOLL_STATE)
	);
}

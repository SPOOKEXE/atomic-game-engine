// A character that is only ever told where to go, and picks its own clips.
//
// An authority world with the default controller over a floor, as
// `CharacterController.cpp` builds it. The rig, the library and the matcher are
// made by a script through the public methods, and the character is steered by
// writing its intent: nothing here names a clip but to check one.

#include "MotionMatching.hpp"

#include <engine/assets/PoseDatabase.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.motion-matching")
TEST_DEPENDS("engine.game.charactercontroller")
TEST_DEPENDS("engine.assets.pose-database")

using namespace engine;

namespace game_motion_matching_test {
	constexpr float TICK = 1.0f / 60.0f;

	// A body on the walker with the library's own bones, and a matcher on it.
	constexpr const char *SETUP = R"(
local database = Instance.new('MotionDatabase')
database.Name = 'Locomotion'
database.Parent = workspace
database:BuildLocomotion()
assert(#database:GetClips() == 73, `the library holds {#database:GetClips()} clips`)

local body = Instance.new('SkinnedMeshPart')
body.Name = 'Body'
body.RigId = 'Humanoid'
body.Parent = workspace:FindFirstChild('Walker')
local bones = {}
for index, joint in database:GetLocomotionRig() do
	local bone = Instance.new('Bone')
	bone.Name = joint.Name
	bone.RestCFrame = joint.Rest
	bone.Parent = if joint.Parent == 0 then body else bones[joint.Parent]
	bones[index] = bone
end
body.JointCount = #bones
body:SetBones(bones)

local animator = Instance.new('Animator')
animator.Rig = body
animator.Parent = body
local matcher = animator:LoadMotionMatcher(database)
assert(matcher:IsA('AnimationTrack') and matcher:IsA('MotionMatcher'))
assert(matcher:GetMatchInfo().Clip == '')
matcher:Play(0)
assert(not pcall(function() animator:LoadMotionMatcher(body) end))
)";

	struct World {
		ecs::Store Store{"motion-matching"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		ecs::Entity Model, Humanoid, Matcher;
		uint32_t Lease = 0;

		World() {
			game::RegisterGameClasses();
			scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			Box({0.0f, -1.0f, 0.0f}, {400.0f, 2.0f, 400.0f});
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);
			scene::RegisterAnimationClockSystem(Systems);
			game::RegisterRootMotionSystem(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			limits.EmptyLanguage = script::Language::Luau;
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);

			scene::CharacterDesc desc;
			desc.Name = "Walker";
			Model = scene::MakeCharacter(Store, desc);
			REQUIRE(Store.SetParent(Model, scene::WorkspaceOf(Store)));
			Humanoid = Store.Get<scene::Character>(Model)->Humanoid;
			Lease = scene::AcquireDriver(Store, Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY);
			REQUIRE(Lease != 0);
			Script(SETUP);
			Store.Query<const scene::MotionMatcher>().Each(
				[&](ecs::Entity entity, const scene::MotionMatcher &) { Matcher = entity; }
			);
			REQUIRE(Matcher != ecs::NULL_ENTITY);
		}

		void Script(const std::string &source) {
			const bool ran = Runtime->Luau()->Run(source, "test");
			INFO(Runtime->Luau()->LastError());
			REQUIRE(ran);
		}

		void Box(const core::Vector3 &at, const core::Vector3 &size) {
			scene::PartDesc desc;
			desc.Frame = core::CFrame(at);
			desc.Size = size;
			desc.Simulated = false;
			Store.SetParent(scene::MakePart(Store, desc), scene::WorkspaceOf(Store));
		}

		const scene::AnimationTrack &Track() const {
			return *Store.Get<scene::AnimationTrack>(Matcher);
		}
		const scene::MotionMatcherState &State() const {
			return *Store.Get<scene::MotionMatcherState>(Matcher);
		}
		std::string Clip() const {
			const ecs::Entity clip = Track().Clip;
			return Store.Alive(clip) ? std::string(Store.InstanceNameOf(clip).Text()) : std::string();
		}

		// Holds one request for `ticks`, recording what played on each.
		void Hold(int ticks, const core::Vector3 &move, const core::Vector3 &facing = {}) {
			for (int tick = 0; tick < ticks; tick++) {
				REQUIRE(scene::WriteIntent(Store, Humanoid, Lease, move, false, facing));
				Systems.Tick(Store, TICK);
				Names.push_back(Clip());
				Times.push_back(Track().TimePosition);
			}
		}

		std::vector<std::string> Names;
		std::vector<float> Times;
	};

	bool Has(const std::string &text, std::string_view part) {
		return text.find(part) != std::string::npos;
	}
}

TEST_CASE("a character told only where to go walks, turns, strafes and stops", "[animation][characters]") {
	using namespace game_motion_matching_test;
	const core::Vector3 forward{0.0f, 0.0f, -1.0f}, right{1.0f, 0.0f, 0.0f};
	const auto play = [&](World &world) {
		world.Hold(60, {});
		CHECK(world.Clip() == "Idle");
		CHECK(world.State().Jumps == 1);

		// It leaves standing by a clip that starts, within a quarter second.
		world.Hold(15, forward);
		INFO("starting with " << world.Clip());
		CHECK(world.Clip() != "Idle");
		CHECK(world.Track().TransitionSerial != 0);
		CHECK(world.Track().TransitionHundredths == 25);
		CHECK(world.Track().InPlace);

		// Settled, it runs one loop and stops looking for better.
		world.Hold(105, forward);
		CHECK(world.Clip() == "Run");
		const uint32_t settled = world.State().Jumps;
		world.Hold(120, forward);
		CHECK(world.Clip() == "Run");
		CHECK(world.State().Jumps - settled <= 1);

		// A quarter turn is taken by a clip that turns, and then it runs on.
		const uint32_t running = world.State().Jumps;
		world.Hold(20, right);
		CHECK(world.State().Jumps > running);
		world.Hold(100, right);
		CHECK(world.Clip() == "Run");

		// The same way on, looking the way it first ran: a strafe to the right.
		world.Hold(150, right, forward);
		CHECK(world.Clip() == "RunRight");
		// Backwards.
		world.Hold(150, forward * -1.0f, forward);
		CHECK(world.Clip() == "RunBack");
		// Half the speed asks for a slower gait.
		world.Hold(180, forward * 0.3f, forward);
		CHECK(world.Clip() == "Walk");
		world.Hold(180, {});
		CHECK(world.Clip() == "Idle");

		// Searching stays at its own pace, not once a tick, and reads less than all.
		const scene::MotionMatcherState &state = world.State();
		CHECK(state.Searches < world.Names.size() / 5);
		const assets::PoseDatabase *library =
			game::PoseDatabaseOf(world.Store, world.Store.Get<scene::MotionMatcher>(world.Matcher)->Database);
		REQUIRE(library != nullptr);
		CHECK(state.Compared < library->FrameCount());
		world.Script(
			"local info = workspace.Walker.Body:FindFirstChildOfClass('Animator')"
			":FindFirstChildOfClass('MotionMatcher'):GetMatchInfo()\n"
			"assert(info.Clip == 'Idle' and info.Searches > 0 and info.Changes > 5 and info.Speed < 0.01 "
			"and math.abs(info.Velocity.Magnitude - info.Speed) < 1e-4)"
		);
	};
	World first, second;
	play(first);
	play(second);
	// Nothing in the choice comes from a clock, an address or a hash order.
	CHECK(first.Names == second.Names);
	CHECK(first.Times == second.Times);

	// A wall stops the body, and the legs with it, though the walk is still asked for.
	const scene::Transform placed =
		*first.Store.Get<scene::Transform>(first.Store.Get<scene::Character>(first.Model)->Root);
	first.Box(placed.Frame.Position + core::Vector3{0.0f, 0.0f, -8.0f}, core::Vector3{40.0f, 20.0f, 2.0f});
	first.Hold(180, forward);
	CHECK(first.Clip() == "Idle");
}

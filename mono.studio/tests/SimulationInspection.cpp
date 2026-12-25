// What Studio's Simulation section, Statistics rows, Explorer marks and
// "Character Tiers" labels read: tier rows by humanoid, tier counts, the
// humanoid a selection stands for, an animator's tracks, and the joint count
// against physics' cap. The panels need a window; these reads do not.

#include "SimulationInspection.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("studio.simulationinspection")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;
using namespace studio;

namespace {
	struct Scene {
		Store World{"simulation_inspection"};
		Scene() {
			RegisterSceneClasses();
			InstallServices(World);
		}

		Entity Character(float x) {
			CharacterDesc desc;
			desc.Frame = CFrame(Vector3{x, 3.0f, 0.0f});
			return MakeCharacter(World, desc);
		}
	};
}

TEST_CASE("simulation inspection reads characters, animators and joints", "[studio][characters][physics]") {
	SECTION("a selection inside a character resolves to its humanoid and tier row") {
		Scene scene;
		const Entity near = scene.Character(0.0f);
		const Entity far = scene.Character(40.0f);
		const Entity humanoid = scene.World.Get<engine::scene::Character>(near)->Humanoid;
		const Entity root = scene.World.Get<engine::scene::Character>(near)->Root;

		CHECK(CharacterHumanoidOf(scene.World, near) == humanoid);
		CHECK(CharacterHumanoidOf(scene.World, root) == humanoid);
		CHECK(CharacterHumanoidOf(scene.World, humanoid) == humanoid);
		CHECK(CharacterHumanoidOf(scene.World, WorkspaceOf(scene.World)) == NULL_ENTITY);

		// No tier pass yet: every humanoid counts as untiered and has no row.
		CHECK(CountCharacterTiers(scene.World).Untiered == 2);
		CHECK(CharacterTiers(scene.World).empty());

		scene.World.AdvanceTick(1.0f / 60.0f);
		(void)UpdateCharacterFidelity(scene.World);
		const Entity farHumanoid = scene.World.Get<engine::scene::Character>(far)->Humanoid;
		scene.World.GetMutable<CharacterFidelity>(farHumanoid)->Tier = SimulationTier::Dormant;

		const CharacterTierCounts counts = CountCharacterTiers(scene.World);
		CHECK(counts.Untiered == 0);
		CHECK(counts.Tiers[static_cast<size_t>(SimulationTier::Full)] == 1);
		CHECK(counts.Tiers[static_cast<size_t>(SimulationTier::Dormant)] == 1);

		// A replica keeps the authority's ids, so a handle from either store finds
		// the row in the authority's list.
		const std::vector<CharacterTierEntry> tiers = CharacterTiers(scene.World);
		REQUIRE(tiers.size() == 2);
		const CharacterFidelity *row = FindCharacterTier(tiers, farHumanoid);
		REQUIRE(row != nullptr);
		CHECK(row->Tier == SimulationTier::Dormant);
		CHECK(FindCharacterTier(tiers, root) == nullptr);
	}

	SECTION("a character's animator lists its tracks with their clips") {
		Scene scene;
		const Entity model = scene.Character(0.0f);
		const Entity humanoid = scene.World.Get<engine::scene::Character>(model)->Humanoid;
		const Entity animator = AnimatorOfHumanoid(scene.World, humanoid);
		REQUIRE(animator != NULL_ENTITY);
		CHECK(AnimatorTracks(scene.World, animator).empty());

		const Entity clip = scene.World.CreateInstance(Classes::Find(Name("Animation")), "Walk");
		const Entity track = scene.World.CreateInstance(Classes::Find(Name("AnimationTrack")), "WalkTrack");
		REQUIRE(scene.World.SetParent(track, animator));
		AnimationTrack state;
		state.Clip = clip;
		state.Weight = 0.5f;
		state.Priority = AnimationPriority::Movement;
		state.Playing = true;
		scene.World.Set(track, state);

		const std::vector<AnimatorTrackEntry> tracks = AnimatorTracks(scene.World, animator);
		REQUIRE(tracks.size() == 1);
		CHECK(tracks[0].Track == track);
		CHECK(tracks[0].Clip == Name("Walk"));
		CHECK(tracks[0].Row.Weight == 0.5f);
		CHECK(DescribePriority(tracks[0].Row.Priority) == "Movement");

		// What sits beside the tracks is read from anywhere in the character.
		CHECK(InspectMotion(scene.World, humanoid).Empty());
		const Entity matcher = scene.World.CreateInstance(Classes::Find(Name("MotionMatcher")), "Matcher");
		REQUIRE(scene.World.SetParent(matcher, animator));
		scene.World.Set(matcher, state);
		engine::scene::MotionMatcherState searched;
		searched.Searches = 3;
		searched.Cost = 0.5f;
		scene.World.Set(matcher, searched);
		const Entity feet = scene.World.CreateInstance(Classes::Find(Name("FootLockController")), "Feet");
		REQUIRE(scene.World.SetParent(feet, animator));
		const Entity face = scene.World.CreateInstance(Classes::Find(Name("FaceController")), "Face");
		REQUIRE(scene.World.SetParent(face, animator));
		scene.World.GetMutable<engine::scene::FaceController>(face)->Expression = Name("Smile");
		const MotionView motion = InspectMotion(scene.World, humanoid);
		REQUIRE(motion.Matchers.size() == 1);
		CHECK(motion.Matchers[0].Clip == Name("Walk"));
		CHECK(motion.Matchers[0].State.Searches == 3);
		REQUIRE(motion.Feet.size() == 1);
		CHECK_FALSE(motion.Feet[0].Held[0]);
		REQUIRE(motion.Faces.size() == 1);
		CHECK(motion.Faces[0].Expression == Name("Smile"));
		CHECK_FALSE(motion.Faces[0].Speech);
		// A folder is not walked for the characters in it.
		CHECK(InspectMotion(scene.World, WorkspaceOf(scene.World)).Empty());
	}

	SECTION("the joint count reads against the cap and marks the joints left out") {
		Scene scene;
		const Entity workspace = WorkspaceOf(scene.World);
		const auto part = [&](const char *name) {
			const Entity made = scene.World.CreateInstance(Classes::Find(Name("Part")), name);
			scene.World.Set(made, Transform{});
			REQUIRE(scene.World.SetParent(made, workspace));
			return made;
		};
		const Entity first = part("First");
		const Entity second = part("Second");
		const auto weld = [&] {
			const Entity made = scene.World.CreateInstance(Classes::Find(Name("WeldConstraint")), "Weld");
			REQUIRE(scene.World.SetParent(made, first));
			scene.World.Set(made, WeldConstraint{first, second});
			return made;
		};
		const Entity kept = weld();
		const Entity dropped = weld();
		REQUIRE(kept.Id < dropped.Id);

		JointCapView view = ReadJointCap(scene.World);
		CHECK(view.Joints == 2);
		CHECK(view.Cap == engine::physics::PhysicsWorkLimits{}.Joints);
		CHECK(view.Inactive == 0);
		CHECK_FALSE(view.OverCap());
		CHECK(IsJointRow(scene.World, kept));
		CHECK_FALSE(IsJointRow(scene.World, first));
		CHECK_FALSE(JointPastCap(scene.World, dropped));

		// What physics writes for a cap of one.
		scene.World.SetResource(JointAdmission{2, 1, kept.Id});
		view = ReadJointCap(scene.World);
		CHECK(view.Joints == 2);
		CHECK(view.Inactive == 1);
		CHECK_FALSE(JointPastCap(scene.World, kept));
		CHECK(JointPastCap(scene.World, dropped));
		// An instance above the last admitted id that is not a joint is not marked.
		const Entity late = part("Late");
		REQUIRE(late.Id > kept.Id);
		CHECK_FALSE(JointPastCap(scene.World, late));
	}
}

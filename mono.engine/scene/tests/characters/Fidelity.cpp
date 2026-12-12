// Character simulation tiers: the distance policy and its hysteresis, the
// tick schedule, possession, importance and promotion, and the pose cadence
// presentation derives from them.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/UpdateCadence.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.scene.fidelity")
TEST_DEPENDS("engine.scene.intent")

using namespace engine::scene;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	struct Town {
		Store World{"fidelity"};
		Town() {
			RegisterSceneClasses();
			InstallServices(World);
		}

		Entity Character(const Vector3 &feet) {
			CharacterDesc desc;
			desc.Frame = CFrame(feet);
			return MakeCharacter(World, desc);
		}

		Entity Humanoid(Entity model) const {
			return World.Get<engine::scene::Character>(model)->Humanoid;
		}

		const CharacterFidelity &Row(Entity model) const {
			const CharacterFidelity *row = FidelityOf(World, Humanoid(model));
			REQUIRE(row != nullptr);
			return *row;
		}

		void Tick() {
			World.AdvanceTick(TICK);
			(void)UpdateCharacterFidelity(World);
		}
	};
}

TEST_CASE("a tier needs the hysteresis past a boundary to change", "[scene][characters][fidelity]") {
	const CharacterFidelitySettings settings;
	CHECK(TierForDistance(settings, 10.0f, SimulationTier::Full) == SimulationTier::Full);
	// Just past the boundary is not far enough to leave Full.
	CHECK(
		TierForDistance(settings, settings.ReducedDistance + 1.0f, SimulationTier::Full) ==
		SimulationTier::Full
	);
	CHECK(
		TierForDistance(
			settings, settings.ReducedDistance + settings.Hysteresis + 0.1f, SimulationTier::Full
		) == SimulationTier::Reduced
	);
	// And just inside it is not near enough to come back.
	CHECK(
		TierForDistance(settings, settings.ReducedDistance - 1.0f, SimulationTier::Reduced) ==
		SimulationTier::Reduced
	);
	CHECK(
		TierForDistance(
			settings, settings.ReducedDistance - settings.Hysteresis - 0.1f, SimulationTier::Reduced
		) == SimulationTier::Full
	);
	CHECK(TierForDistance(settings, 1000.0f, SimulationTier::Full) == SimulationTier::Dormant);
	CHECK(TierForDistance(settings, 70.0f, SimulationTier::Dormant) == SimulationTier::Coarse);
}

TEST_CASE("a tiered character is due once per interval on its phase", "[scene][characters][fidelity]") {
	const Entity humanoid(0x100000007ull);
	CharacterFidelity row;
	row.Interval = 4;
	CHECK(StepTicksDue(row, humanoid, 10) == 1);

	// Stepping every time it is due covers every tick exactly once.
	uint64_t covered = 0;
	std::vector<uint64_t> steps;
	for (uint64_t tick = 10; tick < 50; ++tick) {
		const uint32_t ticks = StepTicksDue(row, humanoid, tick);
		if (ticks == 0) continue;
		CHECK(ticks <= row.Interval);
		covered += ticks;
		row.LastStepTick = tick;
		steps.push_back(tick);
	}
	CHECK(covered == steps.back() - 10 + 1);
	for (size_t index = 1; index < steps.size(); ++index)
		CHECK(steps[index] - steps[index - 1] <= 4);
	// After the first step, every step lands on the phase slot.
	for (size_t index = 1; index < steps.size(); ++index)
		CHECK((steps[index] + FidelityPhase(humanoid, 4)) % 4 == 0);
}

TEST_CASE(
	"character.tier tiers by distance and holds possessed characters Full", "[scene][characters][fidelity]"
) {
	Town town;
	const Entity near = town.Character(Vector3{5.0f, 0.0f, 0.0f});
	const Entity far = town.Character(Vector3{70.0f, 0.0f, 0.0f});
	const Entity lost = town.Character(Vector3{400.0f, 0.0f, 0.0f});

	// No viewer at all: nothing is degraded.
	town.Tick();
	CHECK(town.Row(far).Tier == SimulationTier::Full);
	CHECK(town.Row(far).Reason == FidelityReason::Unobserved);

	const Entity player = AddPlayer(town.World, "Viewer");
	const Entity body = town.Character(Vector3{0.0f, 0.0f, 0.0f});
	REQUIRE(AddRosterCharacter(town.World, player, body));
	REQUIRE(SetActiveCharacter(town.World, player, body));
	town.Tick();
	CHECK(town.Row(body).Tier == SimulationTier::Full);
	CHECK(town.Row(body).Reason == FidelityReason::Possessed);
	CHECK(town.Row(near).Tier == SimulationTier::Full);
	CHECK(town.Row(near).Reason == FidelityReason::Near);
	CHECK(town.Row(far).Tier == SimulationTier::Coarse);
	CHECK(town.Row(far).Interval == 4);
	CHECK(town.Row(far).Reason == FidelityReason::Far);
	CHECK(town.Row(lost).Tier == SimulationTier::Dormant);

	// The viewer walking off leaves its own body Full, wherever it is.
	town.World.GetMutable<Transform>(town.World.Get<engine::scene::Character>(body)->Root)->Frame =
		CFrame(Vector3{2000.0f, 0.0f, 0.0f});
	town.Tick();
	CHECK(town.Row(body).Tier == SimulationTier::Full);
	CHECK(town.Row(near).Tier == SimulationTier::Dormant);

	// Important beats distance.
	REQUIRE(SetCharacterImportant(town.World, town.Humanoid(lost), true));
	town.Tick();
	CHECK(town.Row(lost).Tier == SimulationTier::Full);
	CHECK(town.Row(lost).Reason == FidelityReason::Important);

	// And the switch turns tiers off.
	CharacterFidelitySettings off;
	off.Enabled = false;
	town.World.SetResource(off);
	town.Tick();
	CHECK(town.Row(near).Tier == SimulationTier::Full);
	CHECK(town.Row(near).Reason == FidelityReason::Disabled);
}

TEST_CASE("damage, death and Promote hold Full for a bounded time", "[scene][characters][fidelity]") {
	Town town;
	const Entity player = AddPlayer(town.World, "Viewer");
	const Entity body = town.Character(Vector3{0.0f, 0.0f, 0.0f});
	REQUIRE(AddRosterCharacter(town.World, player, body));
	REQUIRE(SetActiveCharacter(town.World, player, body));
	const Entity far = town.Character(Vector3{300.0f, 0.0f, 0.0f});
	town.Tick();
	REQUIRE(town.Row(far).Tier == SimulationTier::Dormant);

	// A hit that does not kill still promotes.
	CHECK_FALSE(TakeDamage(town.World, town.Humanoid(far), 10.0f));
	town.Tick();
	CHECK(town.Row(far).Tier == SimulationTier::Full);
	CHECK(town.Row(far).Reason == FidelityReason::Promoted);

	// Two seconds of ticks hold it; a few more let it go.
	const int held = static_cast<int>(CharacterFidelitySettings{}.PromotionSeconds / TICK);
	for (int tick = 1; tick < held; ++tick)
		town.Tick();
	CHECK(town.Row(far).Tier == SimulationTier::Full);
	for (int tick = 0; tick < 3; ++tick)
		town.Tick();
	CHECK(town.Row(far).Tier == SimulationTier::Dormant);

	REQUIRE(PromoteCharacter(town.World, town.Humanoid(far), 0.5f));
	town.Tick();
	CHECK(town.Row(far).Reason == FidelityReason::Promoted);
	for (int tick = 0; tick < 40; ++tick)
		town.Tick();
	CHECK(town.Row(far).Tier == SimulationTier::Dormant);

	// A replica decides nothing.
	town.World.SetAdoptOnly(true);
	CHECK_FALSE(PromoteCharacter(town.World, town.Humanoid(far), 1.0f));
}

TEST_CASE("an untiered character's pose cadence follows the camera", "[scene][characters][fidelity]") {
	Town town;
	const Entity model = town.Character(Vector3{80.0f, 0.0f, 0.0f});
	const Entity animator = town.World.FindFirstChildWhichIsA(town.Humanoid(model), AnimatorClass(), false);
	REQUIRE(animator != engine::ecs::NULL_ENTITY);

	// No camera: full rate.
	town.World.SetResource(ActiveCamera{});
	auto cadence = CharacterPoseCadence(town.World, animator);
	REQUIRE(cadence.has_value());
	CHECK(cadence->Domains[static_cast<size_t>(UpdateDomain::VisualPose)].IntervalTicks == 1);
	CHECK(ValidUpdateCadence(*cadence));

	const Entity camera = town.World.CreateInstance(CameraClass(), "Eye");
	town.World.Set(camera, Transform{CFrame(Vector3{0.0f, 0.0f, 0.0f})});
	town.World.SetResource(ActiveCamera{camera});
	cadence = CharacterPoseCadence(town.World, animator);
	REQUIRE(cadence.has_value());
	CHECK(cadence->Domains[static_cast<size_t>(UpdateDomain::VisualPose)].IntervalTicks == 4);
	CHECK(cadence->Identity == town.World.InstanceNameOf(model));

	// The authority's row wins where there is one.
	(void)UpdateCharacterFidelity(town.World);
	REQUIRE(SetCharacterImportant(town.World, town.Humanoid(model), true));
	(void)UpdateCharacterFidelity(town.World);
	cadence = CharacterPoseCadence(town.World, animator);
	CHECK(cadence->Domains[static_cast<size_t>(UpdateDomain::VisualPose)].IntervalTicks == 1);

	// Nothing for an animator outside a character.
	CHECK_FALSE(CharacterPoseCadence(town.World, camera).has_value());
}

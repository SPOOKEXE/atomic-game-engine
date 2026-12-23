// The motion demo as a standalone client runs it: MotionMatching.luau's runner
// is driven by its own bot, its clips picked, posed, its feet held and its
// ponytail swung by the systems a client registers. The numbers here are the
// ones docs/engine/MOTION.md gives.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/AnimatorSamples.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/FootLock.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <client/Scene.hpp>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("client.motion-demo")
TEST_TIER("e2e")
TEST_DEPENDS("engine.game.motion-matching")
TEST_DEPENDS("engine.render.animation")
TEST_DEPENDS("engine.scene.footlock")
TEST_DEPENDS("engine.scene.faces")
TEST_DEPENDS("client.scene.tick")

using namespace engine;
using core::Name;
using core::Vector3;

namespace client_motion_demo_test {
	constexpr float TICK = 1.0f / 60.0f;

	struct Demo {
		std::filesystem::path Previous = core::Paths::Assets();
		ecs::Store World{"motion-demo"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Scripts;
		ecs::Entity Body, Matcher, Animator, Head;
		std::array<ecs::Entity, 2> Feet;
		std::vector<ecs::Entity> Hair;

		Demo() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
			parallel::Jobs::Start(2);
			REQUIRE(
				client::BuildScriptedWorld(
					World, Systems, examples::ExamplePath("MotionMatching.luau"), 0, &Scripts
				)
			);
			const ecs::Entity workspace = scene::WorkspaceOf(World);
			World.Query<const scene::MotionMatcher>().Each(
				[&](ecs::Entity entity, const scene::MotionMatcher &) { Matcher = entity; }
			);
			REQUIRE(Matcher != ecs::NULL_ENTITY);
			Animator = scene::AnimatorOfTrack(World, Matcher);
			Body = scene::RigFor(World, Animator);
			// `SetGeometry` gives way until its mesh is in, so the head is there a
			// few ticks after the runner.
			for (int tick = 0; tick < 600 && Head == ecs::NULL_ENTITY; tick++) {
				Systems.Tick(World, TICK);
				Head = World.FindFirstChild(workspace, "TalkingHead");
			}
			INFO("the scene script said: " << Scripts->Luau()->LastError());
			REQUIRE(Head != ecs::NULL_ENTITY);
			World.EachDescendant(Body, [&](ecs::Entity entity) {
				if (World.Get<scene::Bone>(entity) == nullptr) return;
				const std::string_view name = World.InstanceNameOf(entity).Text();
				if (name == "LeftFoot") Feet[0] = entity;
				if (name == "RightFoot") Feet[1] = entity;
				if (name.starts_with("Hair")) Hair.push_back(entity);
			});
			REQUIRE(Hair.size() == 5);
		}
		~Demo() {
			parallel::Jobs::Stop();
			core::Paths::SetAssetsOverride(Previous);
		}
		Demo(const Demo &) = delete;
		Demo &operator=(const Demo &) = delete;

		// Where the ball of a foot is drawn, and whether its clip has it planted.
		Vector3 Ball(size_t side) const {
			return scene::ResolveBone(World, Feet[side])
				.PointToWorldSpace(scene::FootLockController{}.BallOffset);
		}
		bool Planted(size_t side) const {
			const scene::AnimatorSample *sample = scene::AnimatorSampleOf(World, Animator);
			const scene::AnimatorCurve *curve =
				sample == nullptr ? nullptr
								  : sample->Find(Name(side == 0 ? "LeftFootContact" : "RightFootContact"));
			return curve != nullptr && curve->Now > 0.5f;
		}
		// How far the sole, heel or toe, is under the floor, which is at 0.
		float Sunk(size_t side) const {
			const core::CFrame foot = scene::ResolveBone(World, Feet[side]);
			const float heel = foot.PointToWorldSpace({0.0f, -0.29f, 0.08f}).Y;
			const float toe = foot.PointToWorldSpace({0.0f, -0.3f, -0.42f}).Y;
			return std::max(-std::min(heel, toe), 0.0f);
		}
		// Whether the ball is down where the built-in rig stands. A foot can
		// only slide on what it touches.
		bool OnFloor(size_t side) const {
			constexpr float STANDING = scene::CHARACTER_HEIGHT * -0.5f, TOUCHING = 0.12f;
			const core::CFrame &rig = World.Get<scene::Transform>(scene::RigFor(World, Animator))->Frame;
			return rig.PointToObjectSpace(Ball(side)).Y < STANDING + TOUCHING;
		}
	};

	struct Walk {
		// Metres the body went, the balls of planted feet slid on the floor, and
		// went in all while planted, and the frames a clip had a foot planted.
		double Travelled = 0.0, Slid = 0.0, Drifted = 0.0;
		int Planted = 0;
		std::set<std::string> Clips;
		// The farthest any foot moved within one frame relative to the body.
		float Snap = 0.0f;
		// The deepest a sole went under the floor, and the frames it was more
		// than a thumb's width under.
		float Deepest = 0.0f;
		int Under = 0;
	};

	Walk Measure(Demo &demo, int ticks) {
		Walk walk;
		std::array<Vector3, 2> balls{demo.Ball(0), demo.Ball(1)};
		std::array<bool, 2> planted{demo.Planted(0), demo.Planted(1)};
		std::array<bool, 2> touched{demo.OnFloor(0), demo.OnFloor(1)};
		Vector3 body = demo.World.Get<scene::Transform>(demo.Body)->Frame.Position;
		for (int tick = 0; tick < ticks; tick++) {
			demo.Systems.Tick(demo.World, TICK);
			const Vector3 now = demo.World.Get<scene::Transform>(demo.Body)->Frame.Position;
			const Vector3 went{now.X - body.X, 0.0f, now.Z - body.Z};
			walk.Travelled += went.Magnitude();
			for (size_t side = 0; side < 2; side++) {
				const Vector3 ball = demo.Ball(side), step = ball - balls[side];
				const float sunk = demo.Sunk(side);
				walk.Deepest = std::max(walk.Deepest, sunk);
				walk.Under += sunk > 0.05f;
				const bool down = demo.Planted(side), touching = demo.OnFloor(side);
				if (down && planted[side]) {
					const double slid = Vector3{step.X, 0.0f, step.Z}.Magnitude();
					walk.Drifted += slid;
					if (touching && touched[side]) walk.Slid += slid;
					walk.Planted++;
				}
				walk.Snap = std::max(walk.Snap, (step - went).Magnitude());
				balls[side] = ball;
				planted[side] = down;
				touched[side] = touching;
			}
			body = now;
			const ecs::Entity clip = demo.World.Get<scene::AnimationTrack>(demo.Matcher)->Clip;
			if (demo.World.Alive(clip)) walk.Clips.emplace(demo.World.InstanceNameOf(clip).Text());
		}
		return walk;
	}
}

TEST_CASE("the motion demo's runner keeps its planted feet still", "[demo][animation]") {
	using namespace client_motion_demo_test;
	// Eighteen seconds is once round the course.
	constexpr int COURSE = 18 * 60;
	const auto once = [](bool held, bool warped) {
		Demo demo;
		demo.World.Query<scene::FootLockController>().Each([&](ecs::Entity, scene::FootLockController &feet) {
			feet.LockFeet = held;
			feet.StrideWarp = warped ? 1.0f : 0.0f;
		});
		(void)Measure(demo, 30);
		return Measure(demo, COURSE);
	};
	const Walk loose = once(false, false), warped = once(false, true), held = once(true, true);
	const auto rate = [](const Walk &walk) { return walk.Slid / walk.Travelled; };
	std::cout << "motion demo: body " << loose.Travelled << " m; planted feet slid " << loose.Slid
			  << " m as posed, " << warped.Slid << " m with the stride fitted, " << held.Slid
			  << " m held; in all while planted " << loose.Drifted << " m, " << warped.Drifted << " m, "
			  << held.Drifted << " m; farthest foot step in a frame " << loose.Snap << " m loose, "
			  << held.Snap << " m held; soles at most " << loose.Deepest << " m under the floor loose, "
			  << held.Deepest << " m held, more than 0.05 m under in " << loose.Under << " and " << held.Under
			  << " of " << COURSE * 2 << "\n";

	// Holding feet moves neither the body nor the choice of clips.
	CHECK(held.Travelled == Catch::Approx(loose.Travelled));
	CHECK(held.Clips == loose.Clips);
	CHECK(held.Planted == loose.Planted);
	CHECK(loose.Travelled > 60.0);
	CHECK(loose.Clips.size() > 8);
	CHECK(loose.Clips.contains("Idle"));
	// The gate of the plan: a quarter of the travel at most.
	CHECK(rate(held) < rate(loose) * 0.25);
	// The body stands on the floor: only a tipped heel or toe dips into it.
	CHECK(loose.Deepest < 0.1f);
	CHECK(held.Deepest < 0.1f);
	// Nor does a foot jump about to stay put.
	CHECK(held.Snap < loose.Snap * 1.5f + 0.1f);
}

TEST_CASE("the motion demo's ponytail and faces hold up at any frame rate", "[demo][animation]") {
	using namespace client_motion_demo_test;
	Demo demo;
	const auto spread = [&] {
		float worst = 0.0f;
		for (size_t bone = 1; bone < demo.Hair.size(); bone++) {
			const Vector3 a = scene::ResolveBone(demo.World, demo.Hair[bone - 1]).Position;
			const Vector3 b = scene::ResolveBone(demo.World, demo.Hair[bone]).Position;
			REQUIRE(std::isfinite(b.X + b.Y + b.Z));
			worst = std::max(worst, std::abs((b - a).Magnitude() - std::hypot(0.26f, 0.02f)));
		}
		return worst;
	};
	// How far the ponytail's joints go into the capsule along the back.
	const auto depth = [&] {
		float worst = -1.0f;
		demo.World.Query<const scene::DeformCollider>().Each([&](ecs::Entity,
																 const scene::DeformCollider &back) {
			const core::CFrame frame = demo.World.Get<scene::Transform>(demo.Body)->Frame * back.Offset;
			for (size_t bone = 1; bone < demo.Hair.size(); bone++) {
				Vector3 at =
					frame.PointToObjectSpace(scene::ResolveBone(demo.World, demo.Hair[bone]).Position);
				at.Y -= std::clamp(at.Y, back.Length * -0.5f, back.Length * 0.5f);
				worst = std::max(worst, back.Radius - at.Magnitude());
			}
		});
		return worst;
	};
	// Fast, slow, and changing from frame to frame: no link stretches and the
	// hair stays out of the back.
	float stretched = 0.0f, deepest = -1.0f, swung = 0.0f, loudest = 0.0f;
	std::set<std::string> feelings;
	int frame = 0;
	const auto run = [&](float seconds, auto step) {
		for (float at = 0.0f; at < seconds;) {
			const float delta = step(frame++);
			at += delta;
			demo.Systems.Tick(demo.World, delta);
			stretched = std::max(stretched, spread());
			deepest = std::max(deepest, depth());
			const core::CFrame root = scene::ResolveBone(demo.World, demo.Hair[0]);
			const Vector3 tip = scene::ResolveBone(demo.World, demo.Hair.back()).Position;
			swung = std::max(swung, std::abs(root.PointToObjectSpace(tip).Z));
			for (const scene::MorphWeight &shown : scene::ShownMorphWeights(demo.World, demo.Head))
				if (shown.Target == Name("jawOpen")) loudest = std::max(loudest, shown.Weight);
			demo.World.Query<const scene::FaceController>().Each([&](ecs::Entity,
																	 const scene::FaceController &face) {
				feelings.emplace(face.Expression.Text());
			});
		}
	};
	run(4.0f, [](int) { return 1.0f / 60.0f; });
	run(3.0f, [](int) { return 1.0f / 144.0f; });
	run(3.0f, [](int) { return 1.0f / 30.0f; });
	run(3.0f, [](int at) { return at % 7 == 0 ? 1.0f / 15.0f : at % 2 == 0 ? 1.0f / 120.0f : 1.0f / 50.0f; });
	std::cout << "motion demo: ponytail links off by " << stretched << " m at most, " << deepest
			  << " m into the back, tip " << swung << " m out\n";
	CHECK(stretched < 0.01f);
	CHECK(deepest < 0.02f);
	CHECK(swung > 0.1f);

	// The head talks and changes its face, and both faces reach the device.
	CHECK(loudest > 0.4f);
	CHECK(feelings.size() >= 4);
	CHECK(scene::MorphShapesOf(demo.World, demo.Head).size() > 20);
	scene::MeshDeformRows rows;
	scene::CollectMeshDeformers(demo.World, rows);
	size_t faces = 0;
	for (const scene::MeshDeformRow &row : rows.Rows)
		faces += row.Morphs.empty() ? 0 : 1;
	CHECK(faces == 2);
}

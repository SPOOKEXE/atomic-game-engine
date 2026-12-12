// One goal: a chain of hinged links hung from an anchored post holds together
// while it swings, and lets go where a joint is switched off.
//
// Eight small links a metre apart, each hinged to the next about world Z, start
// level and fall under gravity through the whole physics step: integrate,
// contacts, then the constraint joint pass. Along the way it checks every
// joint's two attachments stay together, the swing stays in the hinge plane,
// the chain swings down past the post and back, and that disabling the top
// joint drops the whole chain while the joints below it still hold.

#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.physics.e2e.joint_chain")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.joints")
TEST_DEPENDS("engine.physics.pipeline")

using namespace engine;

namespace {
	constexpr float STEP = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;
	constexpr size_t LINKS = 8;
	constexpr float SPACING = 1.0f;
	// The joint pass is iterative, so a joint opens up while the chain whips
	// and closes again after. Measured on this chain: at most 0.22 m, at the
	// tip during the fastest whip, and about a centimetre on average. A joint
	// that let go would open by metres.
	constexpr float HELD_PEAK = 0.3f;
	constexpr float HELD_MEAN = 0.02f;

	// Attachment frame whose X axis points along world Z, the hinge axis.
	core::CFrame AlongZ(const core::Vector3 &position) {
		return core::CFrame(position) *
			   core::CFrame::FromAxisAngle(core::Vector3::YAxis, -std::numbers::pi_v<float> / 2.0f);
	}

	struct Chain {
		ecs::Store Store{"physics_e2e.joint_chain"};
		ecs::Scheduler Systems;
		ecs::Entity Workspace;
		ecs::Entity Post;
		std::array<ecs::Entity, LINKS> Links{};
		// Each joint's two attachments, top joint first.
		std::array<std::array<ecs::Entity, 2>, LINKS> Ends{};
		std::array<ecs::Entity, LINKS> Joints{};

		Chain() {
			scene::RegisterSceneClasses();
			Workspace = scene::InstallServices(Store);
			physics::PreparePhysicsWorld(Store, 4.0f);
			Systems.Add("test.gravity", ecs::Phase::PreSimulation, [](ecs::Store &store) {
				const float delta = store.Time().Delta;
				store.Each<scene::Motion>([delta](ecs::Entity, scene::Motion &motion) {
					motion.Linear.Y -= GRAVITY * delta;
				});
			});
			physics::RegisterPhysicsSystems(Systems);

			// Links small enough that neighbours a metre apart never touch, so
			// only the joints hold them together.
			Post = Part({0.0f, 0.0f, 0.0f}, true);
			ecs::Entity above = Post;
			const float half = SPACING * 0.5f;
			for (size_t index = 0; index < LINKS; ++index) {
				Links[index] = Part({SPACING * float(index + 1), 0.0f, 0.0f}, false);
				Ends[index] = {
					Attach(above, AlongZ({half, 0.0f, 0.0f})),
					Attach(Links[index], AlongZ({-half, 0.0f, 0.0f}))
				};
				Joints[index] = Join(Ends[index][0], Ends[index][1]);
				above = Links[index];
			}
		}

		ecs::Entity Part(const core::Vector3 &position, bool anchored) {
			scene::PartDesc desc;
			desc.Frame = core::CFrame(position);
			desc.Size = {0.3f, 0.3f, 0.3f};
			desc.Simulated = !anchored;
			const ecs::Entity part = scene::MakePart(Store, desc);
			Store.SetParent(part, Workspace);
			return part;
		}

		ecs::Entity Attach(ecs::Entity part, const core::CFrame &frame) {
			const ecs::Entity attachment = Store.CreateInstance(scene::AttachmentClass(), "Attachment");
			Store.SetParent(attachment, part);
			Store.Set(attachment, scene::Attachment{frame, {}});
			return attachment;
		}

		ecs::Entity Join(ecs::Entity attachment0, ecs::Entity attachment1) {
			const ecs::Entity owner =
				Store.CreateInstance(ecs::Classes::Find(core::Name("HingeConstraint")), "HingeConstraint");
			Store.SetParent(owner, Workspace);
			scene::Constraint joint = *Store.Get<scene::Constraint>(owner);
			joint.Attachment0 = attachment0;
			joint.Attachment1 = attachment1;
			Store.Set(owner, joint);
			return owner;
		}

		void Tick() {
			Systems.Tick(Store, STEP);
		}

		core::Vector3 Position(ecs::Entity part) const {
			return Store.Get<scene::Transform>(part)->Frame.Position;
		}

		// Where an attachment is in the world.
		core::Vector3 WorldOf(ecs::Entity attachment) const {
			const ecs::Entity part = Store.ParentOf(attachment);
			return (Store.Get<scene::Transform>(part)->Frame *
					Store.Get<scene::Attachment>(attachment)->Frame)
				.Position;
		}

		// The sum of every joint's gap.
		float TotalGap() const {
			float total = 0.0f;
			for (size_t index = 0; index < LINKS; ++index)
				total += (WorldOf(Ends[index][0]) - WorldOf(Ends[index][1])).Magnitude();
			return total;
		}

		// The widest gap between a joint's two attachments, from joint `first` on.
		float WidestGap(size_t first = 0) const {
			float widest = 0.0f;
			for (size_t index = first; index < LINKS; ++index)
				widest = std::max(widest, (WorldOf(Ends[index][0]) - WorldOf(Ends[index][1])).Magnitude());
			return widest;
		}
	};
}

TEST_CASE("a hinged chain holds while it swings and drops where a joint is off", "[physics][joints][e2e]") {
	Chain chain;
	const ecs::Entity tip = chain.Links.back();
	REQUIRE(chain.WidestGap() < 1e-4f);

	// Four seconds of swinging: every joint holds, nothing leaves the hinge
	// plane, and the tip swings down below the post and back up past level on
	// the other side's way.
	float widest = 0.0f;
	double total = 0.0;
	float offPlane = 0.0f;
	float lowest = 0.0f;
	bool passedUnder = false;
	for (int tick = 0; tick < 240; ++tick) {
		chain.Tick();
		widest = std::max(widest, chain.WidestGap());
		total += chain.TotalGap();
		for (const ecs::Entity link : chain.Links)
			offPlane = std::max(offPlane, std::abs(chain.Position(link).Z));
		const core::Vector3 at = chain.Position(tip);
		lowest = std::min(lowest, at.Y);
		passedUnder = passedUnder || (at.X < 0.0f && at.Y < -1.0f);
	}
	const double mean = total / (240.0 * double(LINKS));
	CAPTURE(widest, mean, offPlane, lowest);
	CHECK(widest < HELD_PEAK);
	CHECK(mean < HELD_MEAN);
	CHECK(offPlane < 0.01f);
	// The tip hangs 7.5 m from the hinge, so a straight drop puts it near -7.5.
	CHECK(lowest < -6.0f);
	CHECK(lowest > -float(LINKS) * SPACING - 0.5f);
	CHECK(passedUnder);
	// Every link stays within reach of the post along the chain.
	for (size_t index = 0; index < LINKS; ++index)
		CHECK(chain.Position(chain.Links[index]).Magnitude() < SPACING * float(index + 1) + HELD_PEAK);

	// Switching the top joint off lets the whole chain fall away from the
	// post, and the seven joints below it keep holding as it falls.
	scene::Constraint top = *chain.Store.Get<scene::Constraint>(chain.Joints[0]);
	top.Enabled = false;
	chain.Store.Set(chain.Joints[0], top);
	widest = 0.0f;
	for (int tick = 0; tick < 120; ++tick) {
		chain.Tick();
		widest = std::max(widest, chain.WidestGap(1));
	}
	CHECK(widest < HELD_PEAK);
	CHECK(chain.Position(chain.Links.front()).Magnitude() > 5.0f);
	CHECK(chain.Position(tip).Y < -15.0f);
}

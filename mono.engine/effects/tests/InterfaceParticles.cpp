// The particles of a `ParticleEmitter2D`: that they are born where and go where the
// element they hang under says, that they follow it or stay behind, that they come
// and go with it, and that none of it makes the interface compile again.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.effects.interface_particles")
TEST_DEPENDS("engine.effects.particles")

using namespace engine;
using Catch::Approx;
using core::Name;
using core::UDim2;
using core::Vector2;
using ecs::Entity;
using effects::InterfaceEmitter;
using effects::InterfaceEmitterAim;
using effects::InterfaceEmitterShape;
using effects::InterfaceParticle;
using effects::InterfaceParticleFrame;
using effects::InterfaceParticles;
using effects::ParticleEmitter;

namespace {
	constexpr double STEP = 1.0 / 60.0;

	// A panel of 200 by 100 pixels at (100, 50), and an emitter in it that is off.
	struct World {
		ecs::Store Rows{"interface_particles_test"};
		gui::CompileRequest Request;
		gui::Compiled List;
		InterfaceParticleFrame Frame;
		Entity Screen, Panel, Emitter;
		double Seconds = 10.0;

		World() {
			effects::RegisterEffectClasses();
			Request.Display.Width = 800.0f;
			Request.Display.Height = 600.0f;
			const Entity container = Rows.CreateInstance(ecs::Classes::Find(Name("Instance")), "StarterGui");
			Screen = Make("ScreenGui", container);
			Panel = Make("Frame", Screen);
			auto &element = *Rows.GetMutable<gui::Element>(Panel);
			element.Position = UDim2{0.0f, 100.0f, 0.0f, 50.0f};
			element.Size = UDim2{0.0f, 200.0f, 0.0f, 100.0f};
			Emitter = Still(Panel);
		}

		Entity Make(std::string_view name, Entity parent) {
			const Entity made = Rows.CreateInstance(ecs::Classes::Find(Name(name)));
			REQUIRE(Rows.SetParent(made, parent));
			return made;
		}

		// An emitter that is off, whose particles would live for a minute where they are.
		Entity Still(Entity parent) {
			const Entity made = Make("ParticleEmitter2D", parent);
			auto &settings = *Rows.GetMutable<ParticleEmitter>(made);
			settings.Enabled = false;
			settings.Speed = {0.0f, 0.0f};
			settings.Lifetime = {60.0f, 60.0f};
			settings.Size = core::NumberSequence{10.0f};
			return made;
		}

		ParticleEmitter &Settings() {
			return *Rows.GetMutable<ParticleEmitter>(Emitter);
		}

		InterfaceEmitter &Flat() {
			return *Rows.GetMutable<InterfaceEmitter>(Emitter);
		}

		// One frame of a client.
		const std::vector<InterfaceParticle> &Step(double delta = STEP) {
			Seconds += delta;
			List.Rebuild(Rows, Request);
			effects::AdvanceInterfaceParticles(Rows, List.Commands(), List.Signature(), Seconds, Frame);
			return Frame.Particles;
		}

		const std::vector<InterfaceParticle> &Burst(uint32_t count) {
			effects::ClearParticles(Rows, Emitter);
			Step();
			REQUIRE(effects::EmitParticles(Rows, Emitter, count));
			Step();
			return Step();
		}
	};

	Vector2 Mean(const std::vector<InterfaceParticle> &rows) {
		Vector2 sum;
		for (const InterfaceParticle &row : rows)
			sum = sum + row.Position;
		return sum / static_cast<float>(std::max<size_t>(rows.size(), 1));
	}

	core::Rect Reach(const std::vector<InterfaceParticle> &rows) {
		core::Rect reach{rows.front().Position, rows.front().Position};
		for (const InterfaceParticle &row : rows) {
			reach.Min = {std::min(reach.Min.X, row.Position.X), std::min(reach.Min.Y, row.Position.Y)};
			reach.Max = {std::max(reach.Max.X, row.Position.X), std::max(reach.Max.Y, row.Position.Y)};
		}
		return reach;
	}

	void CheckReach(const core::Rect &reach, Vector2 low, Vector2 high, float slack) {
		CHECK(reach.Min.X == Approx(low.X).margin(slack));
		CHECK(reach.Min.Y == Approx(low.Y).margin(slack));
		CHECK(reach.Max.X == Approx(high.X).margin(slack));
		CHECK(reach.Max.Y == Approx(high.Y).margin(slack));
	}
}

TEST_CASE("a 2D emitter's shapes lie in the element it hangs under", "[effects][interface_particles]") {
	World world;

	// The box, half as big as the panel and at its bottom right.
	world.Flat().Position = UDim2{0.75f, 0.0f, 0.75f, 0.0f};
	world.Flat().EmitterSize = UDim2{0.5f, 0.0f, 0.0f, 50.0f};
	const Vector2 middle{250.0f, 125.0f};
	const Vector2 low{200.0f, 100.0f}, high{300.0f, 150.0f};

	for (const InterfaceParticle &row : world.Burst(20)) {
		CHECK(row.Position.X == Approx(middle.X));
		CHECK(row.Position.Y == Approx(middle.Y));
		CHECK(row.Size.X == Approx(10.0f).epsilon(0.01));
		CHECK(row.Size.Y == Approx(10.0f).epsilon(0.01));
	}

	world.Flat().Shape = InterfaceEmitterShape::Line;
	CheckReach(Reach(world.Burst(500)), {200.0f, 125.0f}, {300.0f, 125.0f}, 2.0f);
	world.Flat().Shape = InterfaceEmitterShape::Rectangle;
	CheckReach(Reach(world.Burst(500)), low, high, 2.0f);

	world.Flat().Shape = InterfaceEmitterShape::Circle;
	CheckReach(Reach(world.Burst(800)), low, high, 4.0f);
	const auto across = [&](const InterfaceParticle &row) {
		return Vector2{(row.Position.X - middle.X) / 50.0f, (row.Position.Y - middle.Y) / 25.0f}.Magnitude();
	};
	size_t inner = 0;
	for (const InterfaceParticle &row : world.Frame.Particles) {
		CHECK(across(row) <= 1.001f);
		inner += across(row) < 0.5f ? 1 : 0;
	}
	// A quarter of the area is within half the radius.
	CHECK(inner == Approx(200).margin(50));

	world.Flat().Shape = InterfaceEmitterShape::Ring;
	for (const InterfaceParticle &row : world.Burst(200))
		CHECK(across(row) == Approx(1.0f).margin(0.001));

	world.Flat().Shape = InterfaceEmitterShape::Border;
	size_t top = 0;
	for (const InterfaceParticle &row : world.Burst(600)) {
		const float x = std::abs(row.Position.X - middle.X), y = std::abs(row.Position.Y - middle.Y);
		CHECK(((x == Approx(50.0f) && y <= 25.001f) || (y == Approx(25.0f) && x <= 50.001f)));
		top += row.Position.Y < middle.Y - 24.99f ? 1 : 0;
	}
	// By length: the top is a third of the way round.
	CHECK(top == Approx(200).margin(50));
}

TEST_CASE("a 2D emitter on the border goes round its parent's corners", "[effects][interface_particles]") {
	World world;
	const Entity corner = world.Make("UICorner", world.Panel);
	world.Rows.GetMutable<gui::Corner>(corner)->Radius = {0.0f, 30.0f};
	world.Flat().Shape = InterfaceEmitterShape::Border;
	world.Flat().Aim = InterfaceEmitterAim::Outward;
	world.Settings().Speed = {60.0f, 60.0f};
	world.Settings().LockedToPart = false;

	// The middle of the four quarter circles' own box, and how far outside of it.
	const auto outside = [](const Vector2 &at) {
		const Vector2 from{std::abs(at.X - 200.0f) - 70.0f, std::abs(at.Y - 100.0f) - 20.0f};
		return Vector2{std::max(from.X, 0.0f), std::max(from.Y, 0.0f)}.Magnitude();
	};
	size_t round = 0;
	for (const InterfaceParticle &row : world.Burst(800)) {
		// Between birth and one step later at 60 pixels a second.
		CHECK(outside(row.Position) >= 29.99f);
		CHECK(outside(row.Position) <= 32.1f);
		round += std::abs(row.Position.X - 200.0f) > 70.0f && std::abs(row.Position.Y - 100.0f) > 20.0f;
	}
	// The corners are a circle of 188 pixels of an outline of 548.
	CHECK(round == Approx(275).margin(60));
}

TEST_CASE("2D particles leave by angle, spread, turn and scale", "[effects][interface_particles]") {
	World world;
	world.Settings().Speed = {120.0f, 120.0f};
	const auto heading = [&](uint32_t count) {
		world.Burst(count);
		const Vector2 from = Mean(world.Frame.Particles);
		world.Step();
		return (Mean(world.Frame.Particles) - from) / static_cast<float>(STEP);
	};

	const Vector2 up = heading(4);
	CHECK(up.X == Approx(0.0f).margin(0.1));
	CHECK(up.Y == Approx(-120.0f).epsilon(0.01));

	world.Flat().EmissionAngle = 90.0f;
	const Vector2 right = heading(4);
	CHECK(right.X == Approx(120.0f).epsilon(0.01));
	CHECK(right.Y == Approx(0.0f).margin(0.1));

	// The parent's turn is added, and turns the box about its middle.
	world.Rows.GetMutable<gui::Element>(world.Panel)->Rotation = 90.0f;
	world.Flat().Position = UDim2{1.0f, 0.0f, 0.5f, 0.0f};
	const Vector2 down = heading(4);
	CHECK(down.X == Approx(0.0f).margin(0.1));
	CHECK(down.Y == Approx(120.0f).epsilon(0.01));
	world.Settings().Speed = {0.0f, 0.0f};
	CHECK(Mean(world.Burst(4)).X == Approx(200.0f).margin(0.01));
	CHECK(Mean(world.Frame.Particles).Y == Approx(200.0f).margin(0.01));
	world.Rows.GetMutable<gui::Element>(world.Panel)->Rotation = 0.0f;

	// Down is where an acceleration of +Y goes.
	world.Flat().Acceleration = {0.0f, 600.0f};
	world.Burst(1);
	const float before = world.Frame.Particles[0].Position.Y;
	for (int step = 0; step < 6; step++)
		world.Step();
	CHECK(world.Frame.Particles[0].Position.Y > before + 3.0f);
	world.Flat().Acceleration = {};

	// A spread of 30 degrees to either side, and every way out of a point.
	world.Settings().Speed = {120.0f, 120.0f};
	world.Flat().Spread = 30.0f;
	world.Flat().AlignToVelocity = true;
	float least = 10.0f, most = -10.0f;
	for (const InterfaceParticle &row : world.Burst(300)) {
		least = std::min(least, row.Turn);
		most = std::max(most, row.Turn);
	}
	CHECK(least == Approx(std::numbers::pi / 3.0).margin(0.03));
	CHECK(most == Approx(std::numbers::pi * 2.0 / 3.0).margin(0.03));
	world.Flat().Aim = InterfaceEmitterAim::Outward;
	CHECK(heading(600).Magnitude() < 15.0f);
	world.Flat().Aim = InterfaceEmitterAim::Angle;
	world.Flat().Spread = 0.0f;

	// A `UIScale` scales lengths and speeds as it does the element.
	const Entity scale = world.Make("UIScale", world.Panel);
	world.Rows.GetMutable<gui::Scale>(scale)->Factor = 2.0f;
	const Vector2 twice = heading(4);
	CHECK(twice.X == Approx(240.0f).epsilon(0.01));
	CHECK(world.Frame.Particles[0].Size.X == Approx(20.0f).epsilon(0.01));
}

TEST_CASE("2D particles stay behind a moving element or go with it", "[effects][interface_particles]") {
	World world;
	const auto move = [&](float x) {
		world.Rows.GetMutable<gui::Element>(world.Panel)->Position = UDim2{0.0f, x, 0.0f, 50.0f};
		world.Step();
	};
	world.Burst(3);
	move(160.0f);
	CHECK(Mean(world.Frame.Particles).X == Approx(200.0f).margin(0.01));

	world.Settings().LockedToPart = true;
	move(100.0f);
	world.Burst(3);
	move(160.0f);
	CHECK(Mean(world.Frame.Particles).X == Approx(260.0f).margin(0.05));

	// One particle for every four pixels, spread along the way.
	world.Settings().LockedToPart = false;
	world.Settings().Enabled = true;
	world.Settings().Rate = 0.0f;
	world.Settings().RateOverDistance = 0.25f;
	effects::ClearParticles(world.Rows, world.Emitter);
	world.Step();
	REQUIRE(world.Frame.Particles.empty());
	move(260.0f);
	REQUIRE(world.Frame.Particles.size() == 25);
	CheckReach(Reach(world.Frame.Particles), {260.0f, 100.0f}, {360.0f, 100.0f}, 4.0f);
	world.Step();
	CHECK(world.Frame.Particles.size() == 25);

	// They keep the share of its speed they are told to.
	world.Settings().RateOverDistance = 0.0f;
	world.Settings().VelocityInheritance = 0.5f;
	effects::ClearParticles(world.Rows, world.Emitter);
	world.Step();
	effects::EmitParticles(world.Rows, world.Emitter, 4);
	move(266.0f);
	const float at = Mean(world.Frame.Particles).X;
	world.Step();
	CHECK(Mean(world.Frame.Particles).X - at == Approx(3.0f).epsilon(0.02));
}

TEST_CASE("2D particles live only while their element is drawn", "[effects][interface_particles]") {
	World world;
	auto held = [&]() -> const effects::ParticleSystem & {
		return world.Rows.Resource<InterfaceParticles>()->Pool;
	};
	world.Settings().Enabled = true;
	world.Settings().Rate = 60.0f;
	for (int step = 0; step < 60; step++)
		world.Step();
	CHECK(world.Frame.Particles.size() == Approx(59).margin(2));
	REQUIRE(world.Frame.Runs.size() == 1);
	CHECK(world.Frame.Runs[0].Emitter == world.Emitter);
	// The list they are in was compiled once.
	CHECK(world.List.Rebuilds() == 1);

	// Oldest first, so that those which overlap keep their order.
	world.Settings().Speed = {30.0f, 30.0f};
	for (int step = 0; step < 30; step++)
		world.Step();

	world.Rows.GetMutable<gui::Element>(world.Panel)->Visible = false;
	world.Step();
	CHECK(world.Frame.Particles.empty());
	CHECK(held().Statistics.Blocks == 1);
	for (int step = 0; step < 20; step++)
		world.Step();
	CHECK(held().Statistics.Blocks == 0);
	// A burst nobody could see is not kept.
	world.Settings().Enabled = false;
	effects::EmitParticles(world.Rows, world.Emitter, 50);
	for (int step = 0; step < 20; step++)
		world.Step();
	world.Rows.GetMutable<gui::Element>(world.Panel)->Visible = true;
	world.Step();
	CHECK(world.Step().empty());
	CHECK(held().Statistics.Blocks == 0);

	// Two lists of one world in a frame move them once, and each draws its own.
	world.Settings().Speed = {60.0f, 60.0f};
	world.Burst(5);
	const float first = Mean(world.Frame.Particles).Y;
	gui::Compiled other;
	other.Rebuild(world.Rows, world.Request);
	InterfaceParticleFrame second;
	effects::AdvanceInterfaceParticles(
		world.Rows, other.Commands(), other.Signature(), world.Seconds, second
	);
	CHECK(Mean(second.Particles).Y == Approx(first));
	const gui::DrawList none;
	effects::AdvanceInterfaceParticles(world.Rows, none, 0, world.Seconds, second);
	CHECK(second.Particles.empty());
	CHECK(world.Step().size() == 5);
	// Not even in frames so long that the other list has waited past the grace.
	for (int slow = 0; slow < 6; slow++) {
		world.Seconds += 0.4;
		effects::AdvanceInterfaceParticles(world.Rows, none, 0, world.Seconds, second);
		CHECK(world.Step().size() == 5);
	}

	// The emitter goes, and so do they.
	world.Rows.DestroyInstance(world.Emitter);
	CHECK(world.Step().empty());
	CHECK(held().Statistics.Blocks == 0);
}

TEST_CASE("a 2D emitter's block grows to its limit and no more", "[effects][interface_particles]") {
	World world;
	world.Settings().MaxParticles = 300;
	CHECK(world.Burst(40).size() == 40);
	effects::EmitParticles(world.Rows, world.Emitter, 1000);
	CHECK(world.Step().size() == 300);
	world.Settings().MaxParticles = 100;
	CHECK(world.Step().size() == 100);
	world.Settings().MaxParticles = 0;
	effects::EmitParticles(world.Rows, world.Emitter, 100000);
	CHECK(world.Step().size() == effects::MAX_INTERFACE_EMITTER_PARTICLES);

	// Others share what is left of the pool, and all of it comes back.
	std::vector<Entity> more;
	for (int index = 0; index < 12; index++) {
		more.push_back(world.Still(world.Panel));
		effects::EmitParticles(world.Rows, more.back(), 4096);
	}
	CHECK(world.Step().size() <= effects::MAX_INTERFACE_PARTICLES);
	CHECK(world.Frame.Particles.size() >= effects::MAX_INTERFACE_PARTICLES * 3 / 4);
	for (const Entity one : more)
		world.Rows.DestroyInstance(one);
	CHECK(world.Step().size() == effects::MAX_INTERFACE_EMITTER_PARTICLES);
	effects::ClearParticles(world.Rows, world.Emitter);
	CHECK(world.Step().empty());
	more.clear();
	for (int index = 0; index < 7; index++) {
		more.push_back(world.Still(world.Panel));
		effects::EmitParticles(world.Rows, more.back(), 4096);
	}
	CHECK(world.Step().size() == 7 * 4096);
}

TEST_CASE("2D particles draw in the order they were born", "[effects][interface_particles]") {
	World world;
	world.Settings().Enabled = true;
	world.Settings().Rate = 60.0f;
	world.Settings().Lifetime = {0.2f, 1.0f};
	world.Settings().Speed = {60.0f, 60.0f};
	for (int step = 0; step < 200; step++) {
		const std::vector<InterfaceParticle> &rows = world.Step();
		// All go up from one place at one speed, so the older is the higher.
		CHECK(std::is_sorted(rows.begin(), rows.end(), [](const auto &left, const auto &right) {
			return left.Position.Y < right.Position.Y;
		}));
	}
	CHECK(world.Frame.Particles.size() > 20);
}

TEST_CASE("a new 2D emitter has settings that mean something in pixels", "[effects][interface_particles]") {
	World world;
	const Entity made = world.Make("ParticleEmitter2D", world.Panel);
	const auto &settings = *world.Rows.Get<ParticleEmitter>(made);
	CHECK(settings.Enabled);
	CHECK(settings.Speed.Minimum >= 20.0f);
	CHECK(settings.SoftParticles);
	for (int step = 0; step < 60; step++)
		world.Step();
	REQUIRE(world.Frame.Particles.size() > 5);
	CHECK(world.Frame.Particles[0].Size.X > 4.0f);

	const ecs::ClassId flat = ecs::Classes::Find(Name("ParticleEmitter2D"));
	REQUIRE(flat == world.Rows.ClassOf(made));
	const auto has = [&](std::string_view name) {
		const auto properties = ecs::Classes::Describe(flat).Properties;
		return std::any_of(properties.begin(), properties.end(), [&](const auto &property) {
			return property.Name == Name(name);
		});
	};
	for (const char *name : {"Rate", "Size", "Position", "Shape", "BlendMode", "ZIndex", "LockedToParent"})
		CHECK(has(name));
	// What is about light, depth and a volume has no place on a canvas.
	for (const char *name : {"Brightness", "LightInfluence", "ZOffset", "EmissionDirection", "ShapeStyle"})
		CHECK_FALSE(has(name));
	const Name shape("Ring");
	REQUIRE(world.Rows.SetProperty(made, Name("Shape"), &shape, sizeof(shape)));
	CHECK(world.Rows.Get<InterfaceEmitter>(made)->Shape == InterfaceEmitterShape::Ring);
	// One that came over the network has no slot, and gets it when it is first needed.
	world.Rows.Remove<effects::InterfaceEmitterSlot>(world.Emitter);
	CHECK(effects::EmitParticles(world.Rows, world.Emitter, 3));
	CHECK(world.Rows.Has<effects::InterfaceEmitterSlot>(world.Emitter));
	world.Rows.Remove<effects::InterfaceEmitterSlot>(made);
	world.Step();
	CHECK(world.Rows.Has<effects::InterfaceEmitterSlot>(made));
	// None of the 3D machinery takes it for one of its own.
	CHECK(world.Rows.Get<effects::EmitterSlot>(made) == nullptr);
	CHECK(effects::RefreshEmitters(world.Rows) == 0);
}

// How fast time runs at a place and for a thing, and what the clock of a volume shows.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/TimeVolume.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <vector>

using namespace engine;
using namespace engine::scene;
using Catch::Approx;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

TEST_SUITE_ID("engine.scene.timevolume");
TEST_TIER("fast");

namespace {
	struct Beach {
		ecs::Store Store{"beach"};

		Beach() {
			(void)InstallServices(Store);
		}
		Entity Make(const char *type, Entity parent) {
			const Entity made = Store.CreateInstance(ecs::Classes::Find(core::Name(type)), type);
			Store.SetParent(made, parent);
			return made;
		}
		Entity Volume(const TimeVolume &volume, Entity parent = ecs::NULL_ENTITY) {
			const Entity made =
				Make("TimeVolume", parent == ecs::NULL_ENTITY ? WorkspaceOf(Store) : parent);
			Store.Set(made, volume);
			return made;
		}
		Entity Part(const CFrame &frame, Entity parent) {
			PartDesc desc;
			desc.Frame = frame;
			const Entity made = MakePart(Store, desc);
			Store.SetParent(made, parent);
			return made;
		}
		void Tick(int ticks = 1) {
			for (int tick = 0; tick < ticks; ++tick) {
				Store.AdvanceTick(0.125f);
				SyncTimeField(Store);
			}
		}
		float RateAt(const Vector3 &place) {
			const TimeField *field = TimeFieldOf(Store);
			return field == nullptr ? 1.0f : field->RateAt(place);
		}
	};

	TimeVolume Shaped(TimeVolumeShape shape, float rate, int32_t priority = 0) {
		TimeVolume volume;
		volume.Shape = shape;
		volume.Rate = rate;
		volume.Priority = priority;
		volume.Feather = 0.0f;
		return volume;
	}
}

TEST_CASE("each shape holds the places inside it, and its feather lies inside the edge", "[time]") {
	Beach beach;
	TimeVolume ball = Shaped(TimeVolumeShape::Ball, 0.0f);
	ball.Radius = 4.0f;
	ball.Feather = 2.0f;
	beach.Volume(ball);
	TimeVolume box = Shaped(TimeVolumeShape::Box, 2.0f);
	box.Size = {2.0f, 4.0f, 6.0f};
	// Turned a quarter about Y, so its long side lies along X.
	box.Frame = CFrame({100.0f, 0.0f, 0.0f}) * CFrame::Angles(0.0f, 1.5707963f, 0.0f);
	beach.Volume(box);
	TimeVolume cone = Shaped(TimeVolumeShape::Cone, 0.5f);
	cone.Length = 10.0f;
	cone.Angle = 90.0f;
	cone.Frame = CFrame({0.0f, 0.0f, 100.0f});
	beach.Volume(cone);
	beach.Tick();

	CHECK(beach.RateAt({0.0f, 0.0f, 0.0f}) == 0.0f);
	CHECK(beach.RateAt({2.0f, 0.0f, 0.0f}) == Approx(0.0f).margin(1e-6));
	CHECK(beach.RateAt({3.0f, 0.0f, 0.0f}) == Approx(0.5f));
	CHECK(beach.RateAt({4.01f, 0.0f, 0.0f}) == 1.0f);

	CHECK(beach.RateAt({102.9f, 1.9f, 0.9f}) == Approx(2.0f));
	CHECK(beach.RateAt({100.0f, 0.0f, 1.1f}) == 1.0f);
	CHECK(beach.RateAt({103.1f, 0.0f, 0.0f}) == 1.0f);

	// It opens along its look, -Z.
	CHECK(beach.RateAt({0.0f, 4.9f, 95.0f}) == Approx(0.5f));
	CHECK(beach.RateAt({0.0f, 5.1f, 95.0f}) == 1.0f);
	CHECK(beach.RateAt({0.0f, 0.0f, 89.9f}) == 1.0f);
	CHECK(beach.RateAt({0.0f, 0.0f, 101.0f}) == 1.0f);
}

TEST_CASE("the edge of each shape is as far as the nearest way out or in", "[time]") {
	TimeField field;
	const CFrame turned = CFrame({1.0f, 2.0f, -3.0f}) * CFrame::Angles(0.4f, 1.1f, -0.7f);
	field.Volumes[field.Count++] = {.Frame = turned, .Size = {3.0f, 0.0f, 0.0f}};
	field.Volumes[field.Count++] = {
		.Frame = turned, .Size = {1.0f, 2.0f, 4.0f}, .Shape = TimeVolumeShape::Box
	};
	for (const float half : {0.1f, 0.7f, 1.3f})
		field.Volumes[field.Count++] = {
			.Frame = turned,
			.Size = {std::sin(half), std::cos(half), 5.0f},
			.Shape = TimeVolumeShape::Cone
		};
	for (size_t volume = 0; volume < field.Count; ++volume) {
		float mostOff = 0.0f, mostLanded = 0.0f;
		int disagree = 0;
		for (int at = 0; at < 4000; ++at) {
			// Places spread evenly without a generator, by steps no two axes share.
			const auto spread = [at](float step) {
				return std::fmod(static_cast<float>(at) * step, 1.0f) * 20.0f - 10.0f;
			};
			const Vector3 place{spread(0.7548777f), spread(0.5698403f), spread(0.3819660f)};
			const TimeVolumeEdge edge = field.EdgeAt(volume, place);
			disagree += std::fabs(edge.Distance) > 1.0e-3f &&
						(edge.Distance < 0.0f) != (field.WeightAt(volume, place) > 0.0f);
			if (edge.Distance > 1.0e-3f) {
				// The way back by that many metres ends on the edge.
				const Vector3 landed = place - edge.Away * edge.Distance;
				mostLanded = std::max(mostLanded, std::fabs(field.EdgeAt(volume, landed).Distance));
			}
			constexpr float STEP = 0.01f;
			const float ahead = field.EdgeAt(volume, place + edge.Away * STEP).Distance;
			mostOff = std::max(mostOff, std::fabs(ahead - edge.Distance - STEP));
		}
		INFO("volume " << volume << ": lands " << mostLanded << " m off, grows " << mostOff << " m off");
		CHECK(disagree == 0);
		CHECK(mostLanded < 1.0e-3f);
		// Across a ridge inside, two sides are as near and it grows by less for a step.
		CHECK(mostOff < 0.0201f);
	}
}

TEST_CASE("the higher priority has the last word, and a cone follows what carries it", "[time]") {
	Beach beach;
	const Entity world = WorkspaceOf(beach.Store);
	const Entity lamp = beach.Part(CFrame({0.0f, 5.0f, 0.0f}), world);
	TimeVolume beam = Shaped(TimeVolumeShape::Cone, 1.0f, 5);
	beam.Length = 20.0f;
	// Made before the darkness, so only the priority can put it on top.
	beach.Volume(beam, lamp);
	beach.Volume(Shaped(TimeVolumeShape::Everywhere, 0.0f));
	beach.Tick();
	CHECK(beach.RateAt({0.0f, 5.0f, -10.0f}) == 1.0f);
	CHECK(beach.RateAt({0.0f, 5.0f, 10.0f}) == 0.0f);

	// Turned round, it lights the other side.
	beach.Store.Set(
		lamp, Transform{CFrame({0.0f, 5.0f, 0.0f}) * CFrame::Angles(0.0f, 3.1415927f, 0.0f)}
	);
	CHECK(TimeRateAt(beach.Store, {0.0f, 5.0f, 10.0f}) == 1.0f);
	beach.Tick();
	CHECK(beach.RateAt({0.0f, 5.0f, -10.0f}) == 0.0f);
	CHECK(beach.RateAt({0.0f, 5.0f, 10.0f}) == 1.0f);

	// Put away, it changes nothing.
	beach.Store.SetParent(lamp, ServiceOf(beach.Store, ecs::Classes::Find(core::Name("ReplicatedStorage"))));
	beach.Tick();
	CHECK(beach.RateAt({0.0f, 5.0f, 10.0f}) == 0.0f);
}

TEST_CASE("a clock keeps every second it was given through changes of its rate", "[time]") {
	Beach beach;
	const Entity row = beach.Volume(Shaped(TimeVolumeShape::Everywhere, 0.5f));
	beach.Tick();
	const auto lag = [&] { return TimeFieldOf(beach.Store)->Volumes[0].ClockLag; };
	CHECK(lag() == Approx(0.0));
	// Eight ticks of an eighth of a second: a second at a half.
	beach.Tick(8);
	CHECK(lag() == Approx(-0.5));
	beach.Store.GetMutable<TimeVolume>(row)->Rate = 0.0f;
	beach.Tick();
	// The tick in which it changed still ran at the old rate.
	CHECK(lag() == Approx(-0.5625));
	beach.Tick(8);
	CHECK(lag() == Approx(-1.5625));
	beach.Store.GetMutable<TimeVolume>(row)->Rate = 3.0f;
	beach.Tick();
	beach.Tick(4);
	CHECK(lag() == Approx(-1.6875 + 1.0));
}

TEST_CASE("a lamp lit in a stopped world starts at the moment the world stopped", "[time]") {
	Beach beach;
	beach.Tick(8);
	beach.Volume(Shaped(TimeVolumeShape::Everywhere, 0.0f));
	beach.Tick();
	beach.Tick(8);
	const Entity lamp = beach.Volume(Shaped(TimeVolumeShape::Ball, 1.0f, 1));
	beach.Tick();
	const auto lag = [&](size_t at) { return TimeFieldOf(beach.Store)->Volumes[at].ClockLag; };
	CHECK(lag(0) == Approx(-1.125));
	CHECK(lag(1) == Approx(-1.125));
	beach.Tick(8);
	CHECK(lag(0) == Approx(-2.125));
	CHECK(lag(1) == Approx(-1.125));

	// Put out and lit again, it starts from the stopped world once more.
	beach.Store.GetMutable<TimeVolume>(lamp)->Enabled = false;
	beach.Tick(8);
	CHECK_FALSE(beach.Store.Has<TimeVolumeClock>(lamp));
	beach.Store.GetMutable<TimeVolume>(lamp)->Enabled = true;
	beach.Tick();
	CHECK(lag(1) == Approx(lag(0)));
}

TEST_CASE("junk is left out, the ninth volume too, and none leaves no field", "[time]") {
	Beach beach;
	beach.Tick();
	CHECK(TimeFieldOf(beach.Store) == nullptr);
	CHECK(TimeRateAt(beach.Store, {}) == 1.0f);

	TimeVolume junk = Shaped(TimeVolumeShape::Everywhere, 0.0f);
	junk.Frame.Position.X = std::numeric_limits<float>::quiet_NaN();
	const Entity broken = beach.Volume(junk);
	beach.Tick();
	CHECK(TimeFieldOf(beach.Store) == nullptr);
	beach.Store.DestroyInstance(broken);

	// The one of the lowest priority is not among the eight.
	std::vector<Entity> made{beach.Volume(Shaped(TimeVolumeShape::Everywhere, 0.0f, -1))};
	for (int at = 0; at < 8; ++at) {
		TimeVolume far = Shaped(TimeVolumeShape::Ball, 2.0f, at);
		far.Frame.Position = {1000.0f * static_cast<float>(at + 1), 0.0f, 0.0f};
		made.push_back(beach.Volume(far));
	}
	beach.Tick();
	REQUIRE(TimeFieldOf(beach.Store) != nullptr);
	CHECK(TimeFieldOf(beach.Store)->Count == MAXIMUM_TIME_VOLUMES);
	CHECK(beach.RateAt({}) == 1.0f);
	CHECK(beach.RateAt({8000.0f, 0.0f, 0.0f}) == 2.0f);

	for (const Entity volume : made)
		beach.Store.DestroyInstance(volume);
	beach.Tick();
	CHECK(TimeFieldOf(beach.Store) == nullptr);
}

TEST_CASE("the nearest LocalTime scales a thing and can shut the volumes out", "[time]") {
	Beach beach;
	const Entity world = WorkspaceOf(beach.Store);
	const Entity model = beach.Make("Model", world);
	const Entity part = beach.Part({}, model);
	CHECK(LocalTimeOf(beach.Store, part).Scale == 1.0f);
	beach.Volume(Shaped(TimeVolumeShape::Everywhere, 0.5f));
	beach.Tick();
	const TimeField &field = *TimeFieldOf(beach.Store);

	beach.Store.Set(beach.Make("LocalTime", model), LocalTime{.Scale = 0.5f});
	CHECK(LocalTimeOf(beach.Store, part).RateAt(field, {}) == Approx(0.25f));
	CHECK(LocalTimeOf(beach.Store, world).RateAt(field, {}) == Approx(0.5f));
	const Entity own = beach.Make("LocalTime", part);
	beach.Store.Set(own, LocalTime{.Scale = 4.0f, .Volumes = false});
	CHECK(LocalTimeOf(beach.Store, part).RateAt(field, {}) == Approx(4.0f));
	beach.Store.GetMutable<LocalTime>(own)->Enabled = false;
	CHECK(LocalTimeOf(beach.Store, part).RateAt(field, {}) == Approx(0.25f));
}

// N views in, one frame out.
//
// The compositor is the client's side of `world::ViewChannel`, so what is worth
// checking here is only what it adds: several views composed into one list, a
// producer that stalled keeping its last frame, and the placement that stops
// two worlds being drawn inside each other.
//
// The channel's own behaviour - triple buffering, drop counting, the atomic
// publish index - is `world`'s and is tested there.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <client/Compositor.hpp>
#include <cstring>
#include <random>
#include <span>
#include <vector>

TEST_SUITE_ID("client.compositor")
TEST_DEPENDS("engine.scene.drawinstance")

using client::Compositor;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::scene::Camera;
using engine::scene::DrawInstance;
using engine::world::WorldId;

namespace compositor_test {
	// A draw list of `count` instances, each carrying its index in the X
	// position so a composed list can be read back.
	std::vector<DrawInstance> ListOf(size_t count, float base) {
		std::vector<DrawInstance> list(count);
		for (size_t index = 0; index < count; index++) {
			list[index].Frame.Position.X = base + static_cast<float>(index);
		}
		return list;
	}

	// A camera placement. The lens is separate from the placement here for the
	// same reason it is in a world: composing moves where a view is taken from
	// and never what it is taken through.
	CFrame At(float x) {
		return CFrame(Vector3{x, 0.0f, 0.0f});
	}

	const Camera LENS;
}

using namespace compositor_test;

TEST_CASE("a selected player world keeps its camera and rows through replacement", "[client][compositor]") {
	Compositor views;
	views.Track(WorldId{0}, Name("local"), 8);
	views.Track(WorldId{1}, Name("source"), 8);
	views.Track(WorldId{2}, Name("destination"), 8);
	REQUIRE(views.Publish(WorldId{0}, At(100), LENS, ListOf(1, 100), 1, 0));
	REQUIRE(views.Publish(WorldId{1}, At(3), LENS, ListOf(2, 5), 1, 0));
	REQUIRE(views.Publish(WorldId{2}, At(23), LENS, ListOf(3, 25), 1, 0));
	views.Compose(40, WorldId{1});
	REQUIRE(views.Instances().size() == 2);
	CHECK(views.CameraFrame().Position.X == 3);
	CHECK(views.Instances()[0].Frame.Position.X == 5);
	CHECK(views.Instances()[0].SourceWorld == Name("source"));
	// The drawn rows outlive their view's channel until the next compose.
	views.Untrack(WorldId{1});
	REQUIRE(views.Instances().size() == 2);
	CHECK(views.Instances()[1].Frame.Position.X == 6);
	views.Compose(40, WorldId{2});
	REQUIRE(views.Instances().size() == 3);
	CHECK(views.CameraFrame().Position.X == 23);
	CHECK(views.Instances()[0].Frame.Position.X == 25);
	CHECK(views.Instances()[0].SourceWorld == Name("destination"));
	views.Compose(40, WorldId{3});
	CHECK(views.Instances().empty());
	CHECK(views.CameraFrame().Position.X == 0);
}

TEST_CASE("one view composes to what it published", "[client]") {
	Compositor views;
	views.Track(WorldId{0}, Name("one"), 64);

	const std::vector<DrawInstance> list = ListOf(8, 100.0f);
	REQUIRE(views.Publish(WorldId{0}, At(5.0f), LENS, list, 3, 0.25f));

	views.Compose(0.0f);

	REQUIRE(views.Instances().size() == 8);
	REQUIRE(views.Instances()[0].Frame.Position.X == 100.0f);
	REQUIRE(views.Instances()[7].Frame.Position.X == 107.0f);
	REQUIRE(views.CameraFrame().Position.X == 5.0f);
	REQUIRE(views.Views()[0].Header.SourceTick == 3);
	REQUIRE(views.Views()[0].Header.Alpha == 0.25f);
}

TEST_CASE("several views compose into one list, placed apart and framed by the first", "[client]") {
	Compositor views;
	views.Track(WorldId{0}, Name("a"), 64);
	views.Track(WorldId{1}, Name("b"), 64);
	views.Track(WorldId{2}, Name("c"), 64);
	REQUIRE(views.Count() == 3);

	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(2, 0.0f), 1, 0.0f));
	REQUIRE(views.Publish(WorldId{1}, At(0.0f), LENS, ListOf(3, 0.0f), 1, 0.0f));
	REQUIRE(views.Publish(WorldId{2}, At(0.0f), LENS, ListOf(4, 0.0f), 1, 0.0f));

	views.Compose(0.0f);
	REQUIRE(views.Instances().size() == 9);
	CHECK(views.Instances()[0].SourceWorld == Name("a"));
	CHECK(views.Instances()[2].SourceWorld == Name("b"));
	CHECK(views.Instances()[5].SourceWorld == Name("c"));

	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(1, 0.0f), 2, 0.0f));
	REQUIRE(views.Publish(WorldId{1}, At(0.0f), LENS, ListOf(1, 0.0f), 2, 0.0f));
	REQUIRE(views.Publish(WorldId{2}, At(0.0f), LENS, ListOf(1, 0.0f), 2, 0.0f));

	// Views after the first are placed rather than overlaid: two worlds'
	// coordinates do not mean the same thing.
	views.Compose(50.0f);
	REQUIRE(views.Instances().size() == 3);
	CHECK(views.Instances()[0].Frame.Position.X == 0.0f);
	CHECK(views.Instances()[1].Frame.Position.X == 50.0f);

	// Zero spacing overlays them, which is what one view wants.
	REQUIRE(views.Publish(WorldId{0}, At(11.0f), LENS, ListOf(1, 7.0f), 3, 0.0f));
	REQUIRE(views.Publish(WorldId{1}, At(99.0f), LENS, ListOf(1, 7.0f), 3, 0.0f));
	REQUIRE(views.Publish(WorldId{2}, At(0.0f), LENS, ListOf(1, 7.0f), 3, 0.0f));
	views.Compose(0.0f);
	CHECK(views.Instances()[0].Frame.Position.X == 7.0f);
	CHECK(views.Instances()[1].Frame.Position.X == 7.0f);

	// The camera comes from the first view. A compositor with one camera and
	// several worlds has to choose; the first and framing the row shows
	// something rather than the first world and a black gap.
	CHECK(views.CameraFrame().Position.X == 11.0f);
}

TEST_CASE("composed skin palettes keep each world's adjusted offset", "[client][skinning]") {
	Compositor views;
	views.Track(WorldId{0}, Name("a"), 4);
	views.Track(WorldId{1}, Name("b"), 4);

	std::vector<DrawInstance> first = ListOf(1, 0.0f);
	first[0].SkinCount = 1;
	std::vector<DrawInstance> second = ListOf(1, 0.0f);
	second[0].SkinCount = 2;
	const std::array firstJoints{At(1.0f)};
	const std::array secondJoints{At(2.0f), At(3.0f)};

	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, first, 1, 0.0f, firstJoints));
	REQUIRE(views.Publish(WorldId{1}, At(0.0f), LENS, second, 1, 0.0f, secondJoints));
	views.Compose(0.0f);

	REQUIRE(views.Instances().size() == 2);
	CHECK(views.Instances()[0].SkinFirst == 0);
	CHECK(views.Instances()[1].SkinFirst == 1);
	REQUIRE(views.JointFrames().size() == 3);
	CHECK(views.JointFrames()[2].Position.X == 3.0f);
}

TEST_CASE("a stalled producer keeps its last frame and a silent one adds nothing", "[client]") {
	// A world flickering out of existence for one frame is worse than a world
	// one frame behind. A compositor running faster than its producers is the
	// normal case, not a fault - but a producer that has *stopped* looks
	// identical to a still scene unless somebody counts it.
	Compositor views;
	views.Track(WorldId{0}, Name("a"), 8);
	views.Track(WorldId{1}, Name("b"), 8);

	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(2, 0.0f), 1, 0.0f));
	REQUIRE(views.Publish(WorldId{1}, At(0.0f), LENS, ListOf(3, 0.0f), 1, 0.0f));
	views.Compose(0.0f);
	REQUIRE(views.Instances().size() == 5);
	REQUIRE(views.StaleViews() == 0);

	// Only the first publishes again.
	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(2, 0.0f), 2, 0.0f));
	views.Compose(0.0f);

	// Still five: the second view redrew what it had.
	REQUIRE(views.Instances().size() == 5);
	REQUIRE(views.StaleViews() == 1);
	REQUIRE(views.Views()[0].Fresh);
	REQUIRE_FALSE(views.Views()[1].Fresh);
	REQUIRE(views.Views()[1].Stale == 1);

	// And the count climbs while it stays quiet.
	views.Compose(0.0f);
	views.Compose(0.0f);
	REQUIRE(views.Views()[1].Stale == 3);

	// A view that never published contributes nothing.
	views.Track(WorldId{2}, Name("silent"), 8);
	views.Compose(0.0f);
	REQUIRE(views.Count() == 3);
	REQUIRE(views.Instances().size() == 5);
	CHECK(views.Views()[2].Instances == 0);
}

TEST_CASE("rows at rest stay where they are while the camera moves", "[client][compositor]") {
	// What the renderer keeps of a list is kept by where the list is. A world that stood still
	// was copied into another slot for every frame, so all of it was read again whenever the
	// camera moved.
	constexpr uint64_t RESTING = 41, MOVED = 42;
	Compositor views;
	const WorldId world{1};
	views.Track(world, Name("resting"), 16);
	const std::vector<DrawInstance> list = ListOf(8, 0.0f);
	const std::vector<CFrame> joints{At(3.0f)};
	REQUIRE(views.Publish(world, At(0.0f), LENS, list, 1, 0.0f, joints, RESTING));
	views.Compose(0);
	const DrawInstance *const rows = views.Instances().data();
	const uint64_t revision = views.InstanceRevision();
	REQUIRE(revision != 0);

	for (int step = 1; step < 5; ++step) {
		Camera lens = LENS;
		lens.FieldOfViewRadians = 1.0f + 0.1f * float(step);
		if (step % 2 == 0) {
			REQUIRE(views.Publish(world, At(float(step)), lens, list, 1 + step, 0.5f, joints, RESTING));
		} else {
			REQUIRE(views.HeldRows(world, RESTING, 8, 1).data() == rows);
			REQUIRE(views.RepeatRows(world, At(float(step)), lens, 1 + step, 0.5f));
		}
		views.Compose(0);
		CHECK(views.Instances().data() == rows);
		CHECK(views.Instances().size() == 8);
		CHECK(views.JointFrames().size() == 1);
		CHECK(views.InstanceRevision() == revision);
		CHECK(views.CameraFrame().Position.X == float(step));
		CHECK(views.Camera().FieldOfViewRadians == lens.FieldOfViewRadians);
		CHECK(views.Views()[0].Fresh);
		CHECK(views.Views()[0].Header.SourceTick == uint64_t(1 + step));
		// Nothing came since: the last eye is kept, and the producer counts as late.
		views.Compose(0);
		CHECK(views.CameraFrame().Position.X == float(step));
		CHECK(views.Views()[0].Stale == 1);
	}

	// Others are never taken for them.
	CHECK(views.HeldRows(world, MOVED, 8, 1).empty());
	CHECK(views.HeldRows(world, RESTING, 7, 1).empty());
	CHECK(views.HeldRows(world, RESTING, 8, 0).empty());
	const std::vector<DrawInstance> moved = ListOf(8, 100.0f);
	REQUIRE(views.Publish(world, At(9.0f), LENS, moved, 9, 0.0f, joints, MOVED));
	views.Compose(0);
	CHECK(views.Instances()[0].Frame.Position.X == 100.0f);
	CHECK(views.InstanceRevision() != revision);
	CHECK(views.CameraFrame().Position.X == 9.0f);

	// A list without a revision promises nothing, so it is copied even if it is the same.
	REQUIRE(views.Publish(world, At(0.0f), LENS, list, 10, 0.0f, joints, 0));
	CHECK(views.HeldRows(world, 0, 8, 1).empty());
	views.Compose(0);
	CHECK(views.Instances()[0].Frame.Position.X == 0.0f);
	CHECK(views.InstanceRevision() == 0);
	CHECK_FALSE(views.RepeatRows(WorldId{7}, At(0.0f), LENS, 1, 0.0f));
}

TEST_CASE("what was written of a world is known of the list it is drawn from", "[client][compositor]") {
	using engine::render::WrittenRows;
	Compositor views;
	const WorldId world{1}, second{2};
	views.Track(world, Name("written"), 16);
	std::vector<DrawInstance> list = ListOf(8, 0.0f);
	REQUIRE(views.Publish(world, At(0.0f), LENS, list, 1, 0.0f, {}, 41));
	views.Compose(0);
	const uint64_t first = views.InstanceRevision();
	CHECK_FALSE(views.Written().Tells(first));

	WrittenRows written;
	written.From = 41;
	written.To = 42;
	written.Add(5);
	list[5].Frame.Position.X = 50.0f;
	REQUIRE(views.Publish(world, At(0.0f), LENS, list, 2, 0.0f, {}, 42, &written));
	views.Compose(0);
	REQUIRE(views.Written().Tells(views.InstanceRevision()));
	CHECK(views.Written().From == first);
	REQUIRE(views.Written().Listed().size() == 1);
	CHECK(views.Written().Listed()[0] == 5);

	// One that is of another revision is not passed on.
	REQUIRE(views.Publish(world, At(0.0f), LENS, list, 3, 0.0f, {}, 44, &written));
	views.Compose(0);
	CHECK_FALSE(views.Written().Tells(views.InstanceRevision()));

	// Nor is one of a list that is joined with another.
	views.Track(second, Name("written-too"), 16);
	written.From = 44;
	written.To = 45;
	REQUIRE(views.Publish(world, At(0.0f), LENS, list, 4, 0.0f, {}, 45, &written));
	REQUIRE(views.Publish(second, At(0.0f), LENS, list, 4, 0.0f, {}, 45, &written));
	views.Compose(0);
	CHECK(views.InstanceRevision() != 0);
	CHECK_FALSE(views.Written().Tells(views.InstanceRevision()));
}

TEST_CASE("a channel slot renewed by what was written is the slot of a full copy", "[client][compositor]") {
	// The slots of a channel are handed out in turn, so each holds the rows of another frame.
	// Whatever a world and its reader do in between, a slot has every byte of a full copy.
	using namespace engine;
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	ecs::Store store("renewed-rows");
	const Name owner("renewed-rows");
	const WorldId world{1};
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity pane = scene::MakePart(store, scene::PartDesc{});
	REQUIRE(store.SetParent(pane, workspace));

	std::mt19937 random(7);
	const auto below = [&](size_t end) { return size_t(random() % end); };
	// Past the grain of the copy, so that workers take part.
	constexpr size_t MANY = 5000;
	{
		render::DrawList list;
		list.Instances = ListOf(MANY, 0.0f);
		for (size_t row = 0; row < MANY; row += 5)
			list.Instances[row].Source = pane.Id;
		list.Instances[41].SourceWorld = Name("another-world");
		list.JointFrames.resize(8);
		list.RowsRevision = render::NextDrawRowsRevision();
		store.SetResource(std::move(list));
	}

	Compositor views;
	views.Track(world, owner, 16);
	render::WorldViewFrame frame, copy;
	std::vector<DrawInstance> whole;
	const render::DrawRowSink full{
		.Open =
			[&](size_t rows, size_t) {
				whole.assign(rows, {});
				return std::span(whole);
			},
		.SourceWorld = owner,
	};
	// How often a slot was known to stand, and how often it was not.
	size_t renewed = 0, copied = 0;
	bool opened = false;
	const render::DrawRowSink sink{
		.Open =
			[&](size_t rows, size_t joints) {
				opened = true;
				return views.OpenRows(world, rows, joints);
			},
		.SourceWorld = owner,
		.Held = [&](uint64_t revision,
					size_t rows,
					size_t joints) { return views.HeldRows(world, revision, rows, joints); },
		.Missed =
			[&] {
				const render::WrittenRows *missed = views.MissedRows(world);
				++(missed != nullptr && missed->TellsPlaces(missed->To) ? renewed : copied);
				return missed;
			},
	};
	const auto same = [](std::span<const DrawInstance> left, std::span<const DrawInstance> right) {
		return left.size() == right.size() && std::memcmp(left.data(), right.data(), left.size_bytes()) == 0;
	};

	ecs::Entity mirror = ecs::NULL_ENTITY;
	uint64_t tick = 0;
	for (size_t step = 0; step < 600; step++) {
		CAPTURE(step);
		// A world presents more than once without a reader now and then.
		for (size_t times = below(8) == 0 ? 2 : 1; times > 0 && below(10) != 0; times--) {
			auto &list = *store.ResourceMutable<render::DrawList>();
			render::WrittenRows wrote;
			wrote.From = list.RowsRevision;
			const size_t count = list.Instances.size();
			wrote.Had = uint32_t(count);
			if (below(3) != 0) {
				wrote.Moved = true;
				for (size_t row = below(4); row < count; row += 1 + below(4))
					list.Instances[row].Frame.Position.Y += 1.0f;
			}
			for (size_t looks = below(4) * below(30); looks > 0; looks--) {
				const auto row = uint32_t(below(count));
				list.Instances[row].Tint.R = float(below(100));
				list.Instances[row].Frame.Position.Z = float(below(100));
				// Some of these ranges end past the joints.
				list.Instances[row].SkinFirst = uint32_t(below(10));
				list.Instances[row].SkinCount = uint32_t(below(3));
				wrote.Add(row);
			}
			// Some go, and the last ones stand in their places, and others come behind all.
			if (below(3) == 0) {
				wrote.Replaced = true;
				for (size_t gone = below(5); gone > 0; gone--) {
					const auto row = uint32_t(below(list.Instances.size()));
					list.Instances[row] = list.Instances.back();
					list.Instances.pop_back();
					wrote.Add(row);
				}
				for (size_t came = below(5); came > 0; came--) {
					wrote.Add(uint32_t(list.Instances.size()));
					list.Instances.push_back(list.Instances[below(count / 2)]);
				}
			}
			switch (below(40)) {
			case 0:
				// Another layout, of which nothing is said.
				list.Instances.resize(MANY - below(3) * 100);
				std::rotate(list.Instances.begin(), list.Instances.begin() + 3, list.Instances.end());
				wrote.Lose();
				break;
			case 1:
				list.JointFrames.resize(6 + below(4));
				break;
			case 2:
				// The rows have the slots of the mirrors assigned to them.
				if (store.Alive(mirror)) {
					store.DestroyInstance(mirror);
				} else {
					mirror = store.CreateInstance(ecs::Classes::Find(Name("SurfaceCamera")), "Mirror");
					REQUIRE(store.SetParent(mirror, pane));
				}
				break;
			}
			list.RowsRevision = render::NextDrawRowsRevision();
			wrote.To = list.RowsRevision;
			list.Written = wrote;
		}
		tick++;
		if (below(20) == 0) {
			// Another list than the world's takes a slot, and vouches for nothing.
			const std::vector<DrawInstance> other =
				ListOf(store.Resource<render::DrawList>()->Instances.size(), -9.0f);
			REQUIRE(views.Publish(world, {}, LENS, other, tick, 0.0f, frame.Joints));
			if (below(2) == 0) views.Compose(0);
		}

		opened = false;
		render::CollectWorldView(store, owner, frame, sink);
		render::CollectWorldView(store, owner, copy, full);
		REQUIRE(same(frame.Rows, whole));
		// Opened, written to and never closed.
		if (opened && below(20) == 0) continue;
		if (opened)
			REQUIRE(views.CloseRows(
				world, {}, LENS, tick, 0.0f, frame.Joints, frame.InstanceRevision, &frame.Written
			));
		// A frame that nobody takes is dropped, and its slot is filled again.
		if (below(6) == 0) continue;
		views.Compose(0);
		REQUIRE(same(views.Instances(), whole));
		REQUIRE(views.JointFrames().size() == frame.Joints.size());
	}
	CHECK(renewed > 100);
	CHECK(copied > 30);
}

TEST_CASE("an empty draw list is a legal frame", "[client]") {
	// A world with nothing visible in it is not a world that failed to publish,
	// and the difference matters: one is a black screen, the other is a
	// producer to go and look at.
	Compositor views;
	views.Track(WorldId{0}, Name("a"), 8);

	REQUIRE(views.Publish(WorldId{0}, At(1.0f), LENS, {}, 9, 0.0f));
	views.Compose(0.0f);

	REQUIRE(views.Instances().empty());
	REQUIRE(views.Views()[0].Fresh);
	REQUIRE(views.Views()[0].Header.SourceTick == 9);
}

TEST_CASE("a draw list past the channel's size grows it in steps rather than being refused", "[client]") {
	// **The size passed to `Track` is a guess, not a ceiling.** On the client
	// it is `--entities`, which is the demo scene's cube count and says nothing
	// about what a script builds - so a world that outgrew it used to stop
	// being drawn entirely. That reads as a rendering bug and is not one: the
	// draw list was fine and there was nowhere to put it.
	//
	// Truncating was never the alternative. Half a draw list is a frame with
	// holes in it, and a hole looks like a bug in whatever was meant to fill
	// it.
	Compositor views;
	views.Track(WorldId{0}, Name("a"), 4);

	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(64, 0.0f), 1, 0.0f));
	views.Compose(0.0f);
	REQUIRE(views.Instances().size() == 64);

	// And it keeps working at the smaller size afterwards: growing is a
	// ceiling moving, not a channel reshaping itself around one frame.
	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(4, 0.0f), 2, 0.0f));
	views.Compose(0.0f);
	REQUIRE(views.Instances().size() == 4);

	// Growth is in steps, so a world that settles stops growing. A channel reserved at exactly what this
	// frame needed would allocate again on the next frame that added one instance - which is the per-frame
	// allocation the reservation exists to avoid.
	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(500, 0.0f), 3, 0.0f));
	views.Compose(0.0f);
	REQUIRE(views.Instances().size() == 500);

	// Inside the step it grew to. A frame that fits publishes without the
	// channel moving again.
	for (uint64_t tick = 4; tick < 10; tick++) {
		REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(500 + tick, 0.0f), tick, 0.0f));
		views.Compose(0.0f);
		REQUIRE(views.Instances().size() == 500 + tick);
	}
}

TEST_CASE("a world is tracked once and an untracked one cannot publish", "[client]") {
	Compositor views;
	views.Track(WorldId{0}, Name("a"), 8);

	REQUIRE_FALSE(views.Publish(WorldId{9}, At(0.0f), LENS, ListOf(1, 0.0f), 1, 0.0f));

	// Tracking the same world twice adds one view.
	views.Track(WorldId{0}, Name("a"), 8);
	REQUIRE(views.Count() == 1);
}

TEST_CASE("only the newest frame of several is taken", "[client]") {
	// The channel drops rather than queues, which is what stops a slow
	// compositor from throttling a world. Composing after three publishes has
	// to give the third, not the first.
	Compositor views;
	views.Track(WorldId{0}, Name("a"), 32);

	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(1, 1.0f), 1, 0.0f));
	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(1, 2.0f), 2, 0.0f));
	REQUIRE(views.Publish(WorldId{0}, At(0.0f), LENS, ListOf(1, 3.0f), 3, 0.0f));

	views.Compose(0.0f);
	REQUIRE(views.Views()[0].Header.SourceTick == 3);
	REQUIRE(views.Instances()[0].Frame.Position.X == 3.0f);
	REQUIRE(views.Dropped() == 2);
}

TEST_CASE("retiring a replica releases its old view before handle reuse", "[client][compositor]") {
	Compositor views;
	views.Track(WorldId{0}, Name("source"), 8);
	views.Track(WorldId{1}, Name("destination"), 8);
	REQUIRE(views.Publish(WorldId{0}, At(11), LENS, ListOf(2, 10), 1, 0));
	REQUIRE(views.Publish(WorldId{1}, At(99), LENS, ListOf(1, 90), 1, 0));
	views.Compose(0);
	REQUIRE(views.Instances().size() == 3);
	REQUIRE(views.Untrack(WorldId{0}));
	CHECK_FALSE(views.Untrack(WorldId{0}));
	views.Compose(0);
	REQUIRE(views.Instances().size() == 1);
	CHECK(views.CameraFrame().Position.X == 99);
	views.Track(WorldId{0}, Name("replacement"), 8);
	views.Compose(0);
	CHECK(views.Instances().size() == 1);
	REQUIRE(views.Publish(WorldId{0}, At(5), LENS, ListOf(4, 50), 2, 0));
	views.Compose(0);
	CHECK(views.Instances().size() == 5);
}

TEST_CASE("composing many times over many views stays consistent", "[client][fuzz]") {
	// Publishers and a consumer at different rates, which is the case the whole
	// channel exists for. Every compose has to produce exactly the instances of
	// whatever each view last published - never a mixture, never a partial one.
	Compositor views;
	constexpr size_t COUNT = 5;
	for (uint32_t index = 0; index < COUNT; index++) {
		views.Track(WorldId{index}, Name("w" + std::to_string(index)), 64);
	}

	std::vector<size_t> lastPublished(COUNT, 0);

	for (uint32_t round = 0; round < 300; round++) {
		for (uint32_t index = 0; index < COUNT; index++) {
			// A different subset publishes each round, so most views are stale
			// most of the time.
			if ((round + index) % 3 != 0) {
				continue;
			}
			const size_t count = 1 + (round + index) % 17;
			REQUIRE(views.Publish(
				WorldId{index}, At(0.0f), LENS, ListOf(count, static_cast<float>(index * 1000)), round, 0.0f
			));
			lastPublished[index] = count;
		}

		views.Compose(0.0f);

		size_t expected = 0;
		for (const size_t count : lastPublished) {
			expected += count;
		}
		REQUIRE(views.Instances().size() == expected);

		// And each view's slice still starts where that view's did, which is
		// what proves nothing was mixed between them.
		size_t at = 0;
		for (uint32_t index = 0; index < COUNT; index++) {
			if (lastPublished[index] == 0) {
				continue;
			}
			REQUIRE(views.Instances()[at].Frame.Position.X == static_cast<float>(index * 1000));
			at += lastPublished[index];
		}
	}
}

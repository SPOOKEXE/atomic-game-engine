// `RowBounds` keeps boxes between frames, and its answer is `CullAndBound`'s.

#include <engine/graph/Frustum.hpp>
#include <engine/graph/RowBounds.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.graph.row-bounds")

using engine::core::AABB;
using engine::core::CFrame;
using engine::core::Vector3;
using engine::graph::CullAndBound;
using engine::graph::Frustum;
using engine::graph::RowBounds;
using engine::scene::DrawInstance;

namespace {
	struct RunningJobs {
		RunningJobs() {
			engine::parallel::Jobs::Start(4);
		}
		~RunningJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	class World {
	  public:
		explicit World(uint32_t seed) : Random(seed) {}

		float Between(float low, float high) {
			return std::uniform_real_distribution<float>(low, high)(Random);
		}

		size_t Below(size_t count) {
			return std::uniform_int_distribution<size_t>(0, count - 1)(Random);
		}

		CFrame Place(float reach) {
			return CFrame(Vector3{Between(-reach, reach), Between(-20.0f, 20.0f), Between(-reach, reach)}) *
				   CFrame::Angles(Between(-3.0f, 3.0f), Between(-3.0f, 3.0f), Between(-3.0f, 3.0f));
		}

		DrawInstance Row() {
			DrawInstance row;
			row.Frame = Place(200.0f);
			row.HalfExtent = {Between(0.0f, 4.0f), Between(0.0f, 4.0f), Between(0.0f, 4.0f)};
			row.SkinCount = Below(40) == 0 ? 3 : 0;
			return row;
		}

		// Neighbours stand together, as the rows of a built world do.
		std::vector<DrawInstance> Rows(size_t count) {
			std::vector<DrawInstance> rows(count);
			for (size_t index = 0; index < count; ++index) {
				rows[index] = Row();
				if (index % 100 != 0)
					rows[index].Frame.Position =
						rows[index / 100 * 100].Frame.Position +
						Vector3{Between(-6.0f, 6.0f), Between(-6.0f, 6.0f), Between(-6.0f, 6.0f)};
			}
			return rows;
		}

		Frustum View() {
			engine::scene::Camera camera;
			camera.FarPlane = Between(50.0f, 900.0f);
			return Frustum::FromViewProjection(
				engine::scene::ResolveCamera(Place(150.0f), camera, Between(0.5f, 2.0f)).ViewProjection
			);
		}

	  private:
		std::mt19937 Random;
	};

	// Asks both, and says how many boxes the keeping one had to make.
	size_t Agree(
		RowBounds &kept,
		const std::vector<DrawInstance> &rows,
		const Frustum &frustum,
		uint64_t revision = 0,
		const engine::graph::RowsWritten &written = {}
	) {
		std::vector<uint32_t> expected, visible{9, 9};
		AABB expectedBounds, bounds;
		const size_t expectedCount = CullAndBound(rows, frustum, expected, expectedBounds);
		const size_t count = kept.CullAndBound(rows, frustum, visible, bounds, revision, {}, written);
		REQUIRE(count == expectedCount);
		REQUIRE(visible == expected);
		REQUIRE(bounds == expectedBounds);
		return kept.Made();
	}
}

TEST_CASE("kept row boxes answer as a fresh walk does through random edits", "[graph][row-bounds]") {
	// Under and over the count from which the walk is split between threads.
	for (const size_t count : {size_t{700}, size_t{20'000}}) {
		const RunningJobs jobs;
		World world(uint32_t(count) + 1);
		std::vector<DrawInstance> rows = world.Rows(count);
		RowBounds kept;
		Frustum view = world.View();
		CHECK(Agree(kept, rows, view) == rows.size());
		CHECK(Agree(kept, rows, view) == 0);

		size_t seen = 0;
		for (int step = 0; step < 60; ++step) {
			if (step % 3 != 0) view = world.View();
			size_t most = 0;
			switch (step % 6) {
			case 0:
			case 1:
				break;
			case 2:
				for (int moved = 0; moved < 5; ++moved, ++most)
					rows[world.Below(rows.size())].Frame = world.Place(200.0f);
				break;
			case 3:
				rows[world.Below(rows.size())].HalfExtent = {9.0f, 1.0f, 2.0f};
				// Bones alone, with the placement untouched: no box, though the view may differ.
				rows[world.Below(rows.size())].SkinCount = 4;
				rows[world.Below(rows.size())].SkinCount = 0;
				most = 1;
				break;
			case 4:
				// The part block the two ends differ in is made again, on either side.
				rows.resize(rows.size() - 1 - world.Below(count / 3));
				most = 64;
				break;
			default: {
				const size_t before = rows.size();
				while (rows.size() < count)
					rows.push_back(world.Row());
				most = rows.size() - before + 64;
				break;
			}
			}
			CHECK(Agree(kept, rows, view) <= most);
			std::vector<uint32_t> visible;
			AABB bounds;
			seen += CullAndBound(rows, view, visible, bounds) > 0 ? 1 : 0;
		}
		// Views that all look away would agree about nothing.
		CHECK(seen > 10);

		rows.erase(rows.begin() + 10);
		Agree(kept, rows, view);
		rows.clear();
		CHECK(Agree(kept, rows, view) == 0);
		rows = world.Rows(130);
		CHECK(Agree(kept, rows, view) == 130);
	}
}

TEST_CASE("a promised list is not read again until its revision or its span moves", "[graph][row-bounds]") {
	const RunningJobs jobs;
	World world(31);
	std::vector<DrawInstance> rows = world.Rows(20'000);
	std::vector<DrawInstance> other = world.Rows(20'000);
	RowBounds kept;
	uint64_t revision = 1;
	CHECK(Agree(kept, rows, world.View(), revision) == rows.size());
	for (int step = 0; step < 30; ++step) {
		// Another eye alone makes no box.
		CHECK(Agree(kept, rows, world.View(), revision) == 0);
		rows[world.Below(rows.size())].Frame = world.Place(200.0f);
		const Frustum view = world.View();
		CHECK(Agree(kept, rows, view, ++revision) == 1);
		CHECK(Agree(kept, rows, view, revision) == 0);
		if (step % 10 == 0) {
			// The same number says nothing of another list, nor of one with fewer rows.
			CHECK(Agree(kept, other, view, revision) > 0);
			CHECK(Agree(kept, rows, view, revision) > 0);
			rows.resize(rows.size() - 100);
			Agree(kept, rows, view, revision);
		}
		if (step % 10 == 5) {
			rows[7].Frame = world.Place(200.0f);
			Agree(kept, rows, view);
		}
	}

	// A broken promise shows that no row was read.
	const Frustum view = world.View();
	Agree(kept, rows, view, ++revision);
	for (DrawInstance &row : rows)
		row.Frame.Position.Y += 1.0f;
	std::vector<uint32_t> visible;
	AABB bounds;
	kept.CullAndBound(rows, view, visible, bounds, revision);
	CHECK(kept.Made() == 0);
	CHECK(Agree(kept, rows, view, ++revision) == rows.size());
}

TEST_CASE("only the written rows of a told list are read again", "[graph][row-bounds]") {
	for (const size_t count : {size_t{700}, size_t{20'000}}) {
		const RunningJobs jobs;
		World world(uint32_t(count) + 77);
		std::vector<DrawInstance> rows = world.Rows(count);
		RowBounds kept;
		uint64_t revision = 1;
		CHECK(Agree(kept, rows, world.View(), revision) == rows.size());
		Frustum view = world.View();
		std::vector<DrawInstance> buffers[2];
		std::vector<uint32_t> written;
		for (int step = 0; step < 40; ++step) {
			if (step % 2 == 0) view = world.View();
			written.clear();
			for (size_t moved = world.Below(4); moved-- > 0;) {
				written.push_back(uint32_t(world.Below(rows.size())));
				rows[written.back()] = world.Row();
			}
			// One that is no row of the list, and one that was not written after all.
			written.push_back(uint32_t(count) + 100);
			written.push_back(3);
			const uint64_t from = revision++;
			// Each is written into the other of two buffers, as a client's are.
			std::vector<DrawInstance> &next = buffers[step % 2];
			next = rows;
			CHECK(Agree(kept, next, view, revision, {from, written}) <= written.size());
			CHECK(Agree(kept, next, view, revision) == 0);
		}

		// Told wrongly, a row in another block is not looked at.
		const std::vector<uint32_t> last{uint32_t(count - 1)};
		const float before = rows[0].HalfExtent.X;
		rows[0].HalfExtent.X += 1.0f;
		std::vector<uint32_t> visible;
		AABB bounds;
		kept.CullAndBound(rows, view, visible, bounds, revision + 1, {}, {revision, last});
		CHECK(kept.Made() == 0);
		rows[0].HalfExtent.X = before;
		// Told of another revision than the kept one, all of them are.
		rows[count / 2].Frame = world.Place(200.0f);
		CHECK(Agree(kept, rows, view, revision + 2, {revision, last}) == 1);
	}
}

TEST_CASE("rows that come and go have only their own blocks read again", "[graph][row-bounds]") {
	for (const size_t count : {size_t{128}, size_t{700}, size_t{20'000}}) {
		const RunningJobs jobs;
		World world(uint32_t(count) + 5);
		std::vector<DrawInstance> rows = world.Rows(count);
		RowBounds kept;
		uint64_t revision = 1;
		Frustum view = world.View();
		CHECK(Agree(kept, rows, view, revision) == rows.size());
		std::vector<DrawInstance> buffers[2];
		std::vector<uint32_t> written;
		for (int step = 0; step < 120; ++step) {
			if (step % 2 == 0) view = world.View();
			written.clear();
			const size_t had = rows.size();
			// The last row closes the gap of one that goes, and new ones come behind all others.
			const auto takeOut = [&](size_t row) {
				if (row + 1 != rows.size()) {
					rows[row] = rows.back();
					written.push_back(uint32_t(row));
				}
				rows.pop_back();
			};
			switch (step % 6) {
			case 0:
				takeOut(world.Below(rows.size()));
				break;
			case 1:
				rows.push_back(world.Row());
				break;
			case 2:
				// To the end of a block, and past it.
				while (rows.size() % 64 != 0)
					takeOut(world.Below(rows.size()));
				break;
			case 3:
				for (int joined = 0; joined < 70; ++joined)
					rows.push_back(world.Row());
				break;
			case 4:
				// As many go as come.
				takeOut(world.Below(rows.size()));
				written.push_back(uint32_t(rows.size()));
				rows.push_back(world.Row());
				break;
			default:
				while (rows.size() + 1 > count)
					takeOut(rows.size() - 1);
				break;
			}
			const uint64_t from = revision++;
			std::vector<DrawInstance> &next = buffers[step % 2];
			next = rows;
			const size_t came = rows.size() > had ? rows.size() - had : 0;
			CHECK(Agree(kept, next, view, revision, {from, written, had}) <= written.size() + came + 63);
			CHECK(Agree(kept, next, view, revision) == 0);
		}

		// Told wrongly, a row far from the end is not looked at, so no other row was.
		const Vector3 before = rows[0].HalfExtent;
		rows[0].HalfExtent.X += 1.0f;
		const size_t had = rows.size();
		rows.push_back(world.Row());
		std::vector<uint32_t> visible;
		AABB bounds;
		kept.CullAndBound(rows, view, visible, bounds, revision + 1, {}, {revision, {}, had});
		CHECK(kept.Made() <= 64);
		CHECK(Agree(kept, rows, view) == 1);
		rows[0].HalfExtent = before;
		// Told of another length than the kept one, all of them are.
		Agree(kept, rows, view, revision + 2);
		rows[0].HalfExtent.X += 1.0f;
		rows.push_back(world.Row());
		Agree(kept, rows, view, revision + 3, {revision + 2, {}, had});
	}
}

TEST_CASE("a list cut at a block's end forgets the rows after it", "[graph][row-bounds]") {
	World world(5);
	std::vector<DrawInstance> rows = world.Rows(256);
	RowBounds kept;
	const Frustum view = world.View();
	for (DrawInstance &row : rows)
		row.SkinCount = 0;
	Agree(kept, rows, view);
	rows.resize(128);
	CHECK(Agree(kept, rows, view) == 0);
}

TEST_CASE("rows whose boxes are no boxes are walked plainly", "[graph][row-bounds]") {
	World world(9);
	std::vector<DrawInstance> rows = world.Rows(300);
	RowBounds kept;
	const Frustum view = world.View();
	Agree(kept, rows, view);

	std::vector<uint32_t> expected, visible;
	AABB expectedBounds, bounds;
	const DrawInstance still = rows[70];
	rows[70].Frame.Position.X = std::numeric_limits<float>::infinity();
	CullAndBound(rows, view, expected, expectedBounds);
	kept.CullAndBound(rows, view, visible, bounds);
	CHECK(visible == expected);
	// One such row does not have the boxes of all the others made again.
	CHECK(kept.Made() == 1);
	for (int step = 0; step < 4; ++step) {
		const Frustum other = world.View();
		CullAndBound(rows, other, expected, expectedBounds);
		kept.CullAndBound(rows, other, visible, bounds);
		CHECK(visible == expected);
		CHECK(kept.Made() == 0);
	}
	rows[70].Frame.Position.X = std::numeric_limits<float>::quiet_NaN();
	CullAndBound(rows, view, expected, expectedBounds);
	kept.CullAndBound(rows, view, visible, bounds);
	CHECK(visible == expected);

	// And the boxes serve again once it is mended.
	rows[70] = still;
	Agree(kept, rows, view);
	CHECK(Agree(kept, rows, view) == 0);
}

// An extent below zero turns a mesh inside out along that axis. It stands where it stood.
TEST_CASE("a mirrored row is seen and casts where the plain one does", "[graph][row-bounds]") {
	World world(23);
	const std::vector<DrawInstance> rows = world.Rows(300);
	std::vector<DrawInstance> mirrored = rows;
	for (size_t index = 0; index < mirrored.size(); ++index) {
		Vector3 &half = mirrored[index].HalfExtent;
		(index % 3 == 0 ? half.X : (index % 3 == 1 ? half.Y : half.Z)) *= -1.0f;
	}
	RowBounds kept;
	std::vector<uint32_t> plain, visible;
	AABB plainBounds, bounds;
	for (int step = 0; step < 20; ++step) {
		const Frustum view = world.View();
		CullAndBound(rows, view, plain, plainBounds);
		kept.CullAndBound(mirrored, view, visible, bounds);
		CHECK(visible == plain);
		CHECK(bounds == plainBounds);

		engine::scene::Camera sun;
		sun.Projection = engine::scene::CameraProjection::Orthographic;
		sun.OrthographicSize = 150.0f;
		const auto light = engine::scene::ResolveCamera(world.Place(100.0f), sun, 1.0f).ViewProjection;
		// Of the size of many rows, so that how wide each is decides.
		const engine::graph::ShadowCasterTest map(light, 64, 2.0f);
		for (size_t row = 0; row < rows.size(); ++row)
			REQUIRE(map.Casts(mirrored[row]) == map.Casts(rows[row]));
	}
}

TEST_CASE("what looks smaller than asked is left out, and nothing that is larger", "[graph][row-bounds]") {
	const RunningJobs jobs;
	World world(21);
	std::vector<DrawInstance> rows = world.Rows(20'000);
	for (size_t index = 0; index < rows.size(); ++index) {
		// Whole blocks of crumbs, and some of them among larger things.
		const size_t block = index / 64 % 4;
		if (block < 2 || index % 3 == 0) rows[index].HalfExtent = rows[index].HalfExtent * 0.01f;
		if (block == 1 && index % 50 == 0) rows[index].EmissiveStrength = 2.0f;
	}
	constexpr float HEIGHT = 700.0f, PIXELS = 0.6f;
	RowBounds kept;
	size_t dropped = 0, glowing = 0;
	for (int step = 0; step < 40; ++step) {
		engine::scene::Camera camera;
		camera.FarPlane = 900.0f;
		if (step % 4 == 3) {
			camera.Projection = engine::scene::CameraProjection::Orthographic;
			camera.OrthographicSize = 200.0f;
		}
		const CFrame eye = world.Place(300.0f);
		const auto matrices = engine::scene::ResolveCamera(eye, camera, 1.5f);
		const Frustum view = Frustum::FromViewProjection(matrices.ViewProjection);
		const auto smallest = engine::graph::SmallestSeen::Of(matrices.ViewProjection, HEIGHT, PIXELS);
		if (step % 5 == 4) rows[world.Below(rows.size())].Frame = world.Place(200.0f);

		std::vector<uint32_t> all, expected, visible;
		AABB allBounds, bounds;
		CullAndBound(rows, view, all, allBounds);
		for (const uint32_t row : all) {
			const AABB box = engine::graph::BoundsOf(rows[row]);
			const bool shows = engine::graph::ShowsWhenSmall(rows[row]);
			if (shows || !smallest.LeavesOut(box)) {
				expected.push_back(row);
				glowing += smallest.LeavesOut(box) ? 1 : 0;
				continue;
			}
			++dropped;
			// The corners of its box, on the picture, lie within the pixels asked for.
			glm::vec2 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
			for (int corner = 0; corner < 8; ++corner) {
				const glm::vec4 at = matrices.ViewProjection * glm::vec4(
																   corner & 1 ? box.Maximum.X : box.Minimum.X,
																   corner & 2 ? box.Maximum.Y : box.Minimum.Y,
																   corner & 4 ? box.Maximum.Z : box.Minimum.Z,
																   1.0f
															   );
				const glm::vec2 pixel = glm::vec2(at) / at.w * glm::vec2(HEIGHT * 1.5f, HEIGHT) * 0.5f;
				low = glm::min(low, pixel);
				high = glm::max(high, pixel);
			}
			// Off to the side a thing is drawn wider, by no more than the view is.
			REQUIRE(high.y - low.y < PIXELS * 1.5f);
			REQUIRE(high.x - low.x < PIXELS * 2.0f);
		}
		kept.CullAndBound(rows, view, visible, bounds, 0, smallest);
		REQUIRE(visible == expected);
		REQUIRE(bounds == allBounds);
		// The same view with another least size is another answer.
		kept.CullAndBound(rows, view, visible, bounds);
		REQUIRE(visible == all);
	}
	CHECK(dropped > 1000);
	CHECK(glowing > 0);

	// No size asked for, no picture, or a matrix of nothing: all of it stays.
	const glm::mat4 plain = engine::scene::ResolveCamera(CFrame(), {}, 1.0f).ViewProjection;
	const AABB crumb = AABB::FromCentre({0.0f, 0.0f, -500.0f}, {1e-6f, 1e-6f, 1e-6f});
	CHECK(engine::graph::SmallestSeen::Of(plain, HEIGHT, PIXELS).LeavesOut(crumb));
	CHECK_FALSE(engine::graph::SmallestSeen::Of(plain, HEIGHT, 0.0f).LeavesOut(crumb));
	CHECK_FALSE(engine::graph::SmallestSeen::Of(plain, 0.0f, PIXELS).LeavesOut(crumb));
	CHECK_FALSE(engine::graph::SmallestSeen::Of(glm::mat4(0.0f), HEIGHT, PIXELS).LeavesOut(crumb));
}

TEST_CASE("kept boxes find the rows about a lamp and in a map of the sun", "[graph][row-bounds]") {
	const RunningJobs jobs;
	World world(33);
	std::vector<DrawInstance> rows = world.Rows(9'000);
	rows[4'321].Shader = engine::core::Name("shaders/stray.agraph");
	RowBounds kept;
	const uint64_t none = kept.Calls();
	std::vector<uint32_t> found{7};
	kept.Gather([](const AABB &) { return true; }, found);
	CHECK(found.empty());
	size_t nearLamps = 0;
	for (int step = 0; step < 30; ++step) {
		for (int moved = 0; moved < 5; ++moved)
			rows[world.Below(rows.size())].Frame = world.Place(200.0f);
		std::vector<uint32_t> visible;
		AABB bounds;
		kept.CullAndBound(rows, world.View(), visible, bounds);
		const auto strays = [&](uint32_t row) {
			return rows[row].SkinCount != 0 || rows[row].Shader.IsValid();
		};

		const Vector3 lamp = world.Place(200.0f).Position;
		const float reach = world.Between(5.0f, 60.0f);
		const auto touches = [&](const AABB &box) {
			const Vector3 nearest{
				std::clamp(lamp.X, box.Minimum.X, box.Maximum.X),
				std::clamp(lamp.Y, box.Minimum.Y, box.Maximum.Y),
				std::clamp(lamp.Z, box.Minimum.Z, box.Maximum.Z),
			};
			return (nearest - lamp).MagnitudeSquared() <= reach * reach;
		};
		std::vector<uint32_t> expected;
		for (uint32_t row = 0; row < rows.size(); ++row)
			if (strays(row) || touches(engine::graph::BoundsOf(rows[row]))) expected.push_back(row);
		kept.Gather(touches, found);
		REQUIRE(found == expected);
		nearLamps += found.size();

		// Whatever casts into the map is among what its boxes reach.
		engine::scene::Camera sun;
		sun.Projection = engine::scene::CameraProjection::Orthographic;
		sun.OrthographicSize = world.Between(20.0f, 150.0f);
		const auto light = engine::scene::ResolveCamera(world.Place(100.0f), sun, 1.0f).ViewProjection;
		const engine::graph::ShadowCasterTest map(light, 2'048, 0.0f);
		kept.Gather([&](const AABB &box) { return map.Reaches(box); }, found);
		size_t casting = 0;
		for (uint32_t row = 0; row < rows.size(); ++row) {
			// By the corners themselves, so that the box around them is not asked twice.
			bool inside = false;
			const Vector3 half = rows[row].HalfExtent;
			for (int corner = 0; corner < 9; ++corner) {
				const Vector3 at = rows[row].Frame.PointToWorldSpace(
					corner == 8 ? Vector3{}
								: Vector3{
									  (corner & 1) != 0 ? half.X : -half.X,
									  (corner & 2) != 0 ? half.Y : -half.Y,
									  (corner & 4) != 0 ? half.Z : -half.Z,
								  }
				);
				const glm::vec4 clip = light * glm::vec4(at.X, at.Y, at.Z, 1.0f);
				inside = inside || (std::abs(clip.x) <= clip.w && std::abs(clip.y) <= clip.w);
			}
			if (!inside) continue;
			casting++;
			REQUIRE(std::ranges::binary_search(found, row));
		}
		CHECK(casting <= found.size());
		CHECK(found.size() < rows.size());
	}
	CHECK(nearLamps > 30);
	CHECK(kept.Calls() == none + 30);
}
